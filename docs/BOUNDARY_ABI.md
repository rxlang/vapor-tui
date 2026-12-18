# R8 ABI 规范：边界补齐（不是新模型）

R8 补的是 R7 交付时四条诚实边界里**会实际影响行为**的部分，以及「静默占位」类误导。
总决断不变：**并行的是产出副作用之前的昂贵纯计算，`exec_ops`/`join_lines`/`merge_window`/
`tty_out`/commit 五步永远单线程串行**。

上游规范：`docs/PARALLEL_ABI.md`（R7）、`docs/ATTENTION_ABI.md`（R6）、`docs/GRAPHIC_ABI.md`（R4）。
整体拓扑：`docs/ARCHITECTURE.md`。

---

## 0. 补了什么

| R7 边界 | R8 处理 | 性质 |
|---|---|---|
| `epoch_bump` 只挂 `check_resize`；换 backend / tmux 进出 / `probe_epoch` 递增不 bump | **epoch 同步递增**挂到 `caps_install` / `caps_clear` / `caps_detect` / `io_install` / `io_clear`（经 `drain_all`）/ `host_install` / `check_resize`，并暴露 `parallel_epoch_bump` 给宿主显式调用 | ✅ 消除唯一可能产生可见错字节的路径 |
| `budget_bytes` 参与统计但不逐条截断 place | **第 4 步 place 序列逐条核算**，超预算的 `replay_placement(id)` defer 到下帧 | ✅ 旋钮接上执行机构 |
| `HOST_CALL` 等 kind 返回占位 JSON | `VAPOR_TASK_HOST_CALL` **真接入** `hostabi::host_call`；`VAPOR_TASK_DATA` 支持 `VAPOR8/DATA` 三种 op；其余 kind 明确 `VAPOR_ERR_UNSUPPORTED` + 错误文本，不再返回占位 JSON | ✅ 消除静默误导 |
| 工作线程调写状态 API「静默不生效」 | C ABI 写状态入口加**只读守卫**：明确返回拒绝 + `task_trace` 记 `state_write_defer api=...` + `parallel_state_write_touches` 计数 | ✅ 契约性丢失变成可观测拒绝 |

**完整「回主线程重放队列」仍是 R9 边界**——R8 不把写状态请求排队回放（app 句柄生命周期与主线程
重放时点需要单独设计），但至少不再让人踩了坑还看不出原因。

---

## 1. R8 追加段的确切形状

| 项 | 值 |
|---|---|
| `VAPOR_ABI_VERSION` | **仍为 1** |
| `VAPOR_ABI_REVISION` | **8**（仅信息位） |
| `vapor_abi_t.struct_size` | `VAPOR_ABI_SIZE_R8` = **1264**（R7 1216 → +48，6 个函数指针） |
| 新增能力位 | `REPLAY (1<<21)` |
| `vapor_abi_capabilities()` | **4194303**（0x3FFFFF，22 位全 1） |
| **既有描述符尺寸** | **全部不变**：`vapor_io_t` 72B、`vapor_task_stats_t` 96B、`vapor_attention_stats_t` 112B、`vapor_component_desc_t` R4=56 / R7=64、`vapor_parallel_t` 48B、`vapor_task_desc_t` 104B、`vapor_task_result_t` 192B |

**只追加函数指针，不动任何描述符**——这是刻意选择：R7 刚修过「stats 依赖调用方 `struct_size` 截断写入」
导致未初始化读取的回归，若 R8 扩 `vapor_task_stats_t` 会再次破坏 R7 调用方。新计数一律走
`parallel_stats` JSON 视图 + `IoStats` + `task_trace`，不进描述符。

### R8 函数组（6 个）

| 函数 | 作用 |
|---|---|
| `parallel_epoch_bump` | 宿主显式递增代际（换宿主 / tmux 进出 / 配置切换时） |
| `parallel_epoch` | 读当前代际 |
| `parallel_epoch_bumps` | 累计 bump 次数（诊断） |
| `parallel_budget_deferred` | 因 `budget_bytes` 截断而 defer 的 place 累计 |
| `parallel_host_calls` | HOST_CALL 真接入累计 |
| `parallel_state_write_touches` | 工作线程尝试写状态 API 被拒累计 |

`parallel_stats` 视图同步暴露 `state_write_touches` / `budget_deferred` / `host_calls` /
`epoch_bumps` / `place_budget`；`IoStats` 扩 `parallel_budget_deferred`（有调用点，不悬空）。

---

## 2. epoch 同步递增（唯一会出错字节的那条）

R7 的风险窗口是「不重装 parallel、只改 caps/backend」：池里旧配置的编码任务完成后被判为同代而采纳，
发出去的新宿主上字节形状错误。R8 把 bump 挂到所有配置切换点：

```
caps_install      → set_caps_direct 之后        （换 backend / tmux 进出）
caps_clear        → set_caps_off 之后
caps_detect       → run_probe 之后              （probe_epoch 递增）
io_install        → g_io 换表之后              （换 IO 宿主）
io_clear          → drain_all 内部 ++g_epoch    （宿主撤销）
host_install      → g_host 换表之后
TTY::check_resize → changed 分支               （R7 已有）
parallel_install  → ++g_epoch                  （R7 已有，现在计入 epoch_bumps）
```

`epoch_bump` 仍只拿 `g_mu`，不调 `trace()` 的非 locked 版本（R7 修过持锁自锁）。
`trace` 记 `epoch_bump -> N`；`parallel_epoch_bumps` 可实证每个切换点都命中。
**语义不变**：代际过期 → 丢弃（不进 commit / `App::frames` / `replay()`），超时 → defer（下帧仍可用）。

> 宿主若在 R8 直接替换了 `vapor_caps_t` 内部字段而没有走 `caps_install`，仍需手动
> `parallel_epoch_bump()`；这是显式逃生舱，不是自动探测。

---

## 3. `budget_bytes` 逐条截断 place

`graphic::commit_frame` 第 4 步（place 后于行 diff）现在：

```
place_budget = parallel::configured() ? parallel::place_budget() : 0   // 0 = 不限
place_bytes  = 0     // 只算本帧「CSI {row};{col}H + 编码产物」，不算 sync/delete/行 diff
for p in places (按 row/z/id 排序):
    ... attention::place_allowed / epoch 校验 / 池中结果取用 ...
    loc = CSI {row};{col}H
    if place_budget && place_bytes + len(loc) + len(enc) > place_budget:
        parallel::note_budget_defer()
        ++io_stats().parallel_budget_deferred
        replay_placement(p.id)      // 保留 id，下帧重放，不阻塞帧
        continue
    place_bytes += ...
    out += loc + enc
```

**关键**：预算是**逐条累计、按 place 排序顺序截断**，不是先算总量再整体放弃；前面的小 place 正常发，
从超预算那一条起全部 defer。`sync h`/`sync l` 与 commit 五步顺序完全不变，超时/异常路径仍发 `sync l`。
`task_trace` 记 `budget_defer: place sequence hit budget_bytes cap, id deferred to next frame`。

未配置 parallel 时 `place_budget=0`，整段是 no-op，R4 串行 `encode_place` 路径零变化。

---

## 4. `HOST_CALL` 真接入与数据面去占位

### `VAPOR8/HOST` 输入格式（不可变快照）

```
VAPOR8/HOST\n
<group>\n
<method>\n
<args_json>\n
```

工作线程解析 `args_json` 成 `VList`，调 `hostabi::host_call(group, method, args, out, failed)`——
该入口内部已「取表快照再解锁」，符合只读重入契约。

| 结果 | 返回 |
|---|---|
| 宿主接管且成功 | `json_dumps(out)`（真实 host.call 结果） |
| `VAPOR_ERR_NOT_FOUND` | `fallback:<group>.<method>` 显式标记（引擎回落中性默认） |
| 宿主返回错误 | `status=VAPOR_ERR_INTERNAL` + `error` 文本 |

每次真接入 `parallel_host_calls` +1。

### `VAPOR8/DATA` 输入格式

```
VAPOR8/DATA\n
<op>\n
<payload ...>
```

| op | 实现 |
|---|---|
| `sha256` | `sha256_hex(payload)` |
| `json_round` | `json_dumps(json_loads(payload))`（json_ir 编解码往返） |
| `or_verify` | `vapor_or_verify` 两阶段（needed + buf） |

旧格式（无魔数的 `Ctx 快照 JSON + 任务描述`）保持 `sha256_hex(in)` 兼容 R7。
**未知 op / 未知 kind 一律 `VAPOR_ERR_UNSUPPORTED` + `error="unsupported:..."`**，不再返回
`{"kind":..., "ctx":...}` 占位 JSON——避免"看起来成功了其实是占位"。

---

## 5. 写状态 API：从静默丢失到可观测拒绝

`app_abi.cpp` 的 7 个写状态入口开头加 `VAPOR_R8_GUARD_*`：

| 入口 | 工作线程调用时 |
|---|---|
| `vapor_app_render` / `vapor_app_set` / `vapor_app_dispatch` / `vapor_app_mount` / `vapor_app_dispatch_key` | 写空串到 buf，返回 needed=1 |
| `vapor_app_on_key` / `vapor_component_register` | 返回 `VAPOR_ERR_UNSUPPORTED` (=12) |

同时 `parallel::note_state_write(api)`：`parallel_state_write_touches` +1，
`task_trace` 记 `state_write_defer api=<name> (worker thread: write APIs must replay on main thread)`。
主线程一切照旧（守卫只在 `is_worker_thread()` 为真时触发）。

**为什么要做这一步**：R7 契约说「回调内只读重入，写状态 API 结果回主线程重放」，
但实现里 `PLUGIN_RENDER` 传的是只读上下文，插件若调 `State::set` 之类只会静默不生效。
R8 让它**明确失败且可查**，而不是把契约性丢失伪装成随机 bug。

**仍未做**：真正的重放队列（`ReplayEntry{api, app, args}` + `frame_tick` drain）。难点在 app 句柄
生命周期与重放时点，属于 R9。

---

## 6. 四条红线（R7 原样保留）

1. **不并行 diff / 写 pty / commit**，也不把 cost 当优先级。
2. **工作线程不碰 State / App / TTY / `io.write`**；只读重入，写类 API 明确拒绝。
3. **不用阻塞式等待换完整性**——只等 deadline，迟到结果按 epoch 丢弃或 defer。
4. **并行不等于列级脏区**：`dirty_rows` 仍只到行，cell 网格 / Unicode 占位符 / z-index 合成器依旧未做。

`vapor_io_t`（72B）与 `tty_out` 七个调用点**一个都不动**；`worker_write_touches` 仍须为 0。

---

## 7. 验证

```bash
make test            # 501 项旧断言 + 39 项 R8 断言 = 540
make test_ctypes     # 147 项旧 + R8 跨语言实证
```

`tests/test_boundary_abi.c` 覆盖：R8 修订契约与老插件视图、**所有描述符尺寸不变**、
7 个 epoch 同步切换点、显式 `parallel_epoch_bump`、HOST_CALL 真实 payload 与 fallback 标记、
工作线程写状态被拒 + trace 留痕、DATA 三种 op、未知 kind 明确 UNSUPPORTED、
`budget_bytes` 截断（无 `a=T` 字节、sync h/l 仍在、宽预算后 place 恢复）、视图扩列。

---

## 8. R9 已补齐 / R10 明确不做

- ✅ **R9 已补齐**：写状态 API 主线程重放队列、cost 真实耗时剖析、
  `VAPOR_TASK_PLUGIN_RENDER` 从 C ABI 绑定真实回调、effect name 反查组件归属
  （详见 `docs/REPLAY_ABI.md`）。
- 注意力直接驱动 `auto_refresh` 调度。
- Cell 网格 / Unicode 占位符 / z-index 合成器 / 真实图像解码与像素重采样。

**装配顺序不变**：`io_install` → `caps_install` → `parallel_install` → `host_install` →
`component_register` → `app_create*` → 渲染循环 → 清理（`task_drain` 早于 `fini`）。
