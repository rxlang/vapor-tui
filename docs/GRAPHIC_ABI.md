# R4 ABI 规范：图形意图旁路 + 帧边界 + 能力探测

`include/vapor/expr_abi.h` 的 **R4 修订**把图形做成「与行 diff 并列的旁路意图」，而不是另一种字符串协议。
R1 见 `docs/EXPR_ABI.md`，R2 见 `docs/HOST_ABI.md`，R3 见 `docs/APP_ABI.md`，整体拓扑见 `docs/ARCHITECTURE.md`。

## 0. 八条硬决策（本实现逐条落地）

| # | 决断 | 落地位置 |
|---|---|---|
| 1 | 图形绝不进行字符串 | `graphic::Intent` 只存在 epoch 注册表；`frames` 快照、`join_lines`、`rc.lines()` 一律不接触 |
| 2 | 不改 `vapor_io_t`（72B 固定） | R4 只在 `vapor_abi_t` 末尾追加第四段 + 3 个能力位 + `VAPOR_ABI_SIZE_R4`；`abi_version` 仍为 1 |
| 3 | 独立描述符以 `struct_size + abi_version` 打头 | `vapor_caps_t`(72B)、`vapor_frame_t`(32B)、`vapor_graphic_intent_t`(104B)；老插件不装即无图形能力 |
| 4 | `tty_out` 7 个调用点一个都不动 | 帧边界挂 `App::do_render` 的 `render_seq`，三条渲染路径一起生效；commit 新增第 8 个出口 |
| 5 | 能力探测属宿主/出口层 | 全局只读单例 + R3 `provide("caps", ...)` inject；组件只读（`ctx_caps`），不自己发查询 |
| 6 | 图形身份 = intent + epoch 注册表 | 组件 ABI 的「返回字符串/字符串列表」保持不变，`graphic_render` 纯追加 |
| 7 | 默认后端 halfblock | `▀` + 24 位 fg/bg + `disp_width/clip/pad`，`<Image>` 零重构退化；Sixel/Kitty/iTerm2 是出口层编码器 |
| 8 | R4 不做 cell 网格 / Unicode 占位符 / z-index 合成器 | `z` 只用于同 row 排序；`kitty_placeholders` 恒 0 |

**收口**：`vector<string>`、`tty_out` 七个调用点、`merge_window`、R3 组件 ABI 全部原样保留。

## 1. R4 追加段的确切形状

| 项 | 值 |
|---|---|
| `VAPOR_ABI_VERSION` | **仍为 1** |
| `VAPOR_ABI_REVISION` | **4**（仅信息位） |
| `vapor_abi_t.struct_size` | `VAPOR_ABI_SIZE_R4` = **856**（R3 为 776） |
| 新增能力位 | `GRAPHIC (1<<12)` / `FRAME (1<<13)` / `CAPS (1<<14)` |
| `vapor_abi_capabilities()` | **32767**（R3 的 4095 + 28672） |
| `VAPOR_ABI_SIZE_R3` / `_R4` | 776 / 856（末尾追加，前部字段一字未动） |

**三段新函数**（沿用「返回句柄归调用者、参数一律借用、状态码 + 线程局部 `last_error`、异常不跨边界」）：

| 组 | 函数 | 语义 |
|---|---|---|
| 能力 | `caps_install` / `caps_clear` / `caps_installed` | 装 `vapor_caps_t`，或宿主直接填一份探测结果；`probe_epoch==0` 时 `caps_install` 隐式跑一次探测 |
| 帧 | `frame_begin` / `frame_commit` | 帧边界与 flush，内部驱动 commit 顺序；两段式 `buf=NULL` 只查 needed，真正提交时释放帧句柄 |
| 探测 | `caps_detect` | 显式触发一次探测（`out` 可为 NULL，结果写全局单例并更新 inject） |

**`vapor_component_desc_t` 追加一个字段**：`graphic_render`（`VAPOR_COMPONENT_DESC_SIZE_R3=48` → `_R4=56`）。
引擎按 `struct_size >= VAPOR_COMPONENT_DESC_SIZE_R4` 判断可见性，按**偏移**读取追加字段，绝不对 R3 尺寸描述符越界访问；
`render` 回调签名不变，R3 组件原样能跑。

**`vapor_component_ctx_t` 追加访问器**：`ctx_caps`、`ctx_graphic_place`、`ctx_graphic_delete`、`ctx_graphic_key`。
`ctx` 仍只在 render 回调期有效，图形意图随该次回调一起被收走。
`ctx_graphic_key` 用 FNV-1a 把 For 项 key 映射成稳定 `id`（不按索引）。

**新增 C++ 内部桥接**（非公共面）：`include/vapor/graphic_ext.hpp`、`src/graphic.cpp`、`src/graphic_abi.cpp`。

## 2. `vapor_caps_t` 字段（谁填、何时失效）

| 字段 | 含义 | 填的人 / 失效时机 |
|---|---|---|
| `backend` | 枚举 none/halfblock/sixel/kitty_graphics/iterm2 | 探测后定；`caps_clear` 清 |
| `cell_px_w` / `cell_px_h` | 单元格像素尺寸（`CSI 16 t` 结果） | `check_resize` / `watch_resize` / `auto_resize` 触发重取 |
| `sixel_regs` / `sixel_geom` | 色寄存器数、几何（`XTSMGRAPHICS` 结果） | 同上 |
| `kitty_placeholders` | 是否支持 Unicode 占位符 | **R4 恒 0**（引擎强制） |
| `kitty_inband_only` | 必须 `t=d`，禁 `t=s/t=f/t=t` | **R4 恒 1**（Android 无共享内存/文件命名空间） |
| `sync_output` | 能否用 `CSI ?2026 h/l` | 探测或保守 0 |
| `tmux_passthrough` | 是否需要 `ESC P tmux;` 信封 | 由 multiplexer 判定 |
| `max_bitmap_bytes` | 解码像素上限 | 宿主给，编码器硬裁剪 |
| `clipboard_osc52` / `kbd_csi_u` | 顺手记录，供后续手感层用 | 探测 |
| `probe_epoch` | 缓存版本，resize/重装载时递增 | 出口层 |

### 探测状态机

跑在 `io_install` 之后、`app_mount` 之前（`caps_detect` 或 `caps_install(probe_epoch=0)` 触发）：

```
ESC_G a=q,t=d,f=24 ESC\    (kitty)
ESC[>0q                   (XTVERSION)
ESC_G ? ESC\               (XTSMGRAPHICS)
ESC[16t                   (CSI 16 t)
ESC[c                     (DA1 终止屏障)
```

- 短超时 100–200ms，**DA1 到达即收工，接受部分应答**。
- raw mode 沿用 `io.read_key` 的持有者（已装宿主键盘则由宿主，未装则 `termios + select` 回落）。
- 超时后的残留字节按序归还输入队列（`graphic::take_pending_input` 挂在 `TTY::read_key` 最前）；**晚到的应答字节绝不当用户输入**（`barrier` 未到达时不归还）。

三条硬规则：

1. **tmux 下不发查询**（DA1 恒谎报属性 4），直接保守降级为 halfblock 并把 `tmux_passthrough` 置上。
2. **不按 `TERM_PROGRAM` 分支**（ssh 不转发环境变量，伪装成 kitty 会让对端以为支持 shm / OSC 5113）；backend 只从 XTVERSION / XTSMGRAPHICS / DA1 应答推断。
3. `app_json` 的 `termux_info` / `mouse_caps` / `debug_trace` 视图扩一列显示 `caps` 与 `probe_epoch`（含 `graphic_live`、`graphic_errors`），**便于排查而不进帧文本**。

## 3. 帧边界与 commit 顺序（最核心）

`App::do_render` 起一个 FrameScope：本次 `render_seq` 内，`exec_ops` / `OrRuntime::render` / `build_vdom` 照旧汇入 `join_lines`，
`merge_window` 照旧产行级字节串；**图形意图由组件 effect 旁路收集，不进 `join_lines`**。
`graphic::commit_frame` 一次性按此顺序发：

1. `CSI ?2026 h`（若 `sync_output`），开启同步输出
2. **待删除图形**的 delete 序列 —— 必须先于行 diff，否则 `CSI K` 擦行擦不掉独立位图层，留残影
3. `merge_window` 的行 diff 产物（`CSI i;1H` + 行 + `CSI K`），原样
4. **本帧存活/新增图形**的 place 序列：按 `placement.row` 排序，逐个用 `CSI {row};{col}H` 定位后发编码结果 —— 复用引擎已有的光标定位能力，**不需要 cell 网格**
5. `CSI ?2026 l`；任何异常/超时路径也必须发 `l` 释放冻结帧

commit 失败不中断整帧：照 `<ComponentError>` / `<HostError>` 范式给一个 `<GraphicError>`，只进 `debug_trace`，帧文本照发。
`fold_sgr` 仍在进 sink 前做，对旁路序列不生效，旁路序列由编码器自己负责紧凑。

**两处必须改的现有点（已改）**：

- `do_render` 的 DEDUP 分支（与 `frames.back()` 相同则不追加）加条件：本帧 intent 集合非空（新增/删除/重放）时不得跳过 commit，否则图片不刷新。
- `replay()` 重放帧文本 + **按该帧 epoch 从注册表取出的存活 intent 集合**，重放 place；**绝不从字节里反解 OSC8 或私有标记**。

未装 caps 时 `begin_frame` / `commit_frame` 完全不动作，默认渲染路径零变化（246 项旧断言与 44 项 ctypes 断言照跑）。

## 4. intent 字段与 epoch 注册表

`vapor_graphic_intent_t` 字段：`id`、`z`（R4 只用于同 row 排序）、`placement{row,col,w,h}`（单位 cell）、
`source`（路径/内存/宿主回调/url）、`source_kind`、`format`、`owner_begin/end`（插件 id 区间）、
`epoch`、`user` + `delete_cb`、`encode_hint`。

**id 稳定性规则**：

- `For` 用**项的 key** 生成 id（`ctx_graphic_key`），不用索引 —— 增删中间项不会让后面的图重传。
- `Cond` 切走时该分支 intent 进「需删除」但**保留 id**，切回来复用同一 key 生成的 id。
- `Reuse` 块复用时**重放 placement，不新建 id**（`graphic::replay_placement`）。
- 插件来源按 `[id_begin,id_end)` 登记，直接挂 `component_checkpoint()` / `component_rollback()` 的精确区间回滚。

**注册表结算**：每帧 epoch 维护三集合 `新增 / 需重放 / 需删除`；commit 一次结算，delete 先、place 后。
与 `App::frames`（≤200）对齐 epoch 上限（`g_frame_epochs` deque），快照淘汰时触发对应 delete。
`replay()` 走 `epoch_for_frame(index)` 找该帧 epoch 的存活集合重放 place。

**清理挂钩**：`app_free` → `component_unregister` → `plugin_unload`（`fini` 之前发 delete）→ `host_clear` → `io_clear`，
每一步按 owner 区间结算；`io_clear` 同步 `TTY` 的 `live`/`color` 与帧缓冲有效性，注册表一并 dispose。
`rollback_tag` 让组件注销按 tag 精确删图；`rollback_owner` 让插件卸载按 id 区间精确删图。

## 5. 组件侧怎么表达（Vapor 语义对齐）

**新增 `OpKind::Graphic`**：编译期产物（`compile_segment` 识别 `<Image ...>` 行）→ 运行期 `exec_ops` 不进
`vector<string>`，而是给对应 effect 增加一种副作用 —— 依赖变更 → 重跑 effect → 产出 intent → 由 commit flush 结算。
`.or` IR 用 opcode `6` 双向编解码（`ops_to_ir` / `ir_to_op`），因此 OR/Vapor 编译路径与 VDOM 路径共用同一套旁路。
**等价于 Vapor 的 scheduler flush，不是插一层 scene graph。**

**`<Image>` / `image` 组件**（读 inject 的 caps）：

- `backend == none/halfblock` 或 caps 未装 → 退化成**产 `▀` + 24 位 fg/bg 的行**，`disp_width/clip/pad` 全是现成的，走原 `rc.lines()` 路径。**这一步零重构**。
- 有能力 → 产 `graphic::Intent` 走旁路，返回空列表值（组件 ABI 的「返回字符串/字符串列表」保持不变）。

**`vapor_component_desc_t` 的 `graphic_render`** 只在 `struct_size >= VAPOR_ABI_SIZE_R4` 时可见：
引擎在 `render` 回调之后、同一个 `ctx` 上调用它，`ctx_graphic_place` 收集的 intent 随本次回调一起被收走。
R3 组件不装这个字段，行为完全不变。

**装配顺序**：`io_install` → `caps_install`（或 `caps_detect`）→ `host_install` → `component_register` →
`app_create*` → 渲染循环 → 清理。能力结果经 `vapor::provide("caps", ...)` 进全局 `g_provides`，
App 构造时 `provides = g_provides` 已带上，组件只读。

## 6. 四个 backend 的编码责任（出口层，引擎不知道协议存在）

| 后端 | 编码器做什么 | 硬约束 |
|---|---|---|
| halfblock | 引擎内产行，无编码器 | 默认；`max_bitmap_bytes` 不适用 |
| Sixel | `DCS q` + 调色板 + RGB 定义，按 `cell_px_w/h` 换算尺寸 | 载荷未压缩、无缩放、无 alpha；用 `sixel_regs`/`sixel_geom`；**ssh + tmux 默认选它**（DCS 内全是可打印 ASCII）；tmux 需 `ESC P tmux;` 信封、内部 ESC 双写 |
| Kitty | `a=T` 传数据 → `a=p` 按 id 放置 → `a=d` 删除 | **必须 `t=d` in-band**；禁 shm/临时文件路径；R4 不做 Unicode 占位符，只做 placement 覆盖式 |
| iTerm2 | `OSC 1337` + `File=` + 整段 base64，按 row 定位 | **无 id、无 placement**，注册表退化为「每帧全删全放」；tmux 下不可用 |

编码失败 / 载荷超 `max_bitmap_bytes` / 超时 → **回落 halfblock**，不中断整帧。
与 `host.call` 返回 `NOT_FOUND` 回落中性 VFS/pkg/mpx/debug 是同构机制，不需要新设计协商层。

## 7. 落地顺序与验证

| 步 | 内容 | 状态 |
|---|---|---|
| 1 | caps + halfblock：`vapor_caps_t`、探测状态机、`provide` inject、`<Image>` 无能力退化 | ✅ |
| 2 | R4 追加段：`frame_begin`/`frame_commit` + intent 旁路 + epoch 注册表 + DEDUP/replay 两处改动，只接 Sixel 一个编码器 | ✅ |
| 3 | 补编码器与清理：Kitty（强制 in-band）、iTerm2 全删全放、tmux passthrough 信封、`component_rollback` 挂 delete、`fini` 前结算 | ✅ |
| 4 | **R5 才做**：cell 网格 + 列级脏区 diff（与行级并存可切换）、Unicode 占位符、z-index 合成器 | ❌ 明确不做 |

验证入口：

```bash
make test            # 246 项旧断言 + 70 项 R4 断言（tests/test_graphic_abi.c）
make test_ctypes     # 44 项旧 + R4 跨语言实证（caps/frame/graphic_render/<Image>）
build/image_host         # 纯 C 宿主：kitty in-band / sync wrap / CSI 2;1H / 帧文本无图形字节
build/image_host halfblock
```

`examples/image_host.c` 输出示例：

```
frame text   : vapor image frame
graphics     : 3 intent(s) via graphic_render
commit bytes : 254
sync wrap    : yes
kitty inband : yes
place loc    : CSI 2;1H
frame has gfx bytes : no
```

## 8. 已知边界

1. `commit_frame` 在图形能力装了之后**接管本帧行 diff**（第 3 步由 commit 一次发出）；宿主应走 `app_render` /
   `frame_commit` 渲染循环，不再叠加 `app_mount` 的整帧文本输出。既有 7 个 `tty_out` 调用点未改。
2. 编码器以确定性载荷构造出口字节形状，**R4 不做真实图像解码**（`source` 只是描述串）；
   真实 PNG/JPEG 解码与像素重采样属于 R5 或宿主侧编码器扩展。
3. `frame_begin` / `frame_commit` 是给宿主显式提交用的 C 入口；`App::do_render` 内部走同一对
   `graphic::begin_frame` / `commit_frame` 静态函数，二者不应在同一帧内混用。
4. `vapor_frame_t` 是**值描述符**（32B），不是 opaque 句柄；`frame_commit` 两段式：首次 `buf=NULL` 查长度，
   第二次真正提交并释放句柄。
5. `graphic_render` 回调在 `render` 之后调用；R3 尺寸组件（48B）被 `component_register` 接受，
   但引擎不会读取其末尾追加字段。
6. `app_on_key` / 事件系统与图形旁路无关；R4 未给 `vapor_io_t` 增加任何字段或回调。
