# R7 ABI 规范：固定 worker pool —— 并行的是昂贵纯计算，不是渲染

**总决断**：并行的是「产出副作用之前的昂贵纯计算」，不是渲染本身。
`exec_ops` 产行、`join_lines`、`merge_window`、`tty_out`、commit 五步**永远单线程串行**；
工作线程只产结构化产物，**绝不碰 pty**。

R1 `docs/EXPR_ABI.md`，R2 `docs/HOST_ABI.md`，R3 `docs/APP_ABI.md`，R4 `docs/GRAPHIC_ABI.md`，
R5 `docs/ATTR_ABI.md`，R6 `docs/ATTENTION_ABI.md`，整体拓扑 `docs/ARCHITECTURE.md`。

---

## 0. 硬决策表

| # | 决断 |
|---|---|
| 1 | 固定大小 worker pool（平台层已有 pthread），不每帧起线程；`vapor_io_t` **仍不动** |
| 2 | **weight 分 lane，cost 定槽内序与入池资格，budget 定槽数与 deadline** —— 三者不合并成一个优先级数 |
| 3 | 任务只拿**不可变输入快照**（`State::ctx(extra)` 冻结的 Ctx + 任务描述），不拿 State/App/TTY 引用 |
| 4 | 任务带 `epoch`（对齐 `render_seq`/`probe_epoch`/attention.epoch/intent.epoch）；**代际过期的结果直接丢弃** |
| 5 | commit **只等 deadline 内已完成的结果**，不 `join` 全池；未完成的按 attention `defer`，不阻塞帧 |
| 6 | `caps` 探测是 I/O 应答状态机，**不进线程池**，只把结果当任务输入 |
| 7 | 工作线程**不调** `tty_out` / `hostabi::io_write` / `fwrite(stdout)` / `io.flush`；装配只在 commit 线程 |
| 8 | C++ 异常「不跨边界」升级为「**不跨线程**」：任务结果自带 status，commit 侧灌回 `last_error` |

### 任务分类（谁能进池）

| 可并行（昂贵且输入可冻结） | 绝不可并行 |
|---|---|
| 图形编码：source → Sixel `DCS q` / Kitty `a=T` / iTerm2 base64 / halfblock | `exec_ops` / `OrRuntime::render` / `build_vdom` 产行 |
| `sha256_hex`、`or_verify`/`or_build`、格式往返、`json_ir` 编解码 | `join_lines` / `merge_window` / `paint_frame` 三条行级 diff |
| `expr::eval` / `interp` 批量插值（**必须吃 Ctx 快照**） | `sgr::diff` 前缀状态机、`fold_sgr` 属性位合并（依赖整行上下文） |
| 属性选择器谓词求值、`sgr_attr_resolve` 降级链、出 mask/前缀 | `CSI {i};1H` 定位、commit 五步、`CSI ?2026 h/l` 包夹 |
| 插件 `desc.render`、`host.call`（出站，可能慢，**只读重入**） | `State::set`、`app_render`、`app_mount`、`dispatch_key`/`dispatch_mouse` |
| `caps` 结果整理与 XTVERSION 白名单查表 | `caps` 探测本身、`read_key` 与 stdin 输入回路 |

两个具体坑：`computed_` 惰性求值带共享缓存写，是竞态点 → **快照在入队前由主线程一次性冻结**，工作线程不摸 `State`；
`sgr::fold` 里 `22m` 共用复位那种合并规则依赖整行相邻 span，拆到线程里必然错序 → 留在主线程。

---

## 1. R7 追加段的确切形状

| 项 | 值 |
|---|---|
| `VAPOR_ABI_VERSION` | **仍为 1** |
| `VAPOR_ABI_REVISION` | **7**（仅信息位） |
| `vapor_abi_t.struct_size` | `VAPOR_ABI_SIZE_R7` = **1216**（R6 1120 → +96） |
| 新增能力位 | `PARALLEL (1<<19)` / `TASK (1<<20)` |
| `vapor_abi_capabilities()` | **2097151**（0x1FFFFF，21 位全 1） |
| `vapor_io_t` | **仍 72B，未改** |
| `tty_out` 既有调用点 | **7 个一个都不动**；commit 仍是第 8 个出口 |

**纯追加**：12 个函数指针追加在 `ctx_attention_focus` 之后；`VAPOR_ABI_SIZE_R1~R6` 宏值全不变，老插件按各自修订尺寸判断照跑。

**新描述符**（都以 `struct_size + abi_version` 打头）：

| 类型 | 大小 | 内容 |
|---|---|---|
| `vapor_parallel_t` | 48B | `max_workers` / `deadline_ms` / `queue_capacity` / `budget_bytes` / `flags` / `epoch` |
| `vapor_task_desc_t` | 104B | `kind` / `lane` / `cost` / `epoch` / `owner_begin,end` / `key[32]` / 不可变输入 `input+input_len` |
| `vapor_task_result_t` | 192B | `status` / `deferred` / `stale` / `bytes_len` / `us_used` / `error[96]` … |
| `vapor_task_stats_t` | 96B | `workers/queued/running/done/deferred/stale/cancelled`、三档 lane 计数、`submitted/drained`、deadline/wait/bytes |

`vapor_component_desc_t` 追加 `int32_t cost_hint`（**不新增组件回调，签名不变**）：
`VAPOR_COMPONENT_DESC_SIZE_R3=48` / `_R4=56`（值不变）/ `_R7=64`。
`VAPOR_PARALLEL_FLAG_NO_WORKERS`（只建任务图不入池，确定性测试）/ `_BIND_COST`（低 weight 高 cost 一律 defer）。

### R7 函数组（12 个）

| 组 | 函数 |
|---|---|
| 安装 | `parallel_install` / `parallel_clear` / `parallel_configured` |
| 预算 | `parallel_budget`（与 attention_budget 联动） |
| 任务 | `task_submit` / `task_cancel` / `task_drain` / `task_stats` |
| 帧内 | `task_wait`（只等 deadline）/ `task_take` / `task_results` / `task_trace` |

沿用 R1 以来全部规则：参数一律借用、字符串类返回 needed（含 NUL）、状态码 + 线程局部 `last_error`；
**结果自带 `status`，异常不跨线程**，commit 侧按 `<GraphicError>` / `<ComponentError>` / `<HostError>` 同款范式灌回 `last_error`。

---

## 2. 调度模型：三个量各管各的

```
lane  = attention.weight → FOCUS(3) / VISIBLE(2) / OFFSCREEN(1)   # 只管饥饿顺序
cost  = source 字节数 / max_bitmap_bytes / 表达式节点数 / task_stats 均值
        → 入池资格 + 槽内 cost 降序（不是优先级）
budget= budget_ms / budget_bytes → 槽数 + deadline（不折算成标量）
```

- **高 lane 空了才给低 lane 放槽**；lane 内按 cost 降序取 → 「高 weight 且高 cost 的先占并行槽」。
- **低 weight 的高 cost 任务一律 defer**（`BIND_COST`，`lane < VISIBLE && cost > 4096`），不许后台一张巨型 Sixel 编码把 focus 组件的属性求值饿死。
- 槽数 = `min(hw_concurrency, max_workers 上限, queue_capacity, budget 折算)`；deadline 由 `io.now` / `frame_tick(now)` 单调时钟给出，与探测短超时（100–200ms）**同量级但独立**。
- 三者不折算成一个标量，否则调参成黑盒且 `debug_trace` 说不清 defer 原因。

---

## 3. 线程与所有权（最值钱的一刀）

- **快照**：主线程冻结 `Ctx`（`json_dumps(Value::dict(state->ctx()))`）+ caps 副本 + attr_mask 输入 + intent 的 `id`/`placement`/`source`，打包成 `VAPOR7/1` 格式的不可变 task；`submit` 对 `input` **深拷贝**。结果只回结构化产物（bytes / mask / payload / status），不回引擎对象引用。
- **epoch 取消**：任务携带 epoch（对齐 `render_seq` / `probe_epoch` / attention.epoch / intent.epoch）；`check_resize` / `watch_resize` / `auto_resize`、换宿主、tmux 进出、`caps.probe_epoch` 递增时 `epoch_bump()` 同步递增。commit 收到结果先验 epoch，**过期直接丢弃，不进 commit、不进 `App::frames`、不进 `replay()`**。
  **注意区分**：低优任务**超时是 defer**（下帧仍可用），**代际失效才是丢弃**。
- **异常**：任务内全捕获 → 结果带 `status` + 错误文本；工作线程里没有可用的 `last_error`。
- **插件 / host 回调入池**：沿用「回调前取表快照再解锁，回调内可重入任意 `vapor_*` API」但**限定为只读重入**（句柄、注册表、`ctx_*` 访问器、求值类）；`State::set` / `app_render` / `app_mount` / `component_register` 等写状态 API 的结果**回主线程重放**。`user` 由 `shared_ptr<void>` 保活，task 持副本，`destroy` 等该 owner 的任务全部结束。
- **drain 挂钩**：`plugin_unload` 在 `fini` **之前**先按 `[id_begin,id_end)` `drain_owner` + `component_rollback` 同款精确区间回收；`app_free` / `io_clear` 时 `drain_all()`；`io_clear` 同步 TTY `live`/`color` 与帧缓冲有效性照旧。
- **io 单线程**：`hostabi::io_write` → `io.write` → `io.flush`，失败回落 `fwrite(stdout)+fflush`，**全部只在 commit 线程**。后端拿到的仍是已拼好（含 `fold_sgr`）的字节串，契约不变。
  `tty_out` 与 `hostabi::io_write` 各有一处 `note_write_touch()` 守卫：若工作线程触碰即记违规 + `task_trace` 留痕，`parallel_stats.worker_write_touches` 可实证为 0。

---

## 4. 帧内时序

```
App::do_render 起 FrameScope（render_seq）
├─ frame_begin 算 attention 快照（focus / viewport / dirty_rows / budget / epoch）
├─ 【R7】frame_submit：intent 集合 + 属性选择器 + 表达式节点生成任务图
│                     → 按 lane/cost/budget 提交固定 pool
├─ 主路径照旧：exec_ops / OrRuntime / build_vdom → join_lines → merge_window（轻、串行）
├─ 属性前缀嵌行、fold_sgr（串行，依赖整行）
├─ 【R7】collect：只等 deadline，收已完成结果、验 epoch，超时项入 defer
│                 （记 frame_hooks/ticks 供 frame_tick 的 reap_deferred 捞回）
└─ commit 五步（原样）
1 CSI ?2026 h
2 待删图形 delete（不并行，必须先于行 diff）
3 merge_window 行 diff（属性前缀在这些行里）
4 存活/新增图形 place：用已编码完成的 payload，按 placement.row 排序、CSI {row};{col}H 定位
5 CSI ?2026 l（超时/异常路径也必须发）
```

「只等 deadline」靠条件变量 + 单调时钟：超时即放行 commit，工作线程继续跑完，结果按 epoch 判定下帧可用或丢弃。
**这就是「不阻塞」的确切含义**——不阻塞帧提交，也不阻塞 `read_key` / `dispatch_key` / `dispatch_mouse` / `frame_tick` 输入回路；raw mode 仍归 `io.read_key` 的持有者。

`frame_submit` 在 `do_render` 生成 `text` 之后调用（此时 intent/spans 已齐），
`collect` 在 `graphic::commit_frame` 第 3 步之前调用；**未配置 parallel 时两者都是 no-op，第 4 步完全回落 R4 的 `encode_place` 串行编码**，默认关闭零变化。

---

## 5. 与已定六套机制的接缝

| 机制 | 并行的位置 | 保持不变的部分 |
|---|---|---|
| 图形 | **编码**并行，place 串行 | delete 不并行；`For` 按项 key 稳定 id 不变，结果按 id 归位；编码失败/超 `max_bitmap_bytes` → 回落 halfblock（现在是异步结果里的 status） |
| 属性 | `selector` 谓词、出 mask/前缀并行 | **前缀嵌行与 `fold_sgr` 仍串行**；`22m` 共用复位规则不进池 |
| 注意力 | weight→lane，budget→槽数/deadline，defer 接超时项 | `vapor_attention_t` 字段不动；DEDUP 两个条件（帧文本相同 / intent 非空）各自独立 |
| caps | 结果整理与白名单查表可并行 | 探测状态机走输入侧，tmux 下不发查询、`TERM_PROGRAM` 不分支的规则不变 |
| replay | 任务结果永不回填旧帧 | 只重放帧文本 + 该帧 epoch 的存活 intent，绝不从字节反解 |
| 混合 diff | 不并行 | `LINE/COLUMN/AUTO/HYBRID` 四态全在主线程 |

---

## 6. 视图与计数（都有调用点，不悬空）

- `app_json` 三视图扩 **`parallel_stats`**（`stats_json`）与 **`task_trace`**（`trace_json`）；`debug_trace` 记 defer / epoch 丢弃原因。
- `IoStats` 扩 4 个真实计数：`parallel_submits`（`submit`）、`parallel_deferred` / `parallel_stale`（`commit_frame` 读 `last_deferred/last_stale`）、`parallel_pooled_places`（第 4 步用了池中结果）。
- `task_trace` 记 `parallel_install` / `frame_submit` / `collect` / `epoch stale` / `bind_cost` / `task_drain owner [a,b)` / `reap_deferred`。

**装配顺序**：`io_install` → `caps_install` → **`parallel_install`** → `host_install` → `component_register` →
`app_create*` → 渲染循环 → 清理（清理时 `task_drain` 早于 `fini`）。

---

## 7. 四条红线

1. **不并行 diff / 写 pty / commit**，也不把 cost 当优先级。
2. **工作线程不碰 State / App / TTY / `io.write`**；只读重入，写类 API 回主线程。
3. **不用阻塞式等待换完整性**——只等 deadline，迟到结果按 epoch 丢弃或 defer。
4. **并行不等于列级脏区**：`dirty_rows` 仍只到行，cell 网格 / Unicode 占位符 / z-index 合成器依旧未做。

---

## 8. 验证

```bash
make test            # 445 项旧断言 + R7 断言（tests/test_parallel_abi.c）
make test_ctypes     # 122 项旧 + R7 跨语言实证
build/parallel_host      # 纯 C 宿主：装配顺序 / lane / deadline / epoch stale / drain
```

`tests/test_parallel_abi.c` 覆盖：修订契约与老插件视图、`vapor_io_t` 尺寸、固定池 worker 数、
lane 饥饿与 cost 槽内序、BIND_COST 高 cost defer、epoch 迟到丢弃（stale≠deferred）、
deadline 有界、结果自带 status、`app_json` 扩列、`worker_write_touches=0`、
commit 五步不变、`cost_hint` 纯追加、drain 早于 fini。

---

## 9. 已知边界（R8 已补齐的用 ✅ 标注，详见 `docs/BOUNDARY_ABI.md`）

0. ✅ **R8 已补齐**：epoch 同步 bump（换 backend/tmux/probe_epoch/宿主）、`budget_bytes` 逐条截断 place、
      `HOST_CALL` 真接入与数据面去占位、工作线程写状态 API 可观测拒绝。
1. **默认关闭**：`parallel_configured()==0` 时 `frame_submit`/`collect` 是 no-op，第 4 步回落 R4 串行 `encode_place`。
2. `collect` 的 deadline 是**上限而非保证**：条件变量在所有任务完成时立即返回（不阻塞帧），超时则超时项 defer。
3. `cost` 是入队时的启发式估算（source 字节数 / 表达式节点数近似），未做真实耗时剖析；`task_result.us_used` 记录了实测值供后续调参。
4. `VAPOR_TASK_HOST_CALL` / `PLUGIN_RENDER` 的只读重入路径只验证类型与生命周期，写状态 API 回主线程重放尚未接入 `app_render` 的事件队列。
5. ✅ `budget_bytes` 已用于逐条截断第 4 步 place 序列（`docs/BOUNDARY_ABI.md` §3）。
6. ✅ `epoch_bump` 已挂所有配置切换点；未走 `caps_install` 直接改内部字段的宿主仍可显式 `parallel_epoch_bump()`。
7. 工作线程数上限保守取 `min(hw_concurrency, max_workers, 4)`；Android/Termux 大小核与单应用内存约束下不做 affinity 绑定。
8. 与 R4/R5/R6 一样，图形能力装了之后 commit 接管本帧行/列/混合 diff，宿主应走 `app_render`/`frame_commit` 循环，不再叠加 `app_mount` 整帧文本输出。

**R9 才启动**（R8 只做边界补齐）：从 effect name 反查组件归属做精确 effect 排序、真实耗时剖析替代字节启发式、
注意力直接驱动 `auto_refresh` 调度、Cell 网格 / Unicode 占位符 / z-index 合成器。
