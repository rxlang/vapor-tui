# R9 ABI 规范：收口（写状态重放 / 真实耗时剖析 / 组件真绑定 / effect 归属）

R9 不做新模型，只把 R8 留下的「半条边界」和「静默占位」类能力全部接上执行机构。
**总决断不变**：并行的是产出副作用之前的昂贵纯计算，`exec_ops`/`join_lines`/`merge_window`/
`tty_out`/commit 五步永远单线程串行；工作线程只产结构化产物，绝不碰 pty。

上游：`docs/PARALLEL_ABI.md`（R7）、`docs/BOUNDARY_ABI.md`（R8）、`docs/ATTENTION_ABI.md`（R6）。
整体拓扑：`docs/ARCHITECTURE.md`。

---

## 0. 四刀

| R8 剩余 | R9 处理 |
|---|---|
| 写状态 API 只「明确拒绝」，完整主线程重放队列留待 R9 | **重放队列**：worker 只记 opaque token + 不可变字符串参数，主线程 `frame_tick` / `app_render` / `app_frame_tick` / 显式 `parallel_replay_drain` 重放；app 已释放 → dropped，绝不 deref 悬垂句柄 |
| `cost` 是字节启发式，`us_used` 只记录不利用 | **真实耗时剖析**：每任务完成时按 kind 喂 EMA，`submit` 未填 cost 时用 `derived_cost`；`cost_hint` 从组件描述符真正落地到注册表与任务图 |
| `PLUGIN_RENDER` 不能从 C ABI 绑定真实回调 | **真绑定**：`VAPOR9/RENDER` 快照格式按 tag 取组件注册表快照，在 worker 里调真实 `desc.render`；不改 `vapor_task_desc_t` |
| `effect:0` 假 key，effect 归属不可查 | **归属反查**：`parallel_effect_owner(key, tag)` 绑定，`frame_tick` 用 tag 作 attention key，并记 `effect_trace` |

---

## 1. R9 追加段的确切形状

| 项 | 值 |
|---|---|
| `VAPOR_ABI_VERSION` | **仍为 1** |
| `VAPOR_ABI_REVISION` | **9**（仅信息位） |
| `vapor_abi_t.struct_size` | `VAPOR_ABI_SIZE_R9` = **1320**（R8 1264 → +56，7 个函数指针） |
| 新增能力位 | `REPLAY_QUEUE (1<<22)` / `COST_PROFILE (1<<23)` / `EFFECT_OWNER (1<<24)` |
| `vapor_abi_capabilities()` | **33554431**（0x1FFFFFF，25 位全 1） |
| **既有描述符尺寸** | **全部不变**（`vapor_io_t` 72、`vapor_task_stats_t` 96、`vapor_task_desc_t` 104、`vapor_task_result_t` 192、`vapor_parallel_t` 48、`vapor_attention_stats_t` 112、`vapor_component_desc_t` R4=56 / R7=64） |

延续 R8 的克制：**只追加函数指针**。新计数/视图一律走 `parallel_stats` JSON + `task_trace`，
不进描述符（R7 修过 stats 依赖 `struct_size` 截断写入的回归）。

### R9 函数组（7 个）

| 函数 | 作用 |
|---|---|
| `parallel_replay_drain` | 宿主显式触发主线程重放 |
| `parallel_replay_applied` / `parallel_replay_dropped` | 重放成功 / 丢弃累计 |
| `parallel_cost_observe(kind, us)` | 手动喂样本（自动样本由 execute 完成时喂） |
| `parallel_cost_profile` | per-kind `samples` / `ema_us` / `derived_cost` JSON |
| `parallel_effect_owner(key, tag)` | effect key → 组件 tag 绑定 |
| `parallel_effect_trace` | 归属命中记录 JSON |

---

## 2. 写状态 API 主线程重放队列

### 入队（worker 侧）

7 个写状态 C ABI 入口的 guard 改为构造 `ReplayEntry`：

```c
struct ReplayEntry {
    int32_t  api;          // RP_APP_SET / DISPATCH / DISPATCH_KEY / ON_KEY / ...
    uintptr_t app_token;   // 只记 opaque 句柄值，worker 绝不 deref
    std::string a, b, c;   // 序列化参数，不持 Value / 句柄引用
};
```

| API | 是否入队 | 参数序列化 |
|---|---|---|
| `vapor_app_set` | ✅ | `v` 经 `vapor_value_encode(VAPOR_DATA_JSON)` 成文本，主线程 decode 回来 |
| `vapor_app_dispatch` | ✅ | `(event, target, args_json)` 三串 |
| `vapor_app_dispatch_key` | ✅ | `(name, args_json)` |
| `vapor_app_on_key` | ✅ | `(name, expr)`，主线程重放时构造等价 lambda |
| `vapor_app_render` / `vapor_app_mount` | ❌ 帧动作，拒绝且不重放（避免重复输出） |
| `vapor_component_register` | ❌ 无 app 句柄，拒绝且不重放 |

入队时仍 `state_write_touches` +1，`task_trace` 记
`state_write_defer api=<name> (queued for main-thread replay)`；**返回值与 R8 一致**
（size 类返回 needed=1 且写空串，status 类返回 `VAPOR_ERR_UNSUPPORTED`），所以 R8 调用方零变化。

### 重放（主线程）

```
frame_tick 开头 / vapor_app_render / vapor_app_frame_tick / parallel_replay_drain
└─ drain_replay():
     swap 出整批（持 g_mu），解锁后逐条：
       app_alive(token)?  ← app_abi 的 g_live_apps 存活表（create 登记 / free 注销）
        否 → replay_dropped++, trace "replay_drop app_token expired"
        是 → replay_apply(entry): ap(a)->set/dispatch/dispatch_key/on_key
             成功 → replay_applied++, trace "replay_apply api=N ok"
             失败 → replay_dropped++, trace "replay_drop status=N"
```

`app_create*` 成功时把 `vapor_app_t*` 插入存活表，`vapor_app_free` 注销后再 `delete`。
worker 全程只把指针当整数 token 用，重放前必查存活表 —— 这是「app 句柄生命周期」的确切答案。
**重放发生在主线程、早于本帧任何渲染**，所以 `App::set` 触发的 effect 仍走串行主路径。

`vapor_app_render` 是自动 drain 点之一：实测 worker 里 `app_set(n=42)` 后，宿主下一次
`app_render` 直接返回 `line 42`，而不是 `line 1`。

---

## 3. 真实耗时剖析

```
execute() 完成 → cost_observe_record(kind, us_used)   // EMA: ema = 0.7*ema + 0.3*us
submit()       → derived_cost = cost_from_profile(kind, d.cost)
                 // d.cost > 0 或 cost_hint > 0 时原样优先；否则 max(1, ema_us)，上限 2^20
```

`cost` 仍**只是槽内序与入池资格**，不是优先级；lane 仍由 attention.weight 决定，
budget 仍定槽数与 deadline —— 三者不合并成一个标量（R7 硬决策 2 不变）。

`vapor_component_desc_t.cost_hint`（R7 纯追加字段）现在真正落地：
`component_register` 按偏移读入 `CompEntry.cost_hint`，`frame_submit` 为已注册 ABI 组件生成
`PLUGIN_RENDER` 任务时用它作为显式 cost。

`parallel_cost_profile` 返回 `[{kind, samples, ema_us, derived_cost}, ...]`；
`parallel_cost_observe` 允许宿主喂外部样本（拒绝 `us<=0`）。
`parallel_stats` 视图同时扩 `cost_profile` / `effect_trace` / `replay_applied` / `replay_dropped`。

---

## 4. `PLUGIN_RENDER` 真绑定

不改 `vapor_task_desc_t`（104B）。约定输入快照格式：

```
VAPOR9/RENDER\n
<tag>\n
<ctx_json>\n
```

worker 解析后调 `appabi::component_snapshot(tag)` —— 该函数**取 `g_mutex` 表快照再解锁**，
返回 `{render, shared_ptr<void> owner, owner_begin, owner_end, cost_hint}`；
接着构造借用 `vapor_component_ctx_s{nullptr, ob, oe}`（只读访问器不 deref rc），调真实
`desc.render`，把返回值 `stringify` 成结构化产物。

- 已注册 tag → 真实 payload（跨语言实证：Python 注册的 `py_tag` 从 C ABI 提交能真跑）。
- 未注册 tag → `status != OK` + `error="component not registered: <tag>"`。
- `user` 由 `shared_ptr<void>` 保活，deleter 等 owner 的任务全部结束（沿用 R7 生命周期）。
- `frame_submit` 现在也遍历 `abi_component_names()` 自动生成组件渲染任务。

**仍是只读重入**：回调内写状态 API 走第 2 节的队列，不直接改 State。

---

## 5. effect 归属反查

`App::frame_tick` 原来给 `attention::effect_order` 传 `"effect:0"` 这种假 key（所有 effect 平权）。
R9：`parallel_effect_owner("effect:0", "panel")` 绑定后，`frame_tick` 用 **tag** 作 key，
于是 `attention::weight_of(tag)` 与 `recompute_allowed(tag)` 直接复用 R6 的统一权重/预算面；
命中时 `effect_trace` 记 `{key, owner, weight, decision}`。

`parallel_effect_trace` 返回该记录的 JSON 列表；`parallel_effect_owner` 校验空参数。

---

## 6. 四条红线（R7/R8 原样保留）

1. **不并行 diff / 写 pty / commit**，也不把 cost 当优先级。
2. **工作线程不碰 State / App / TTY / `io.write`**；只读重入，写状态 API 入队回主线程。
3. **不用阻塞式等待换完整性**——只等 deadline，迟到结果按 epoch 丢弃或 defer。
4. **并行不等于列级脏区**：`dirty_rows` 仍只到行。

`vapor_io_t`（72B）与 `tty_out` 七个调用点**一个都不动**；`worker_write_touches` 仍须为 0；
commit 五步、`CSI ?2026 h/l`、epoch 同步 bump、budget 截断全部不变。

---

## 7. 验证

```bash
make test            # 540 项旧断言 + 42 项 R9 断言 = 582
make test_ctypes     # 181 项旧 + R9 跨语言实证
```

`tests/test_replay_abi.c` 覆盖：R9 修订契约与老插件视图、**所有描述符尺寸不变**、
worker 写状态入队 → `app_render` 自动 drain 使 `line 1` 变 `line 42`、
app 释放后 token 过期 → dropped 且不 deref、`PLUGIN_RENDER` 真实 payload 与未注册 tag 错误、
`frame_submit` 自动生成组件任务、cost EMA / `derived_cost` / 自动样本、
effect 归属绑定与视图、帧文本不含池信息、清理。

`tests/test_expr_abi_ctypes.py` 的 R9 段实证：从 Python 注册组件经 C ABI 任务真调用、
cost 剖析视图、effect 归属绑定、`parallel_stats` 扩列。

---

## 8. R10 已落地 / R11 才启动（需要独立决断，不是 ABI 追加能承载的）

- **Cell 网格对象**、**Unicode 占位符**、**z-index 合成器**：要动 `vector<string>` 模型根与
  `join_lines`/`merge_window`/`patch_spans`，属于渲染模型换代，不是函数表追加。
- **真实图像解码 / 像素重采样**：编码器目前只按确定性载荷构造出口字节形状。
- 注意力直接驱动 `auto_refresh` 调度、`budget_ms` 与 `io.now` 全链路对齐。

**R10 已落地**的是契约闭环而非模型升级：A5 响应式只读诊断、B1 滚动契约表、B2 终端杂项表、
D4 统一 trace 总线与帧历史（详见 `docs/R10_ABI.md`）。C 组模型重构成 R11 独立修订。

与 R4 图形落地时一样，这几项应先给一份硬决策表再动工，避免把「可嵌入 TUI 运行时」
悄悄改成另一种渲染协议。
