# R4 → R14 修订纵览：从字节流打印机到可嵌入 TUI 运行时

> 本文回答一个问题：**这 11 轮修订到底干了什么**。
> 逐轮的完整契约在各 `docs/*_ABI.md`；本文给的是主线、每轮的落地与确切形状、
> 以及贯穿始终的设计约束，供上下文丢失时快速接上。

## 0. 起点：R1~R3 结束时站在哪

| 轮 | 做了什么 | 函数表 |
|---|---|---|
| R1 | 纯 C 表达式扩展 ABI（`vapor_value_t` / `vapor_ctx_t` / 51 个指针）：自定义函数、常量、属性钩子、`dlopen` 插件、状态码与 `last_error` | 408 |
| R2 | `vapor_io_t`(72B) / `vapor_host_t` + 数据面编解码；方向从「入站注册」补成「出站回调」 | 536 |
| R3 | `vapor_app_t` 控制面 + 组件渲染器 + 9 个 ctx 访问器；非 C++ 宿主第一次能驱动完整一帧 | 776 |

**但模型根没变**：`std::vector<std::string>` 的行、行级 `merge_window` diff、
`tty_out` 单一 sink 输出已拼好的 ANSI 字节串、滚动区/scrollback 归终端、图形没有身份。

用户当时的四问——字符网格还是分层绘制指令、滚动与 scrollback 谁管、写 pty 的出口是单一
sink 还是每个 backend 自己拼序列、图形是特殊 cell / overlay / 外部协议句柄——
把这条根暴露得很清楚：**现在是把终端当字节流打印机用**。R4 起的所有工作，
都是在不砸掉 R1~R3 契约的前提下，一层层往这个模型里加能力。

## 1. 四个阶段

```
阶段一 R4~R6  给字节流模型装旁路      图形意图 / 命名属性与列 diff / 注意力面
阶段二 R7~R9  把旁路工程化            固定池并行 / 边界补齐 / 重放·剖析·归属
阶段三 R10~R12 契约闭环与结构化      滚动悬空债 / trace 总线 / C 组模型升级 / 构建系统
阶段四 R13~R14 清单收口与应用语义     caps 后继 / A2·A4·D1·D2·D4·D5 / 动画·页面·CSS·模块
```

一个反复出现的模式：**先有旁路，再有预算面，再有并行与生命周期，最后才敢动模型根**。
R4 的图形意图、R5 的属性 span、R6 的注意力权重，都是「新能力以旁路接入、默认关闭、
老路径零变化」；到 R11 才真正把 Cell 网格 + 指令总线做成结构化绘制面，
到 R13 才让 commit 五步改道到这个面上。

## 2. 一张总表

| 修订 | 函数表 | 新增指针 | 新能力位 | 主要落点 | 断言 | 规范 |
|---|---|---|---|---|---|---|
| R3（基线） | 776 | — | — | `app_abi.cpp` | 45 | `APP_ABI.md` |
| **R4** | 856 | +10 | `GRAPHIC/FRAME/CAPS` | `graphic.cpp` | 70 | `GRAPHIC_ABI.md`、`R4_DESIGN.md` |
| **R5** | 992 → 1000 | +17 → +1 | `ATTRS/SELECTOR/COL_DIFF` | `attr.cpp` | 76 | `ATTR_ABI.md` |
| **R6** | 1120 | +15 | `ATTENTION` | `attention.cpp` | 53 | `ATTENTION_ABI.md` |
| **R7** | 1216 | +12 | `PARALLEL/TASK` | `parallel.cpp` | 56 | `PARALLEL_ABI.md` |
| **R8** | 1264 | +6 | `REPLAY` | `parallel.cpp` | 39 | `BOUNDARY_ABI.md` |
| **R9** | 1320 | +7 | `REPLAY_QUEUE/COST_PROFILE/EFFECT_OWNER` | `parallel.cpp` | 42 | `REPLAY_ABI.md` |
| **R10** | 1456 | +17 | `SCROLL/TERM_MISC/REACTIVE_DIAG/TRACE_SINK` | `r10_abi.cpp` | 55 | `R10_ABI.md` |
| **R11** | 1600 | +18 | `CELL_GRID/DRAW_BUS/GRAPHIC_HANDLE` | `r11_abi.cpp` | 64 | `R11_ABI.md` |
| **R12** | 1600（不动 ABI） | 0 | 0 | `Makefile` / `CMakeLists.txt` / `tools/` | — | `BUILD.md` |
| **R13** | 1880 | +35 | **0（caps 用满）** | `r13_abi.cpp`、`stb_image.h` | 66 | `R13_ABI.md` |
| **R14** | **2152** | +34 | **0（命名能力）** | `r14_abi.cpp`、`examples/modules/` | 105 | `R14_ABI.md` |

`abi_version` 全程恒为 1；`VAPOR_ABI_REVISION` 是信息位（当前 **14**）。
导出符号 R3=96 → R14=**268**；`make test` 从 246 → **872**，`make test_ctypes` 从 44 → **303**。

## 3. 逐轮详解

### R4 · 图形意图旁路 + 帧边界 + 能力探测（856B）

**要解决**：图形在模型里没有身份；OSC8 只是行内字节，跟文本同生共死。

- `vapor_graphic_intent_t`(104B) + epoch 注册表（新增 / 需重放 / 需删除三集合，
  与 `frames` ≤200 对齐）；`ctx_graphic_key` 用 FNV-1a 生成稳定 id；`.or` IR 新增
  `Op::Graphic`（opcode 6，双向编解码）。
- 帧边界挂 `App::do_render` 的 `render_seq`，三条渲染路径一起生效；commit 顺序
  `sync h → delete → merge_window 行 diff → 按 row 排序的 place → sync l`，异常路径也释放冻结帧。
- `vapor_caps_t` 探测状态机（`a=q,t=d,f=24` → XTVERSION → XTSMGRAPHICS → `CSI 16 t` → DA1 屏障），
  tmux 不发查询、不按 `TERM_PROGRAM` 分支；`provide("caps")` inject 给组件只读。
- 四编码器：halfblock（默认 `▀`+24 位色）、Sixel（`DCS q`）、Kitty（强制 `t=d` in-band）、
  iTerm2（每帧全删全放）；tmux `ESC P tmux;` 信封 ESC 双写；失败/超 `max_bitmap_bytes` 回落 halfblock。
- 两处必改点：DEDUP 加「本帧 intent 非空不得跳过 commit」；`replay()` 按 epoch 从注册表重放
  place，**绝不反解字节**。

**边界**：编码器只构造确定性载荷的出口字节形状，不做真实图像解码（R13 才补）。

### R5 · 命名属性 / 属性选择器 / 列级脏区 diff（992 → 1000B）

**要解决**：用户点出「改三个字符要重画三行，列只要一列」。

- `vapor_attr_bits_t` 位掩码注册表（bold/dim/italic/underline/... + 自定义 SGR 参数）、
  `vapor_attr_span_t`(80B) 按 `(row,col,w)` 声明、CSS 风格选择器
  `[bold] [!dim] #tag @row @row:col @r1-r2:c1-c2`。
- 列级 `column_bytes` 按水平 run 合并；`VAPOR_DIFF_AUTO` 整帧二选一。
- 用户随后指出「行+列 diff 可以混和一起用」→ 追加 `VAPOR_DIFF_HYBRID`（+8B，第 1000 字节），
  每行比较「整行重画」与「该行列级定位」的字节成本，密集变化行走 LINE、稀疏行走 COLUMN，
  两种序列合并成同一份 diff 产物交给 commit 第 3 步。

**关键实证**：
```
prev = "abcdefghij\nabc\ndef"    next = "aXcXeXgXiX\naXc\ndXf"
line_rows=1  column_rows=2
全行级 43B   纯列级 50B   混合 33B   saved=10B   cheaper than BOTH: yes
```
`AUTO` 只能在 43/50 里挑，拿不到 33。

**形状细节**：`vapor_col_stats_t` 末尾扩混合字段（48→72B），按调用方 `struct_size` 决定写多少；
重构出 `DiffResult` + `RowRuns`，底层只算不写全局 stats，避免多次估算互相覆盖。

### R6 · 组件注意力机制（1120B）

**要解决**：用户给的四路现成件散落着，缺「统一权重/预算面」那一刀——
`on_key/dispatch_key/HitRegion` 没有可读的 focus owner 导致 effect 平权；
`patch_spans` 返回脏行号却没和可见行区间求交；
`frame_tick`/effect 队列没有帧预算；昂贵探测/编码没绑定被注意的组件。

- 四路收编：`attention_focus()` 可读焦点；`do_render` 零副作用算等价脏行号 ∩ 视口 `[top,top+h)`；
  `budget_ops/bytes/us` + 权重排序与 `effect_order`；`probe_bind` 让探测与 place 只绑被注意组件，
  被 defer 的走 `replay_placement(id)` 保留 id 下帧重放。
- 公式：`weight = focus·focus_boost + in_viewport·visible_boost + dirty·dirty_boost
  + deps_hit·dep_boost + carried`，降序在预算内给
  `RECOMPUTE / REDRAW / GRAPHIC_PLACE / DEFER / SKIP`；`defer_carry` 防饿死。
- 候选集是 watch + HitRegion + 图形 intent tag + 属性 span tag + 组件注册表**并集**，
  收编而非另立模型。组件侧只给三个 `ctx_attention_*` 只读访问器。

**边界**：默认关闭，未装注意力面时四路拦截全部放行，R1~R5 零变化。

### R7 · 固定 worker pool（1216B）

**要解决**：费时的活儿交给固定的后台小组并行做，画面输出始终只走一条线。

- 三个量各管各的：`attention.weight → lane`（FOCUS/VISIBLE/OFFSCREEN 饥饿顺序）、
  `cost → 槽内降序 + 入池资格`（`BIND_COST` 把低 weight 高 cost 一律 defer）、
  `budget → 槽数 + deadline`，**不折算成标量**。
- 主线程一次性冻结 `State::ctx` + caps + intent 快照，`submit` 深拷贝成不可变输入；
  任务带 epoch，**代际过期直接丢弃**（不进 commit/frames/replay），**超时才是 defer**（下帧 reap）。
- `collect` 用条件变量只等 deadline 内已完成结果，不 join 全池；
  第 4 步 place 用池中已完成编码按 id 归位，未配 parallel 时完全回落 R4 串行 `encode_place`。
- 红线可实证：`tty_out` 与 `io.write` 各一处守卫，`worker_write_touches=0`；
  `plugin_unload` 在 `fini` 之前按 `[id_begin,id_end)` `task_drain`。

**边界**：`budget_bytes` 参与统计但不逐条截断 place；`cost` 是启发式估算；
写状态 API 在 worker 里静默不生效；`epoch_bump` 只挂 `check_resize`；
部分任务 kind 拿占位 JSON。这四条正是 R8/R9 的输入。

### R8 · 边界补齐（1264B）

不做新模型，只补 R7 的四条边界：

| 上轮边界 | R8 |
|---|---|
| `epoch_bump` 只挂 resize（**唯一可能出可见错字节**） | 挂到 `caps_install/clear/detect`、`io_install/clear`、`host_install`、`check_resize` 共 7 个切换点 + 暴露 `parallel_epoch_bump` |
| `budget_bytes` 是账面值 | 第 4 步逐条累计「`CSI row;col H` + 编码产物」，超预算 `replay_placement(id)` defer |
| `HOST_CALL` 拿占位 JSON | `VAPOR8/HOST` 真接 `hostabi::host_call`，跨语言实证返回 Python 侧 `PY-HOST-VFS`；未知 op/kind 明确 `UNSUPPORTED` |
| 工作线程写状态静默丢失 | 7 个写状态入口加只读守卫：明确拒绝 + `task_trace` 记 `state_write_defer` + 计数 |

**关键取舍**：R8 **只追加 6 个函数指针，不改任何既有描述符尺寸**。
R7 刚修过「stats 依赖调用方 `struct_size` 截断写入」的回归，扩 `vapor_task_stats_t`
会再次破坏 R7 调用方；新计数一律走 `parallel_stats` JSON 视图 + `IoStats` + `task_trace`。
这个克制延续到 R9、R14。

### R9 · 收口（1320B）

把 R8 剩下的半条做完：

- **主线程重放队列**：worker 只记 opaque token + 不可变字符串参数，主线程
  `frame_tick`/`app_render`/`app_frame_tick`/显式 `parallel_replay_drain` 重放；
  app 句柄存活表在 create 登记、free 注销，过期 token 直接 dropped，绝不 deref 悬垂句柄。
  实证：worker 里 `app_set(n=42)` 后宿主下一次 `app_render` 直接返回 `line 42`。
- **真实耗时剖析**：每任务完成按 kind 喂 EMA，`submit` 未填 cost 用 `derived_cost`；
  `cost_hint` 从组件描述符真正落地到注册表与任务图。
- **`PLUGIN_RENDER` 真绑定**：`VAPOR9/RENDER` 快照按 tag 取组件注册表快照，
  worker 调真实 `desc.render`；`vapor_task_desc_t` 一字未改。
- **effect 归属反查**：`parallel_effect_owner(key, tag)` 绑定后 `frame_tick` 用 tag
  作 attention key，复用 R6 权重/预算面，并记 `effect_trace`。

**修掉两个真问题**：`submit` 里持 `g_mu` 调 `cost_from_profile` 自锁（非递归锁）；
`drain_replay` 用了 `trace_locked` 却没持锁。另外 R7/R8 测试里硬编码的 caps 精确值
随修订递增误报，一并改成按能力位断言。

### R10 · 契约闭环 + 历史悬空债（1456B）

从候选清单自选四条（A5 / B1 / B2 / D4），C 组整体推迟：

- **最实在的一刀**：`decstbm()` / `scroll_shift()` 此前只有定义无调用点，
  `io_stats().scroll_ops` 是空转计数。现在 `vapor_scroll_apply` 是二者真实调用点——
  契约选「引擎持 ring buffer + 视口」，宿主通过 `set_region/scroll/view/attach` 接管。
  实测 `CSI 1;24r` + `CSI 1S` 进 io 后端，相同帧不打扰宿主。
  `vapor_io_t` 冻结 72B，所以全部另开新表，没塞进去。
- `vapor_term_misc_t` 覆盖 OSC52 / 标题 / bell / DECSCUSR / raw 归属 / mouse_caps 外露；
  `vapor_reactive_diag` 给 refs/computed/effects/render_seq/defer 原因（`readonly=1`）；
  `vapor_trace_sink_t` 把 `task_trace`/attention/`io_stats`/caps/debug_trace 等旁路汇成一条总线
  （实测七类 source 同现），`frame_history` 三模式含录屏导出与只读裁剪统计。

四张新描述符都带 `struct_size+abi_version`，既有描述符尺寸一字不改；`scroll_stats`
固定写完整描述符，不依赖调用方初始化——延续 R7 那次教训。四组全部默认关闭。
`caps=536870911`（29 位全 1，**剩 3 位**）。

### R11 · C 组模型升级（1600B）

用户授权「没有旧东西需要兼容，红线可以不执行」，但实现仍是**新增结构化绘制面**
而不是替换 `vector<string>` 模型根：

- `vapor_draw_t`：backend 拿结构化绘制描述（`draw_cell` / `dirty_rect` / `layer` /
  `compose` / `raw`），`raw` 是逃生舱；`vapor_graphic_t`(80B) 图形句柄化（id/placement/z/delete_cb），
  `removed` 帧 diff 联动；`vapor_probe_config_t` 让探测序列、白名单、超时可配。
- **C1/C2/C3 + D3**：Cell 网格 + Layer + 脏区 + z-index 合成、指令总线、图形句柄、
  探测可配。`caps` 至此 `0xFFFFFFFF`，**32 位用满**。
- §7 明确列出后续：caps 后继机制、注意力驱动 `auto_refresh`、commit 五步整体迁到结构化面、
  多套 backend 编码器、`vapor_key` 接编译产物缓存。

### R12 · 构建系统修订（不动 ABI）

产物全部收进 `build/`，`.so` 成为主产物，加编译缓存：

- 只编译**一套** `-fPIC` 对象同时供 `.so` 与可选 `.a` 复用，编译量 72 → 36 次；
  `soname=libvapor.so.1`，`VAPOR_ABI_BUILD` + `-fvisibility=hidden` 让动态符号表只有 C ABI 符号。
- `make check_shared` 用纯 C 宿主只链接 `-Lbuild -lvapor`（rpath `$ORIGIN`）跑通；
  `make install` 装 `.so`、公共头和 `vapor.pc`。
- 有 `ccache` 自动用；没有则用 `tools/vapor-cache.sh` 内容哈希缓存（编译器版本 + 完整命令行 +
  源文件 + 全部公共头），`make clean` 后仍命中。实测 clean 后重建 36 次全命中、0 次重编译。
- `make clean` 只删产物保留缓存，`make distclean` 连 `build/` 一起删；
  CMake 出源码目录改用 `cmake-build/` 避免撞车。

**取舍**：`hello`/`demo`/`test_core` 用 C++ 内部 API（hidden 掉了），仍链接 `.a`；
全部纯 C 示例/测试链接 `.so`。C ABI 是稳定契约，C++ 内部符号本来就不承诺导出。

### R13 · 清单收口（1880B，+35 指针）

一次性做掉 `tmp.txt` 剩余项与 `docs/R11_ABI.md` §7 后续：

| 组 | 落地 |
|---|---|
| caps 后继 | `vapor_abi_revision()` + `capability_query/names/count/negotiate`，命名能力不占 uint32 位 |
| A2 | `attention_auto_refresh` / `auto_refresh_tick` / `frame_budget_ms` / `frame_timing_view`，`ms_saved` 不再是账面值 |
| A4 | `app_create_full` / `app_create_html` / `app_on_key_event`（绑事件名）/ `app_construct_view` |
| C3 | `stb_image.h` 真实 PNG 解码 + 最近邻重采样写 `draw_cell`；`vapor_hyperlink_t` 把 OSC8 升格为带 id/placement 的对象 |
| D1 | `or_segments_align` / `or_inject_data` / `vapor_key` / `or_interop_view` |
| D2 | `vapor_parser_provider_t` 三级可接管 + 内建 f-string / 切片 / 推导式 / lambda 降级 |
| D4 | `<GraphicError>` 升格为 `graphic_error` 总线来源 |
| D5 | `vapor_plugin_meta_t` / `plugin_query` / 依赖声明 / 能力协商 |
| commit | 装 `vapor_draw_t` 后五步改道结构化阶段，**零 ANSI 字节** |

**红线裁决**：R12 的「`vapor_io_t` 72B / `tty_out` 七调用点 / commit 五步 /
既有描述符尺寸」仍是事实状态（没删改），但不再当作**拒绝实现的理由**。

18 个 R13 命名能力；`fill_r13()` 只在末尾追加，R1~R12 插件视角全部有效（已加断言实证）。

### R14 · 动画 / 页面 / CSS 语义 / 跨文件模块（2152B，+34 指针）

把四组应用语义需求**统一收编到已有的注意力面**，不另立渲染模型：

- **动画时间轴**：`vapor_anim_t` 带 duration / easing（linear、in、out、in-out、spring、bounce）/
  spring 刚度阻尼 / delay / repeat。`SPRING` 是真实阻尼解不是线性占位。
  `anim_tick` **只收集活动轨道的 target** 塞进 `attention` 脏集合，其余沿用 R6 公式与
  `defer_carry`/预算裁决。实测 27 个候选里只有 `panel` 拿到 RECOMPUTE（`ops_used=1`），
  `idle` 只是 REDRAW——整屏没被拖进重算队列。
- **降级联动**：同一次 tick 落地 R5 属性 span（进度条/光标闪/颜色渐变/面板滑入）
  与 R11 结构化 cell（`▀`+24 位色），CSS `fallback` 统一决定 halfblock/sixel。
- **页面栈**：`vapor_page_t` push/pop/back/replace、keep-alive 保留 store + 帧快照 + 焦点、
  返回恢复 focus owner；`set_page_scope` 让非当前页降权甚至 SKIP；
  非 keep-alive 页弹出即丢 store，保证作用域不污染。
- **CSS 语义**：`.vcss` 类/属性/状态选择器、变量、主题、`@extend`、级联
  （`.btn:focus` 同时命中基类）；`css_query` 回显合并 `props/bits/fg/bg/fallback`；
  另有等价的 `vapor_css_rule_t` 描述符 API。
- **工程化**：`.vcss/.vanim/.vpage/.vstore/.vtpl/.vmod` 六类跨文件资源，
  `module::symbol` 隔离 + `import`/`export` 授权，`.vanim` 配置注册成真实动画轨道。

**合成时钟**：宿主用 `anim_start`/`anim_tick` 传合成时间（< 1e9）时 `frame_begin`
不用墙钟自动 tick，保住测试/回放的确定性；`settle` 前重注入动画脏集合，
避免被无关的 `app_create` 渲染消费掉。

17 个 R14 命名能力。至此 `capability_names()` 共 **67** 项 = 32 位能力 + 18 R13 + 17 R14。

## 4. 三条贯穿始终的约束

**① 只追加，不改动既有描述符**
`abi_version` 恒为 1；函数表只在末尾加字段；插件用
`abi->struct_size >= VAPOR_ABI_SIZE_Rn` 判断可用修订。R8 之后连「扩诊断描述符」都避免，
新计数一律走 JSON 视图 + `IoStats` + `task_trace`，因为 R7 那次「按调用方 `struct_size`
截断写入」回归证明扩描述符会破坏老调用方。描述符固定写完整 `sizeof` 并自填
`struct_size`/`abi_version`。

**② 默认关闭 / 零开销回落**
R4 图形 caps、R6 注意力面、R7 parallel、R10 四组、R13 结构化 commit、R14 动画与页面栈，
全部「未装配时旧路径零变化」。`tty_out` 七个调用点、`vapor_io_t` 72B、commit 五步顺序
至今保留（R13 只是让装了 `vapor_draw_t` 的宿主**改道**，不是删掉字节路径）。

**③ 单一 sink 与 commit 串行**
并行的是「产出副作用之前的昂贵纯计算」；`exec_ops` 产行、`join_lines`、`merge_window`、
`tty_out`、commit 五步永远串行。工作线程只产结构化产物，
`worker_write_touches=0` 有守卫与断言实证。

## 5. 能力位耗尽与命名能力转向

```
R4  caps=32767       (15 位)   R9  caps=33554431     (25 位)
R5  caps=262143      (18 位)   R10 caps=536870911    (29 位，剩 3 位)
R6  caps=524287      (19 位)   R11 caps=0xFFFFFFFF   (32 位饱和)
R7  caps=2097151     (21 位)   R13 0 新位 → 18 个命名能力
R8  caps=4194303     (22 位)   R14 0 新位 → 17 个命名能力
```

`uint32` 用满后，能力发现从位掩码改为**按名字字符串**：
`vapor_abi_revision()` 给修订号，`capability_query(name)` 覆盖位能力 + 命名能力 +
宿主动态声明，`capability_names/count/negotiate` 完成枚举与协商。
后续加能力只需往名字表加条目，不再有「位数不够」这一天花板。

## 6. 数字曲线

| 指标 | R3 | R6 | R9 | R11 | R13 | R14 |
|---|---|---|---|---|---|---|
| 函数表字节 | 776 | 1120 | 1320 | 1600 | 1880 | 2152 |
| 导出符号 | 96 | 139 | 164 | 199 | 234 | 268 |
| `make test` | 246 | 445 | 582 | 701 | 767 | **872** |
| `make test_ctypes` | 44 | 122 | 181 | 242 | 275 | **303** |
| 自研代码（约） | 1.3 万行 | — | — | — | — | 约 2 万行 |

`docs/` 现 16 份规范 + 架构图，10 张 Mermaid 视图已同步到 R14。

## 7. 当前状态与后续

**R14 之后的构建优化轮（不动 ABI）**：修掉缓存 key 漏掉 36 个 `.hpp` 的静默过期对象缺陷
（改为 `exact`/`all` 双模式 + 别名双写）、`numeric.cpp` 独立规则裁剪 exprtk 并分节、
`.so`/C++ 链接 `--gc-sections`、`FAST=1` 开发档、编译选项 stamp、默认并行度跟随 `nproc`。
实测 `make clean && make` 38 命中 / 0 miss，详见 `docs/BUILD.md` §7.1。

**已闭环**：非 C++ 宿主（纯 C / Python ctypes）能装配 IO 后端、宿主服务、自定义组件、
图形编码器、动画轨道、页面栈与跨文件模块，并驱动完整一帧。`make test` 872 项、
`make test_ctypes` 303 项、`make check_shared` 全过；交付包排除 `build/`，
按用户习惯跳过解压复核。

**明确未做**（不是欠账，是留给 R15+ 的独立决断）：
- 多套结构化 backend 编码器各自实现 `vapor_draw_t`（ANSI / Sixel / Kitty / GUI）；
- `vapor_key` 接编译产物缓存、段划分对齐下沉到二进制布局；
- 语法扩展补齐格式规格、步长切片、嵌套推导式；
- CSS specificity / 媒体查询 / `@keyframes` 与 `transition` 联动；
- 页面栈接真实 App 生命周期（`mount/unmount` hooks）与帧快照回放；
- 模块懒加载与循环依赖检测；
- 完整 Cell 网格成为唯一模型根、Unicode 占位符、z-index 合成器、真实图像像素重采样
  （R13 已有 PNG 解码 + 最近邻，R14 已有 halfblock 降级，但 `vector<string>` 双轨仍在）。

---

## 附：R14 之后的鼠标协议穿透修复（不动 ABI）

`docs/MOUSE_INPUT.md` 为完整规范。起因是 Termux 截图中可见的 `^[[<65;47;39M...`：
用真实 pty 复现出「开启 ?1000h/?1002h/?1006h 追踪后 stdin 仍 ECHO，内核回显输入序列」
这一根因，与渲染层无关。

- **持久 non-ECHO**：`TTY::enable_raw/disable_raw` 保存 termios、只关 `ICANON|ECHO`，
  `read_key` 在持久 raw 下不再逐次切换；析构兜底恢复。
- **C ABI 纯追加**：`vapor_tty_raw(1/0/-1)`，不占 `vapor_abi_t` 字段；
  `vapor_io_install` 在 is_tty 时自动开启、`vapor_io_clear` 自动恢复。
- **派发接线**：`mouse_event_from_key()` + `App::dispatch_key` 识别 `MOUSE_` 前缀，
  把归一后的键名送到 `dispatch_mouse` / `mouse_handlers` / `HitRegion`
  ——补上「归一后无消费者」的缺口。
- **回归**：`tests/test_mouse_echo.py`（forkpty + ctypes，基线必须复现穿透、
  两条修复路径必须零穿透）与 `test_core` 12 项断言；`make test` **892 项全过**。

冻结面未动：`struct_size=2152`、`abi_version=1`、revision=14、`caps=0xffffffff`，
仅导出符号 268 → 269。这是系列里第一次由**真实终端行为截图**驱动的修复，
结论仍然符合主线：能力靠纯追加，模型根与七调用点红线不动。
