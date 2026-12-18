# R10 ABI 规范：契约闭环 + 历史悬空债（A5 / B1 / B2 / D4）

## 0. 本轮决策

按候选清单 ABCD 自选四条，**不碰冻结面**：

| 组 | 项 | 决策 | 落地 |
|---|---|---|---|
| A | A1/A2/A3 | R9 已落地 | — |
| A | **A5 响应式只读诊断** | ✅ 本轮 | `vapor_reactive_diag` + `app_json("reactive_diag")` |
| A | A4 App 构造面补全 | ⏸ 推迟 | 句柄参数变多，收益低于 B 组历史债 |
| B | **B1 滚动契约表** | ✅ 本轮 | `vapor_scroll_t`；两个悬空工具函数接上真实调用点 |
| B | **B2 终端杂项能力表** | ✅ 本轮 | `vapor_term_misc_t`；OSC52/标题/bell/光标/raw/mouse_caps |
| B | — | 新表，不塞 72B io 表 | 遵守冻结面 |
| C | C1/C2/C3 | ❌ **整体推迟** | 需要独立硬决策表（§8）与一次模型重构，非函数表追加可承载 |
| D | **D4 统一 trace / 帧历史** | ✅ 本轮 | `vapor_trace_sink_t` + `trace_bus_ingest` + `frame_history` 三模式 |
| D | D1/D2/D3/D5 | ⏸ 按需增量 | 低风险，留给后续 |

**口径修正**：清单里"caps 已用 22 位（0x3FFFFF）"是 R8 快照。R9 已用 `1<<22/23/24`，
实际 25 位；R10 用 `1<<25`~`1<<28`，**剩 `1<<29`~`1<<31` 共 3 位**。
`caps` 是位掩码，不当版本号用。

---

## 1. 冻结面（一字未改）

- `VAPOR_ABI_VERSION` 恒为 1；`VAPOR_ABI_REVISION=10` 仅信息位。
- `vapor_io_t` **72B**、`tty_out` **七个调用点**、commit 五步顺序。
- **任何既有描述符尺寸**：`vapor_task_stats_t` 96 / `vapor_task_desc_t` 104 /
  `vapor_task_result_t` 192 / `vapor_parallel_t` 48 / `vapor_attention_stats_t` 112 /
  `vapor_component_desc_t` R4=56 R7=64 / `vapor_caps_t` 72 / `vapor_graphic_intent_t` 104。
- 参数借用 / 句柄归调用者、状态码 + 线程局部 `last_error`、异常不跨边界与线程、
  插件按 id 区间回滚、任务按 epoch 取消、只等 deadline。

R8 特意只追加函数指针，是因为 R7 被"扩 stats 描述符 → 调用方未初始化 `struct_size` → 读到垃圾"
咬过。**R10 因此选择「纯追加指针 + 新建带 `struct_size`+`abi_version` 打头的描述符」**，
新统计一律固定写完整描述符（`scroll_stats` 不依赖调用方初始化），并重走 `parallel_stats` JSON
视图与 `task_trace` 旁路的成熟路径。

### 形状

| 项 | 值 |
|---|---|
| `VAPOR_ABI_SIZE_R10` | **1456**（R9 1320 → +136，17 个函数指针） |
| `vapor_abi_capabilities()` | **536870911**（0x1FFFFFFF，29 位全 1） |
| 新能力位 | `SCROLL (1<<25)` / `TERM_MISC (1<<26)` / `REACTIVE_DIAG (1<<27)` / `TRACE_SINK (1<<28)` |
| 新描述符 | `vapor_scroll_t` 56B、`vapor_scroll_stats_t` 56B、`vapor_term_misc_t` 64B、`vapor_trace_sink_t` 32B |

`fill_r10()` 只在函数表末尾追加，`caps_bits()` 只在 `caps()` 聚合末尾按位或 —— R1~R9 插件视角
全部有效（已加断言实证）。

---

## 2. B1 滚动契约表

**二选一契约里选「引擎持 ring buffer + 视口」**，宿主通过回调接管滚动区/滚动动作/scrollback。
`vapor_io_t` 冻结，故必须另开新表（不能改 72B）。

```c
typedef struct vapor_scroll {
    uint32_t struct_size, abi_version;
    vapor_scroll_region_fn set_region;  /* CSI {top};{bottom}r 由引擎生成 */
    vapor_scroll_move_fn   scroll;      /* CSI nS / nT */
    vapor_scroll_view_fn   view;        /* 宿主提供 scrollback 视口内容（可选） */
    vapor_scroll_attach_fn attach;      /* 通知 ring buffer 容量变化（可选） */
    void* user; vapor_destroy_fn_t destroy;
} vapor_scroll_t;
```

**还掉历史悬空债**：`util.cpp` 的 `decstbm()` 与 `scroll_shift()` 此前**只有定义无调用点**，
`io_stats().scroll_ops` 是空转计数。现在 `vapor_scroll_apply(prev, next, down, buf, cap)` 是二者
真实调用点：

```
out  = decstbm(region_top, region_bottom)
shift = scroll_shift(prev, split_lines(next), down)   // 内部累加 scroll_ops
active = !shift.empty()                              // 相同帧不发滚动指令、不打扰宿主
if active: set_region(top,bottom) → scroll(n,down) → host_scrolls++
ring.push(next 行), 超 ring_size 丢最旧; viewport_top 跟随
emit_bytes(out)        // 统一走 R2 io_write，不新增 tty_out 调用点
trace_bus_emit("scroll", ...)
```

实测 `prev="aaa\nbbb"` / `next="aaa\nccc"` → `CSI 1;24r` + `CSI 1S` + `CSI 1;1H ccc CSI K`，
`scroll_ops>=1`、`host_scrolls>=1`；**相同帧**时 `scroll` 回调不触发。
`view` 回调装了走宿主视口（实测 `HOST-SCROLLBACK-VIEW`），没装读引擎 ring buffer 视口。
`scroll_stats` 固定写完整 `vapor_scroll_stats_t` 并自填 `struct_size`/`abi_version`。

---

## 3. B2 终端杂项能力表

`vapor_term_misc_t` 五个回调 `clipboard / title / bell / cursor / raw_mode`，`vapor_term_misc_emit(op, text)`：

| op | 字节形状 | 宿主回调 |
|---|---|---|
| 0 | `ESC ] 52 ; c ; <base64(text)> BEL` | `clipboard` |
| 1 | `ESC ] 0 ; <text> BEL` | `title` |
| 2 | `BEL` | `bell` |
| 3 | `CSI <1..6> q`（非法值回落 1） | `cursor` |
| 4 | `CSI ? 1 h`（raw mode 归属通知） | `raw_mode` |
| 5 | 无字节；`mouse_caps` 经 trace 总线外露 | — |

`install` 时发一次 raw mode 归属通知；所有字节同时走 `hostabi::io_write`（R2 既有出口）与
宿主回调，**不新增 `tty_out` 调用点**；越界 op 返回 `VAPOR_ERR_UNSUPPORTED`。

---

## 4. A5 响应式只读诊断

`vapor_reactive_diag(app, buf, cap)` 与 `app_json(a, "reactive_diag")` 同视图，只读返回：

```
refs / computed / methods / effects / frame_hooks / regions / key_handlers / mouse_handlers
render_seq / frame_seq / frame_dirty / mounted / closed / vapor_mode
defer_reason（none | attention_budget | task_deadline | place_budget_bytes）
attention_defer / task_deferred / diff_mode / readonly=1
```

`readonly=1` 是契约声明：**只给读，不给 C 写**。不给 ref/effect/computed 暴露任何写入口
（引擎是单线程事件循环，暴露写等于把实现细节写进契约）。

---

## 5. D4 统一 trace 总线与帧历史

`vapor_trace_sink_t`（`emit(source, message, now)` + `user` + `destroy`）装上后，
`trace_bus_emit` 汇入所有来源；`g_history` 上限 200 条，`seq` 单调，`now` 取 `io.now`。

**汇流不是空壳**：`trace_bus_ingest()` 在 `trace_sink_install` 与 `app_json("debug_trace")` 时
被调用，把 `task_trace` 摘要、`attention` 统计、`io_stats`、`attr.diff_mode`、`caps.probe_epoch`
转成总线记录；`scroll_apply` / `term_misc_emit` / `frame_history` / 手动 `vapor_trace_emit`
各自 emit。实测 `trace_history` 同时含 `scroll`/`term_misc`/`task_trace`/`attention`/`io_stats`/`caps`/
`host` 七类 source，`app_json("trace_history")` 同视图。

`vapor_frame_history(app, n, mode, buf, cap)` 三模式，**全部只读**：

| mode | 语义 |
|---|---|
| 0 | `App::frames` 的 JSON 列表 |
| 1 | 录屏导出：帧文本以 `\n` 拼接 |
| 2 | 裁剪统计 `{total, selected, start, readonly:1}`，**不真删 frames** |

总线回调取表快照再解锁，可重入任意 `vapor_*`；异常不跨线程。

---

## 6. 四条红线（R7~R9 原样保留）

1. 不并行 diff / 写 pty / commit，也不把 cost 当优先级。
2. 工作线程不碰 State / App / TTY / `io.write`；只读重入，写状态 API 入队回主线程。
3. 不用阻塞式等待换完整性 —— 只等 deadline，迟到结果按 epoch 丢弃或 defer。
4. 并行不等于列级脏区，`dirty_rows` 仍只到行。

`vapor_io_t` 72B 与 `tty_out` 七个调用点一个都不动；`worker_write_touches` 仍须为 0；
commit 五步、`CSI ?2026 h/l`、epoch 同步 bump、budget 截断、重放队列全部不变。
**R10 四组能力全部默认关闭**，装表才有行为，R1~R9 路径零变化。

---

## 7. 验证

```bash
make test            # 全量 701 项（含 55 项 R10 + 64 项 R11）
make test_ctypes     # 全量 242 项跨语言实证
```

`tests/test_r10_abi.c` 覆盖：冻结面与所有既有描述符尺寸、新表尺寸、R1~R9 插件视角有效、
两个悬空工具函数的真实调用点与 `scroll_ops`/`host_scrolls`、相同帧不打扰宿主、宿主视口委托、
六个 misc op 的字节形状与回调、只读诊断视图、七类 source 汇流、`io.now` 时钟、
帧历史三模式、帧文本零污染、清理顺序。

`tests/test_expr_abi_ctypes.py` 的 R10 段从 Python 定义并安装三张新表，实证回调/字节/视图。

---

## 8. C 组已在 R11 启动：硬决策表（已裁决）

C 不是函数表追加，而是**在引擎与 `vapor_io_t` 之间插一层结构化绘制面**，
动 `vector<string>` 模型根与 `join_lines` / `merge_window` / `patch_spans`。开工前需冻结：

| 决策点 | 选项 | 影响 |
|---|---|---|
| D1 模型 | `Cell{cp,style,width}` 网格 + Layer 列表，还是保留行字符串只加旁路网格 | 决定 R5 混合 diff 的逐行决策落到哪个对象 |
| D2 diff | `(row,col)` 脏矩形 / 脏区合并阈值 / 宽字符占位符 | Unicode 占位符与 z-index 合成器的前提 |
| D3 sink | `write` 降级 raw passthrough，backend 拿 `draw_cell`/`dirty_rect`/`compose` | 直接冲撞「`tty_out` 七调用点不动」这条红线，必须显式解绑或双轨 |
| D4 图形 | `vapor_graphic_t`(id/placement/z/delete_cb) 与帧 diff 联动；接单文件图像库解码 PNG/JPEG | 现在编码器只构造确定性出口字节形状，不做解码 |
| D5 兼容 | R1~R10 全部能力面在旧行模型上继续可用，还是一次性切换 | 决定是一次重构还是双轨长期并存 |

A/B 组都不依赖 C，反过来 C 依赖 A 的契约稳定 —— R10 正是先把 A/B/D 的契约闭环做完，
给 R11 留一个干净起点。**R11 已按此表落地 C1/C2/C3 与 D3**（用户授权放宽红线），
实际裁决见 `docs/R11_ABI.md` §0/§5。

**R11 明确不做**：网络/RPC/进程间 ABI、可写响应式/调度器 ABI、C++ 异常或 STL 类型的"ABI"、
给无状态内部模块单独套 C 接口（它们应作为 `vapor_abi_t` 函数指针暴露）、改 `vapor_io_t` 尺寸
或任何既有描述符尺寸。
