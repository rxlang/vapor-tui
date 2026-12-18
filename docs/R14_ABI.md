# R14 ABI 规范：动画时间轴 / 页面栈 / CSS 语义 / 跨文件模块

## 0. 本轮决策

承接 R13「清单收口」，本轮按用户给的四组需求做**统一收编**，不是另立渲染模型：

| 需求 | 落地 | 复用的现成件 |
|---|---|---|
| 动画时间轴（duration/easing/spring/delay/repeat） | `vapor_anim_t` + 帧 tick | `attention` 脏集合 / `defer_carry` / 预算裁决、`attr::place_live`、`vapor_draw_cell` |
| 每帧只把动画中的组件塞进脏集合 | `anim_tick` → `note_anim_tags` → `settle` 前重注入 | R6 `settle` 的 `it.dirty` 与 weight 公式 |
| 图形降级与属性 span 跟着动 | 同一次 tick 落地 span + 结构化 cell | R5 属性 span、R11 Cell 网格 `▀`+24 位色、CSS `fallback` |
| 页面栈 / keep-alive / 返回恢复焦点 | `vapor_page_t` + 页级 store + focus 保存 | `attention::set_focus` / `set_page_scope` |
| 非当前页降权甚至 SKIP | 作用域白名单改写 weight | R6 权重/预算裁决 |
| CSS 类文件（类/属性/状态/主题/降级） | `vapor_css_rule_t` + `.vcss` 解析 | 属性位掩码、图形 halfblock/sixel 降级 |
| 工程化 / 跨文件支持 | `vapor_module_t` + 6 种扩展名 | `module::symbol` 隔离 + import/export 授权 |

**红线状态**：`VAPOR_ABI_REVISION=14`，函数表仍在末尾追加；`vapor_io_t` 72B 与
`tty_out` 七调用点未删改，commit 五步未动。`caps` 保持 `0xFFFFFFFF` 饱和，新能力
全部走 R13 的 `vapor_capability_query(name)` 命名机制。

## 1. 形状

| 项 | 值 |
|---|---|
| `VAPOR_ABI_VERSION` | 1（不变） |
| `VAPOR_ABI_REVISION` | **14** |
| `VAPOR_ABI_SIZE_R14` | **2152**（R13 1880 → +272，34 个函数指针） |
| 新描述符 | `vapor_anim_t` 296B、`vapor_anim_stats_t` 48B、`vapor_page_t` 332B、`vapor_css_rule_t` 456B、`vapor_module_t` 840B |
| 新命名能力 | 17 个（见 §7） |
| 导出符号 | 268（R13 234 → +34） |
| 新源码 | `src/r14_abi.cpp`、`include/vapor/r14_ext.hpp`、`tests/test_r14_abi.c`、`examples/modules/*` |

`fill_r14()` 只在函数表末尾追加；R1~R13 插件视角全部有效（已加断言实证）。

## 2. 动画时间轴

```c
typedef struct vapor_anim {
    char name[64], target[64], prop[32];
    double from, to, duration_ms, delay_ms;
    int32_t easing;            /* LINEAR/IN/OUT/IN_OUT/SPRING/BOUNCE */
    double spring_stiffness, spring_damping;
    int32_t repeat;            /* -1 = 无限 */
    char module[64];
} vapor_anim_t;
```

`easing_at(e,p,k,c)` 是真实曲线：quadratic in/out、bounce、`SPRING` 用
`w=sqrt(k/50)`、`z=c/(2·sqrt(k·50))` 的阻尼弹簧解（欠阻尼用 `exp(-z·w·6p)·cos(wd·6p)`，
过阻尼用临界解），不是线性占位。

`vapor_anim_tick(now, render_seq)`：

1. 同 `render_seq` 幂等；`delay_ms` 内保持 `from`；`p>=1` 时按 `repeat` 重启（记 `cycles`/`repeats`）或结束。
2. **只收集活动轨道的 `target`** 成 `g_anim_tags`，调用 `attention::note_anim_tags()` 塞进脏集合。
3. 同一次 tick 把插值落地到两处（§3）。
4. `App::do_render` 在 `attention::settle` 前调用 `r14::note_anim_dirty()` **重注入**，
   避免脏集合被无关的 `app_create` 渲染消费掉；`vapor_attention_frame` 同样注入。

**合成时钟**：宿主用 `anim_start`/`anim_tick` 传合成时间（< 1e9）时，
`frame_begin` 不用墙钟自动 tick，保住测试/回放的确定性时间轴；真实宿主则每帧自动推进。

## 3. 脏集合、预算与"不拖死整屏"

`attention::settle` 新增一行 `if (g_anim_tags.count(c.key)) it.dirty = 1;`，
其余完全沿用 R6 公式：

```
weight = focus·focus_boost + in_viewport·visible_boost + dirty·dirty_boost
       + deps_hit·dep_boost + carried
```

裁决仍是 `budget_ops / budget_bytes / budget_us` + `defer_carry` 防饿死。
**实证**（R14 测试）：27 个候选中只有 `panel`（动画 target）拿到
`RECOMPUTE`（`recompute=1`、`ops_used=1`），`idle` 是 `REDRAW`（不消耗重算预算）。
整屏不会被动画拖进重算队列。

`vapor_anim_stats_t` 回显 `tracks / active / dirty_tags / repeats / frames / now /
spans_written / cells_written`，固定写完整描述符并自填 `struct_size`/`abi_version`
（延续 R7 教训，不依赖调用方初始化）。

## 4. 属性 span / 图形降级跟随动画

`apply_frame()` 对每个活动 target 做两件事：

- **R5 属性 span**：`attr::place_live()` 写带 `tag` 的 span；`progress`/`width` 改 `w`、
  `x`/`col` 改 `col`、`y`/`row` 改 `row`、`blink`/`bold`/`dim` 按插值奇偶置位。
  CSS 规则的属性位（bold/dim/underline/...）也在这里合并，所以颜色渐变、进度条、
  光标闪、面板滑入共用一次 tick。
- **R11 结构化面**：`vapor_draw_cell(layer, row, col, '▀', 1, fg, bg, bits)` +
  `vapor_draw_dirty_rect`，`color`/`opacity` 插值成 24 位色，`bg` 取 CSS 变量。
  装了 `vapor_draw_t` 时这是 halfblock 统一降级路径，**不发编码器字节**。

## 5. 页面栈与注意力联动

`vapor_page_t { name, module, component, store, focus, keep_alive }`，API：
`page_push / pop / back / replace / current / list / depth`、
`page_store_set / get / view`。

- `push` 时把**当前页的 `attention::focus_owner()` 存进栈帧**，`keep_alive=1` 的页连 store、
  帧快照、焦点一起进 `g_keep` 缓存；`back` 恢复保存的焦点（实证 `py_input`）。
- 非 keep-alive 页 `pop` 时丢弃 store（R14 测试明确断言 `null`），保证页作用域不互相污染。
- **注意力联动**：`attention::set_page_scope(page, tags, mode)` 加白名单。
  `settle` 里不在白名单的候选先 `weight /= 2`（自然降权），`mode=1` 或降权后 `<=0`
  直接 `weight=0` → `SKIP`。`decisions_json` 与 `stats_json` 增加 `page_scope` / `scope_skips` 列。
- 动画 tick 时若页面栈非空，用 `mode=1` 再收紧一次白名单到当前页 + 活动动画 tag。

## 6. CSS 语义（api 可不同，语义对齐）

`vapor_css_load(module, text)` 解析 `.vcss`：

```
@use base                       /* 跨文件依赖声明 */
$primary: #ff5555;              /* 变量 */
@theme dark { $bg: #0a0a0a; }   /* 主题 */
.btn { color=$primary; bold=1; fallback=halfblock; }
.btn:focus { dim=1; }           /* 状态 */
[disabled] { dim=1; }           /* 属性规则 */
@extend .btn                    /* 复用样式 */
```

- 选择器拆 `.class` / `#id` / `[attr]` / `:state`；`vapor_css_query(selector, state, ...)`
  返回合并后的 `props / bits / fg / bg / fallback / theme / rules`。
- **级联语义**：查 `.btn:focus` 会同时命中 `.btn`（无状态约束的基类）与 `.btn:focus`，
  属性位合并成 `bold|dim=3`；查 `.btn` 不会命中 `:focus` 规则。
- `$var` 解析顺序：当前主题变量 → 全局变量 → 原样；`#rrggbb` 转 24 位整数。
- `fallback=halfblock|sixel` 由类决定**统一图形降级**，动画落地结构化面时读取。
- `css_rule_add(vapor_css_rule_t*)` 是等价的描述符 API（不只文本）。
- `vapor_css_theme(name)` 切换主题；`css_classes / css_view / css_clear` 回显与清理。

## 7. 工程化与跨文件模块

**扩展名 → 内容**：

| 扩展 | 内容 | 落地 |
|---|---|---|
| `.vcss` | 样式/主题/类/属性规则 | `g_rules` + `css:*` 符号 |
| `.vanim` | 动画配置数组 | 真实 `vapor_anim_create` 注册 |
| `.vpage` | 页面栈定义 | `page:*` 符号 |
| `.vstore` | 页级 store | `store:*` 符号 + `g_stores` |
| `.vtpl` | 模板/表达式配置 | `tpl:*` 符号 |
| `.vmod` / `.json` | 组件/页面/store/模板/表达式/imports/exports 聚合 | 分类注入符号表 |

`vapor_module_load(name, json)` 与 `vapor_module_load_file(path, ...)` 都按
`module::symbol` 隔离。可见性判定：

```
visible(mod, from, sym) =
     mod == from
  or (mod.imports 含 from
      and mod.grants[from] 含 "*" 或 sym
      and (from.export_all or from.exports 含 sym))
```

`module_import(mod, from, symbols)` 授权、`module_export(mod, symbols)` 声明导出、
`module_resolve / module_symbols / module_view / module_clear` 只读回显。
**实证**：`isolated` 只授权 `css:.btn` 能解析，`css:.panel` 返回
`"not found or not imported"`；`module_view` 记 `resolves / denied`。

17 个新命名能力：`animation_timeline, spring_easing, anim_dirty_set, page_stack,
page_keep_alive, page_store, page_attention_scope, css_classes, css_theme, css_state,
css_graphic_fallback, modules, module_import_export, cross_file_css, cross_file_anim,
cross_file_pages, cross_file_templates`。由 `r13::declare_capabilities()` 注入能力名表，
`capability_query` / `capability_names` / `capability_negotiate` 自动生效。

## 8. 验证

```bash
make test            # 767 项旧断言 + 105 项 R14 = 872
make test_ctypes     # 275 项旧 + 28 项 R14 = 303
```

`tests/test_r14_abi.c`（105 项）覆盖：函数表只追加/旧视角、命名能力协商、
delay/easing 中点/spring/repeat 周期、脏集合重注入、预算裁决不拖整屏、
属性 span 与结构化 cell 跟随、页面栈/keep-alive/焦点恢复/作用域 SKIP、
CSS 级联/变量/主题/属性规则/统一降级、6 种跨文件资源与 import/export 隔离、清理顺序。

`tests/test_expr_abi_ctypes.py` 的 R14 段从 Python 定义 `AnimDesc` / `AnimStats` /
`PageDesc`，实证动画曲线、页级 store、CSS 规则、模块作用域与 `.vanim` 跨文件注册。

**踩到并修掉的真问题**：CSS 解析器不支持单行 `{ ... }` 规则导致 props 全空；
`[attr]` 拆解带上 `]`；`anim_value` 缺 module-qualified 名字回退；
`frame_begin` 用墙钟自动 tick 冲掉合成时间轴；动画脏集合被 `app_create` 的
隐式 `settle` 消费掉（改为每次结算前重注入）；R13/ctypes 里硬编码的
`revision==13` / `struct_size==1880` 改为 `>=` 下限断言，避免修订递增误报。

## 9. 后续（R15+）

- 多套结构化 backend 编码器各自实现 `vapor_draw_t`（ANSI/Sixel/Kitty/GUI）；
- `vapor_key` 接编译产物缓存、段划分对齐下沉到二进制布局；
- 语法扩展补齐格式规格、步长切片、嵌套推导式；
- CSS 增加 specificity / 媒体查询 / 动画关键帧（`@keyframes`）与 `transition` 联动；
- 页面栈接真实 App 生命周期（`mount/unmount` hooks）与帧快照回放；
- 模块系统支持真正的按需懒加载与循环依赖检测。
