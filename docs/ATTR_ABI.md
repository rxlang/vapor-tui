# R5 ABI 规范：命名属性 / 属性选择器 / 列级与混合 diff

`include/vapor/expr_abi.h` 的 **R5 修订**把「样式属性」从行字符串里嵌的字节，提升为可命名、可选择、可按列定位的一等公民；同时把行级 diff 升级为「行级 / 列级 / AUTO / **逐行混合** 并存可切换」。
R1 见 `docs/EXPR_ABI.md`，R2 `docs/HOST_ABI.md`，R3 `docs/APP_ABI.md`，R4 `docs/GRAPHIC_ABI.md`，整体拓扑 `docs/ARCHITECTURE.md`。

## 0. 需求与结论

| 需求 | 结论 |
|---|---|
| 属性（变暗 / 粗体 / 高亮…） | 12 个内建位掩码属性 + 自定义属性注册表，编译成 SGR 开/关参数串 |
| 属性选择器 | CSS 风格 `[bold][!dim] #tag @2:5 @1-3:10-20`，编译成描述符后匹配 span 表 |
| 属性 ABI | 只在 `vapor_abi_t` 末尾追加 + 3 个能力位 + `VAPOR_ABI_SIZE_R5` / `_R5_HYBRID` |
| 列 diff | 无状态列切分 + 水平 run 合并 + **跨行同列归并成列簇**；与行级并存可切换 |
| **行+列混合** | `VAPOR_DIFF_HYBRID`：**逐行**比较行级/列级代价，各取所长后**合并成一份产物** |

**用户点出的问题正是列 diff 的动机**：「有些改三个字符要三行，列只要一列」——三行各改一个字符（同一列）时，行级 `merge_window` 要发 3 个 `CSI i;1H` + 整行 + `CSI K` 重画；列级只发 1 个**列簇**里的 3 个 `CSI r;2H + 字符`，不重发未变行、不擦整行。

**用户进一步指出「行+列 diff 可以混合一起用」，这是比 AUTO 更细的粒度**：`AUTO` 是**整帧二选一**（比较两份完整产物取更省者）；`HYBRID` 是**逐行各取所长**（变化密集的行整行重画、只改一两个字符的行走列定位），最后合成一份字节串交给 commit 第 3 步。存在 AUTO 两种纯策略都不如混合的场景（见 §4 实证）。

## 1. R5 追加段的确切形状

| 项 | 值 |
|---|---|
| `VAPOR_ABI_VERSION` | **仍为 1** |
| `VAPOR_ABI_REVISION` | **5**（仅信息位） |
| `vapor_abi_t.struct_size` | `VAPOR_ABI_SIZE_R5_HYBRID` = **1000**（`_R5` = 992，混合扩展 +8） |
| 新增能力位 | `ATTRS (1<<15)` / `SELECTOR (1<<16)` / `COL_DIFF (1<<17)` |
| `vapor_abi_capabilities()` | **262143**（0x3FFFF，18 位全 1；混合是 `COL_DIFF` 的增强，不另开位） |
| `vapor_io_t` | **仍 72B，未改** |
| `tty_out` 既有调用点 | **7 个一个都不动**（commit 仍是第 8 个出口） |

> 命名冲突说明：R1 已有 `VAPOR_ABI_CAP_ATTR`（自定义属性/方法钩子，1<<2）与 `vapor_attr_desc_t`（钩子描述符）。
> R5 因此用 **`VAPOR_ABI_CAP_ATTRS`** 与 **`vapor_attr_def_t`**（属性定义），旧 R1 名字原样保留。

**混合扩展的兼容性**：`hybrid_diff` 追加在 R5 段末尾（`attr_apply` 之后），因此 `VAPOR_ABI_SIZE_R5` 宏仍为 992 不变；
新插件用 `abi->struct_size >= VAPOR_ABI_SIZE_R5_HYBRID` 判断混合能力。老 R5 插件按 992 判断，照跑。

**四张新描述符**（都以 `struct_size + abi_version` 打头）：

| 类型 | 大小 | 内容 |
|---|---|---|
| `vapor_attr_def_t` | 48B | `name` / `on_params` / `off_params` / `alias_of` / `doc` |
| `vapor_attr_span_t` | 80B | `row, col, w`（cell 单位）/ `bits` / `tag[32]` / `owner_begin,end` / `epoch` |
| `vapor_attr_selector_t` | 68B | `require` / `forbid` / `row_min,max` / `col_min,max` / `tag` / `match_mode` |
| `vapor_col_stats_t` | **72B**（R5 基础 48B） | 基础 7 项 + 混合扩展 `hybrid_bytes` / `line_rows` / `column_rows` / `hybrid_saved` |

`col_diff_stats` 按调用方传入的 `struct_size` 决定写多少：`>= VAPOR_COL_STATS_SIZE_HYBRID`(72) 才填扩展字段，传 48 的旧插件只拿基础 7 项。

### 内建属性位（与 `sgr.cpp::flag_codes` 一一对应）

| 位 | 名字 | 开 / 关 | 说明 |
|---|---|---|---|
| `1<<0` | `bold` | `1` / `22` | 粗体 |
| `1<<1` | `dim`（别名 `faint`） | `2` / `22` | **变暗** |
| `1<<2` | `italic` | `3` / `23` | |
| `1<<3` | `underline` | `4` / `24` | |
| `1<<4` | `blink` | `5` / `25` | |
| `1<<5` | `reverse` | `7` / `27` | |
| `1<<6` | `hidden` | `8` / `28` | |
| `1<<7` | `strike` | `9` / `29` | |
| `1<<8` | `highlight` | `1;7` / `22;27` | **高亮**（粗体 + 反显） |
| `1<<9` | `double_underline` | `21` / `24` | |
| `1<<10` | `overline` | `53` / `55` | |
| `1<<11` | `fraktur` | `20` / `23` | |
| `1<<12` | `blink_fast` | `6` / `25` | 自定义区首个占用位 |

`VAPOR_ATTR_CUSTOM_FIRST = 1<<12`；`attr_register` 从该位起**找第一个空位**分配，因此 `blink_fast` 不阻塞后续自定义位。`alias_of` 可复用已有位；`faint` 是 `dim` 的别名，`sgr_params` 按位去重，绝不输出 `2;2m`。

`attr_apply(bits)` 把位掩码编译成 SGR 开序列（如 `BOLD|DIM` → `CSI 1;2m`，`HIGHLIGHT` → `CSI 1;7m`，`DIM` → `CSI 2m`）；`off_bits` 给出关序列。

### R5 函数组（17 个）

| 组 | 函数 |
|---|---|
| 属性注册表 | `attr_register` / `attr_unregister` / `attr_count` / `attr_name_at` / `attr_info` |
| span 表 | `attr_place` / `attr_clear` / `attr_spans_json` |
| 选择器 | `attr_selector_compile` / `attr_select` |
| diff | `diff_mode` / `diff_mode_set` / `col_diff` / `col_diff_stats` / **`hybrid_diff`** |
| 组件 ctx | `ctx_attr_place` / `ctx_attr_bits` |
| 便捷 | `attr_apply` |

沿用 R1 以来全部规则：返回句柄归调用者、参数一律借用、字符串类返回 needed（含 NUL）、状态码 + 线程局部 `last_error`、C++ 异常不跨边界。

## 2. 属性选择器语法

```
[bold]            require |= BOLD
[!dim]            forbid |= DIM
#hl               tag = "hl"
@2                row = 2（row_min=row_max=2）
@2:5              row = 2, col = 5
@1-3:10-20        row ∈ [1,3], col ∈ [10,20]
@:5               col = 5（row 不限）
*                 全不限
```
合取项用空白/逗号分隔，**CSS 连写 `[bold][!dim]` 也支持**（在 `]` 处切块）。未知属性名写 `last_error` 并忽略该项（不使编译失败）。

`attr_select` 对 `g_spans` 逐条判定 5 个条件：`require` 全有、`forbid` 全无、row 范围、col 范围、tag 相等；`match_mode=0` 合取全部，`=1` 任一。返回 JSON span 列表（needed 语义）。

**组件只读、不自己发查询**：`ctx` 只给 `ctx_attr_place`（声明 span）与 `ctx_attr_bits`（读本 tag 已声明 bits），选择器编译/匹配留在宿主与出口层，与 R4 决策 5 同构。

## 3. span 表：宿主持久 vs 组件每帧声明

| 来源 | 入口 | 生命周期 |
|---|---|---|
| 宿主 | `attr_place` | `g_live_spans`，跨帧持久；`attr_clear` / `io_clear` 清 |
| 组件 | `ctx_attr_place`（`render`/`graphic_render` 回调期） | `g_frame_declared`，随该次回调收走；`frame_diff` 结算进合并视图 |

`g_spans` = `g_live_spans` + 本帧 `g_frame_declared` 的**合并视图**。`frame_diff_begin(render_seq)` 在 `App::do_render` 起点清上一帧声明；`frame_diff` 在渲染后重建合并视图。
清理挂钩与 R4 同构：`app_free` → `component_unregister`（`rollback_tag`）→ `plugin_unload`（`rollback_owner`）→ `host_clear` → `io_clear`（`dispose_all`）；`attr_clear` 只清 span，保留自定义属性定义，`io_clear` 才清插件自定义属性（内建保留）。

## 4. diff 层：行级 / 列级 / AUTO / 混合

```
split_lines → cells_of（无状态列切分）→ 逐行按 col 比较 → 水平 run 合并
           → 【LINE】整行重画  【COLUMN】跨行同列列簇
           → 【AUTO】整帧二选一   【HYBRID】逐行二选一后合并
```

**`cells_of`**：按 UTF-8 码点切 cell，`cp_width` 决定列推进（CJK=2，组合=0），跳过 CSI/OSC 但把控制字节附着到下一个 glyph；不建完整 Cell 网格对象。

**run 合并**：同一行变化列连续 → 一个水平 run；`payload` 只拼接变化的 cell 字节。
**列簇归并**（对应"列只要一列"）：按 `run.col0` 分组，同列不同行的 run 归为一簇，簇内按 row 排序输出。三行各改一个字符（同列）时 `columns=1`、`runs=3`、`changed_lines=3`。

**属性注入**：`bits_at(row, col0)` 查合并视图，命中 span 则在 payload 前后加 `apply_bits` / `off_bits`，不污染后续 cell。
**行变短**：新行末列小于旧行末列时补 `CSI K` 擦尾；正常变更**不擦整行**（对比行级每行都带 `CSI K`）。

### 四种 diff 模式

| `diff_mode` | 粒度 | 行为 |
|---|---|---|
| `VAPOR_DIFF_LINE`（**默认**） | 整帧 | `merge_window(prev,next)` 行级产物，R4 及以前路径**零变化** |
| `VAPOR_DIFF_COLUMN` | 整帧 | `column_result` 列簇产物 |
| `VAPOR_DIFF_AUTO` | **整帧二选一** | 估算两份完整产物字节数，列级更省则选列级，否则行级 |
| `VAPOR_DIFF_HYBRID` | **逐行二选一** | 每行比较 `line_redraw(row,y)` 与该行 `RowRuns.bytes`，选更省者；按 row 升序把所有行的产物**合并成一份字节串** |

`HYBRID` 的混合产物里：密集变化行是 `CSI r;1H + 整行 + CSI K`，稀疏变化行是 `CSI r;cH + glyph (+ 属性开关)`，
**两种序列在同一份 diff 中并存**；光标定位按 row 单调递增，不来回跳。
`col_diff` 是纯列级数据面入口，`hybrid_diff` 是纯混合数据面入口，都不落盘、不发送（needed 语义）。

### 实证数字（`examples/attr_host.c` / `tests/test_attr_abi.c`）

**场景 A：三行各改一个字符（同列）**
```
prev = "abc\ndef\nghi"  next = "aXc\ndXf\ngXi"
changed_lines=3  changed_cells=3  runs=3  columns=1
line_cost ≈ 36B（3 个整行重画）   column_cost ≈ 27B（1 列簇 3 个 CSI 定位）
```

**场景 B：混合才能真正最优（关键实证）**
```
prev = "abcdefghij\nabc\ndef"
next = "aXcXeXgXiX\naXc\ndXf"
第 1 行隔列改 5 字符（5 个定位 > 整行重画）→ 选 LINE
第 2/3 行各改 1 字符（列定位更省）        → 选 COLUMN

line_rows=1  column_rows=2
line=43B   column=50B   hybrid=33B   saved=10B
```
**混合 33B 比全行级 43B 和纯列级 50B 都省**——AUTO 只能在 43/50 里挑，无法得到 33。
这就是「行+列 diff 混和一起用」相对「整帧二选一」的净收益。

CJK 宽字符：`"甲A"→"甲B"` 只发 `CSI 1;3H + B`（甲占两列）。

### 接入点

只有 `App::do_render` 一处：把 `merge_window(prev,text)` 换成 `attr::frame_diff(prev,text)`（按 mode 选产物），
`graphic::commit_frame` 第 3 步**一行未改**，仍把该字符串原样塞进 `sync h → delete → diff → place → sync l`。
因此 R4 的 commit 顺序、DEDUP 条件、图形旁路、`<GraphicError>` 回落全部不受影响。
未装图形 caps 而 mode≠LINE 时，走新增的**独立 diff 出口**（`tty_out`，既有 7 个调用点仍不动）。

`frame_diff` 用 `DiffResult` 结构化返回值，底层只算不写全局 stats，由 `record_stats` 统一填一次，避免列级/混合多次估算互相覆盖诊断。

## 5. 排查视图

`app_json` 的 `termux_info` / `mouse_caps` / `debug_trace` 在 R4 已有 `caps` 列的基础上，**R5 再扩** `attrs`（属性注册表）、`diff_mode`、`attr_spans`、`col_diff_stats`（changed_lines/cells/runs/columns/line_bytes/column_bytes/mode）。全部只进 JSON 排查视图，**不进帧文本**。混合扩展字段由 `col_diff_stats` 按 `struct_size` 提供。

## 6. 落地与验证

| 步 | 内容 | 状态 |
|---|---|---|
| 1 | `vapor_attr_def_t` / 12 内建位 / 别名去重 / `attr_apply` | ✅ |
| 2 | `vapor_attr_selector_t` + 连写 `[bold][!dim]` 编译 + 5 条件匹配 | ✅ |
| 3 | `vapor_attr_span_t` 宿主持久 / 组件每帧声明 + owner 区间回滚 | ✅ |
| 4 | 列切分 / 水平 run / 列簇归并 / CJK 宽度 / 行变短擦尾 | ✅ |
| 5 | `diff_mode` 三态 + `AUTO` 成本估算 + `col_diff_stats` | ✅ |
| 6 | **`VAPOR_DIFF_HYBRID` 逐行混合 + `hybrid_diff` + stats 扩展字段** | ✅ |
| 7 | 排查视图扩列、清理挂钩、纯 C 演示、跨语言实证 | ✅ |

```bash
make test            # 382 项旧断言 + 混合 diff 断言（tests/test_attr_abi.c）
make test_ctypes     # 82 项旧 + 混合 diff 跨语言实证
build/attr_host          # 纯 C 宿主：选择器 + 列簇 + 混合逐行决策 + App 渲染
```

**R5 仍未做**：完整 Cell 网格对象、Unicode 占位符、z-index 合成器、真实图像解码。
列 diff 是**无状态列切分**，不存 glyph 状态表；需要图片随文本滚动或第二个非 ANSI backend 时再启动 R6。

## 7. 已知边界

1. `attr_place` 声明的宿主持久 span 在 `attr_clear` / `io_clear` 之前一直生效；组件 `ctx_attr_place` 每帧需重声明（与 R4 `graphic_render` 同构）。
2. `col_diff` / `hybrid_diff` 是纯数据工具，不触发 `frame_diff` 的 span 结算；宿主若要属性参与 diff，先 `attr_place`（已写合并视图）即可，组件来源的 span 需先渲染一帧。
3. `HYBRID` 比较的是**字节数**，不解终端状态；属性 span 命中时把 `apply_bits`/`off_bits` 计入该行列级成本，因此带大量属性的稀疏行可能反而选整行重画（这是正确决策，不是退化）。
4. `diff_mode` 是全局单例，非 per-App；多 App 共存时最后设置者生效。
5. `HYBRID` 输出按 row 升序（光标单调前进），不保留 `COLUMN` 模式的跨行同列物理分组；`columns` 仍按列簇口径统计，仅供诊断。
6. `selector` 的 `match_mode=1`（任一）用于宽松筛选，常规用法保持默认合取。
7. 自定义属性位最多到 `1<<30`，耗尽返回 `VAPOR_ERR_INTERNAL`；内建属性不可 `attr_unregister`（返回 `UNSUPPORTED`）。
8. 与 R4 一样，图形能力装了之后 commit 接管本帧行/列/混合 diff，宿主应走 `app_render`/`frame_commit` 循环，不再叠加 `app_mount` 整帧文本输出。
9. `vapor_col_stats_t` 的混合字段只在 `struct_size >= 72` 时填写；传 48B 旧描述符的插件看到的基础 7 项与原 R5 完全一致。
