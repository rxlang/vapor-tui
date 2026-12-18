# Vapor C++ 完整架构图

> 本文是 `vapor_c++/` 工程的多视图架构说明：分层、模块映射、渲染管线、响应式状态、ABI 演进、插件生命周期、构建与测试拓扑，以及当前渲染模型的准确定位与演进方向。
> 配套规范：`docs/EXPR_ABI.md`（R1）、`docs/HOST_ABI.md`（R2）、`docs/APP_ABI.md`（R3）；接口总入口 `README.md`。

**一句话定位**：Python 版 Vapor 5.2.0 的 C++17 等价实现，以「按行组织的字符串网格 + 行级 diff + 单一 ANSI 字节 sink」为渲染核心，外部通过一张**只在末尾追加**的纯 C 函数表 `vapor_abi_t` 分 R1/R2/R3 三次修订接入。

数字快照：`src/` 29 个 `.cpp`、`include/vapor/` 30 个 `.hpp`/`.h`、7 个测试、8 个示例（含 2 个纯 C 插件）、4 个随源码第三方库、199 个 `VAPOR_API` 导出符号、自研代码约 29000 行、`vapor_abi_t` 大小 1600 字节（R11）、能力位 32 个（`caps=0xFFFFFFFF`，用尽）。

---

## 1. 总体分层

```mermaid
flowchart TB
  subgraph HOST["宿主层（任意语言，可嵌入）"]
    CXX["C++ 宿主<br/>vapor.hpp 门面"]
    C["纯 C 宿主<br/>examples/app_host.c / host_backend.c"]
    PY["Python ctypes<br/>tests/test_expr_abi_ctypes.py"]
    PLUG["dlopen 插件<br/>vapor_demo_plugin / vapor_component_plugin"]
  end

  subgraph ABI["ABI 契约层（唯一公共稳定面）"]
    HDR["include/vapor/expr_abi.h<br/>纯 C99 · 只依赖 stddef/stdint"]
    TBL["vapor_abi_t 函数表<br/>magic VPAB · abi_version=1 · struct_size=776"]
    CAP["能力位 + 状态码 + last_error"]
    HDR --> TBL --> CAP
  end

  subgraph BRIDGE["C++ 内部桥接层（非公共）"]
    EH["abi_handles.hpp<br/>opaque 句柄实体"]
    HE["host_ext.hpp / hostabi"]
    AE["app_ext.hpp / appabi"]
    EE["expr_ext.hpp<br/>C++ RAII 薄封装"]
  end

  subgraph ENGINE["引擎层（C++17，namespace vapor）"]
    CORE["值 / 响应式 / 表达式"]
    TREE["VNode / 组件 / 编译器"]
    APP["App / 运行时 / 状态"]
    OUT["TTY / 字节输出 / 统计"]
    DATA["JSON IR / Unicode / 数值"]
  end

  subgraph PLAT["平台与依赖层"]
    POSIX["POSIX TTY<br/>isatty / termios / ioctl / select"]
    TP["third_party<br/>nlohmann json · exprtk · utf8proc · utf8cpp"]
    DL["dlopen / dlsym · pthread · stdout"]
  end

  HOST -->|"只依赖 expr_abi.h"| ABI
  ABI --> BRIDGE
  BRIDGE --> ENGINE
  CXX -.->|"直接 C++ API"| ENGINE
  ENGINE --> PLAT
  BRIDGE -.->|"dlopen 加载"| PLUG
  PLUG -.->|"传入函数表"| ABI
```

**契约方向**：R1 的自定义函数/常量/属性钩子是**入站注册**（宿主 → 引擎）；R2 的 `vapor_io_t` / `vapor_host_t` 是**出站回调表**（引擎 → 宿主）；R3 的 App 控制面与组件渲染器是**双向**（宿主建 App、引擎回调组件 `render`）。

---

## 2. 模块地图：Python `parts/*` ↔ C++

```mermaid
flowchart LR
  subgraph L0["L0 基础：值 / 字节 / 文本"]
    V["value.hpp/.cpp<br/>Value 八种类型"]
    U["util.hpp/.cpp<br/>tty_out · 宽度 · diff · 统计"]
    UNI["unicode.hpp/.cpp ← utf8proc"]
    NUM["numeric.hpp/.cpp ← exprtk"]
    JI["json_ir.hpp/.cpp ← nlohmann/json"]
    SG["sgr.hpp/.cpp<br/>Style · OSC8"]
    CL["color.hpp/.cpp<br/>四级降级"]
    SZ["size.hpp/.cpp"]
    I18["i18n.hpp/.cpp"]
    MO["mouse.hpp/.cpp"]
  end

  subgraph L1["L1 响应式与表达式"]
    RE["reactive.hpp/.cpp<br/>Ref · Computed · effect · State · h"]
    EX["expr.hpp/.cpp<br/>eval · interp · install_builtins"]
  end

  subgraph L2["L2 树与组件"]
    VN["vnode.hpp/.cpp<br/>parse_attrs · render_node · template_node"]
    CP["components.hpp/.cpp<br/>RenderContext · 22 内置组件"]
    MD["md_doc.hpp/.cpp"]
  end

  subgraph L3["L3 编译与运行时"]
    VI["vapor_ir.hpp/.cpp<br/>Op · VaporBlock · VaporRuntime"]
    OI["or_ir.hpp/.cpp<br/>.or IR · OrRuntime · build/verify/load"]
  end

  subgraph L4["L4 应用与输出"]
    AP["app.hpp/.cpp<br/>App · 事件/鼠标/键盘 · 帧"]
    TY["tty.hpp/.cpp<br/>TTY · paint_frame · 尺寸"]
    UI["ui.hpp/.cpp"]
    FA["vapor.hpp 聚合门面"]
  end

  subgraph ABI_L["ABI 侧（新增，无 Python 对应）"]
    E1["expr_abi.cpp<br/>R1 注册表/插件/句柄"]
    E2["host_abi.cpp<br/>R2 io/host/数据面"]
    E3["app_abi.cpp<br/>R3 App/组件/ctx"]
    E4["graphic.cpp / graphic_abi.cpp<br/>R4 caps/intent/帧/编码器"]
    E5["attr.cpp / attr_abi.cpp<br/>R5 属性/选择器/列 diff"]
    E6["attention.cpp / attention_abi.cpp<br/>R6 组件注意力/预算面"]
    E7["parallel.cpp / parallel_abi.cpp<br/>R7 固定池/任务图/epoch"]
    EH2["abi_handles.hpp · graphic_ext.hpp"]
  end

  V --> RE & EX & JI
  U --> TY & AP
  UNI --> U & SG
  NUM --> EX
  CL --> SG & TY
  RE --> VN & VI & OI & AP
  EX --> VN & CP & VI
  VN --> CP & MD
  CP --> AP
  VI --> AP
  OI --> AP
  AP --> TY & UI
  UI --> FA
  TY --> U
  E1 --- ABI_L
  E2 --- ABI_L
  E3 --- ABI_L
  E1 & E2 & E3 & E4 & E5 & E6 & E7 -.->|"复用同一套句柄/错误通道"| EH2
  E1 -.-> EX
  E2 -.-> U & TY & AP
  E3 -.-> AP & VN & CP
  E4 -.-> AP & VN & CP & TY
  E5 -.-> AP & CP & U
  E6 -.-> AP & CP & GR & U
  E7 -.-> AP & GR & U
```

### 逐文件映射表

| Python 原版 | C++ 实现 | 职责 |
|---|---|---|
| `00_runtime.py` | `util.hpp/.cpp` | 字节输出、ANSI、合并窗口、滚动平移、IO 统计 |
| `10_color.py` | `color.hpp/.cpp` | 颜色模式链、truecolor/256/basic/none 降级 |
| `20_i18n.py` | `i18n.hpp/.cpp` | zh/en/ru 三语文案 |
| `30_size.py` | `size.hpp/.cpp` + `tty.cpp` | `Size`、实时/虚拟尺寸、resize |
| `40_mouse.py` | `mouse.hpp/.cpp` | Termux 探测、SGR/X10 鼠标序列 |
| `50_tty.py` | `tty.hpp/.cpp` | `TTY`、双缓冲差异重绘、`read_key` |
| `60_reactive.py` | `reactive.hpp/.cpp` + `expr.hpp/.cpp` | Ref/Computed/effect/batch、State、h、表达式求值 |
| `70_vnode.py` | `vnode.hpp/.cpp` | `_interp`、`_parse_attrs`、`_render_node`、`auto_table` |
| `80_md_doc.py` | `md_doc.hpp/.cpp` | Markdown 渲染、内置文档 |
| `90_components.py` | `components.hpp/.cpp` | RenderContext、注册表、22 个内置组件 |
| `100_vapor.py` | `vapor_ir.hpp/.cpp` | 编译期指令 `Op`、段级缓存、`VaporRuntime` |
| `110_app.py` | `app.hpp/.cpp` | App、帧、事件/鼠标/键盘派发、快照 |
| `120_sgr.py` | `sgr.hpp/.cpp` | Style、parse/strip/fold/diff、OSC8 |
| `130_ui.py` | `ui.hpp/.cpp` + `vapor.hpp` | ui 门面与顶层快捷入口 |
| `140_or.py` | `or_ir.hpp/.cpp` | `.or` IR、多变体、`OrRuntime` |
| `_bindings.py` | `bindings.hpp/.cpp` + `host.hpp/.cpp` | 唯一耦合点：纯数据注入 + 中性宿主实现 |
| `__init__.py` | `vapor.hpp` | 聚合入口、版本常量、`__all__` 等价门面 |
| （新增） | `json_ir / unicode / numeric` | 编解码、Unicode、数学表达式 |
| （R1/R2/R3） | `expr_abi.h` + `*_abi.cpp` + `*ext.hpp` + `abi_handles.hpp` | 稳定 C ABI 与内部桥接 |

---

## 3. 渲染管线（核心视图）

```mermaid
flowchart TD
  START["宿主调用<br/>App::render / vapor_app_render"] --> DR["App::do_render<br/>render_seq++"]
  DR --> MODE{"vapor_mode ?"}

  MODE -->|"Vapor 编译路径"| VRP["VaporRuntime::render<br/>exec_ops 按 Op 产行"]
  MODE -->|"OR 路径"| ORP["OrRuntime::render<br/>零编译解码 + 变体查表"]
  MODE -->|"VDOM 路径"| VDOM["App::build_vdom<br/>events.clear()"]

  VDOM --> RES{"comp->render ?"}
  RES -->|"有 render 函数"| RV["comp->render(State&) → Value"]
  RES -->|"有 template_"| TN["template_node<br/>逐行 parse_attrs → h()"]
  RES -->|"都没有"| NOT["h(text, 提示文本)"]

  RV & TN & NOT --> RN["vnode::render_node 递归<br/>v-if / v-for / 事件注册 / 子节点"]
  RN --> COMP{"appabi::is_abi_component(tag) ?"}
  COMP -->|"是（R3 优先）"| ABI_C["RenderContext 填充<br/>→ render_component(tag, rc)"]
  COMP -->|"否"| HARD["硬编码 tag 分支<br/>text/button/box/badge/..."]
  HARD --> HC{"has_component(tag) ?"}
  HC -->|"是"| ABI_C
  HC -->|"否"| PLAIN["paint(tag/text)"]

  ABI_C --> CB["C ABI render 回调<br/>ctx 借用句柄 + 9 个访问器"]
  CB --> LINES["rc.lines(Value)<br/>字符串或列表 → vector&lt;string&gt;"]

  VRP & ORP & LINES & PLAIN --> JOIN["join_lines → 整帧 std::string"]
  JOIN --> TITLE{"title 非空 ?"}
  TITLE -->|"是"| COL["加粗青色标题 + 换行"]
  TITLE -->|"否"| DEDUP
  COL --> DEDUP{"与 frames.back() 相同 ?"}
  DEDUP -->|"相同"| RET["返回帧文本（不追加）"]
  DEDUP -->|"不同"| FRAMES["frames.push_back<br/>上限 200 · 触发 updated 钩子"]
  FRAMES --> RET

  RET --> FS["R4 FrameScope（render_seq）<br/>sync h → delete → merge_window diff → place → sync l"]
  FS -.->|"未装 caps 且 diff_mode=LINE 时零变化"| OUTPATH
  FS --> OUTPATH{"输出路径"}
  OUTPATH -->|"app_render / app_json"| BUF["C ABI 文本缓冲区<br/>返回 needed 字节数"]
  OUTPATH -->|"mount / paint_frame / fullscreen"| TTYO["tty_out(bytes)"]

  TTYO --> SINK{"R2 io_installed ?"}
  SINK -->|"是"| IOW["hostabi::io_write → io.write(user,bytes,n)<br/>随后 io.flush"]
  SINK -->|"否 / write 失败"| STD["fwrite(stdout) + fflush"]

  IOW & STD --> PTY["终端 / pty 对端<br/>CSI · OSC · ?1049h 备用屏"]
```

### 三条 diff 路径（均为行级）

| 位置 | 输入 | 产物 |
|---|---|---|
| `util.cpp::merge_window` | 前后两帧整段字符串 | `CSI i;1H` + 变化行 + `CSI K` 序列 |
| `tty.cpp::paint_frame` | `_frame_buf` 与新 `vector<string>` | 全画 `CSI r / H / 2K / 0J`，或逐行 `CSI i;1H CSI 2K` |
| `vapor_ir.cpp::patch_spans` | `last_` 与 `render()` | 变化行号列表（不产序列） |

`App::diff()` / `patch()` 复用 `merge_window`；`sgr::diff` 是 SGR 状态的字符串前缀 diff；`fold_sgr` 在进 sink 前折叠冗余 SGR。

---

## 4. 响应式状态与事件回路

```mermaid
flowchart LR
  subgraph STATE["State（reactive.cpp）"]
    R["refs_ · Ref"]
    C["computed_ · Computed"]
    P["props_ / plain_"]
    M["methods_ / methods_typed_"]
  end

  SET["State::set / App::set"] --> R
  R -->|"dep notify"| EFF["effect 队列<br/>install_render_effect"]
  EFF --> DR["App::do_render（追加帧）"]
  C -.->|"惰性求值"| CTX["State::ctx(extra) → Ctx"]
  STATE --> CTX
  CTX --> BI["install_builtins<br/>内建 + bindings.B + R1 扩展"]
  BI --> EV["expr::eval / interp<br/>双花括号插值 · v-if · v-for · @event · Vapor 指令 · .or"]
  EV --> RENDER["渲染产行"]

  DISP["App::dispatch(event,target,args)"] --> EVREC["events 表命中 EventRec"]
  EVREC --> EV
  EVREC --> TICKS["ticks / frame_hooks / owned_effects"]
  TICKS --> DR
  KEY["dispatch_key / mouse_handlers / HitRegion"] --> EVREC
  FT["frame_tick(now)"] --> TICKS
  FT -->|"now=0 时"| NOW["R2 io.now 单调时钟"]
```

- `app_on_key` / `App::on_key` 绑定「按键名 → 表达式」；`dispatch_key` 走 `key_handlers`。
- 鼠标：`on_mouse/on_click/on_wheel/...` → `mouse_handlers`，`region()` 建 `HitRegion`，`hit()` 查命中，`dispatch_mouse` 派发。
- `App::frames` 是**帧历史快照**（上限 200），与终端 scrollback 无关；`replay()` 重放帧文本。

---

## 5. `vapor_abi_t` 函数表演进（R1 → R14）

```mermaid
flowchart TD
  subgraph HEADER["固定头（永不改动）"]
    H1["struct_size = 2152 (R14)"]
    H2["abi_version = 1"]
    H3["magic = VPAB (0x56504142)"]
  end
  subgraph R1["R1 · 408 字节 · 51 个指针"]
    A1["值句柄 24 个：int/bool/real/str/strn/list/dict/clone/release/type/get/len/at/..."]
    A2["Ctx 7 个：new/new_default/free/set/get/has/del/count"]
    A3["求值 2 个：expr_eval / expr_deps"]
    A4["扩展注册 8 个：register_function/constant/attr, unregister, clear, count, name_at, doc"]
    A5["插件 3 个：plugin_load / unload / path"]
  end
  subgraph R2["R2 追加 · +128 字节 · 16 个指针"]
    B1["IO 后端 3 个：io_install / io_clear / io_installed"]
    B2["宿主服务 4 个：host_install / clear / installed / groups"]
    B3["数据面 8 个：from_json/to_json/encode/decode/sha256_hex/or_verify/configure/get_json/or_build"]
  end
  subgraph R3["R3 追加 · +240 字节 · 30 个指针"]
    C1["App 控制面 15 个：create/free/render/set/dispatch/frame_tick/mount/unmount/close/json/eval/inject_json/provide/on_key"]
    C2["组件 5 个：component_register/unregister/count/name_at/info"]
    C3["ctx 访问器 9 个：eval/interp/prop/child/width/region/tag/text/color"]
    C4["收尾 2 个：app_create_json / app_dispatch_key"]
  end
  subgraph R4["R4 追加 · +80 字节 · 10 个指针"]
    D1["能力 4 个：caps_install / caps_clear / caps_installed / caps_detect"]
    D2["帧边界 2 个：frame_begin / frame_commit"]
    D3["ctx 图形 4 个：ctx_caps / ctx_graphic_place / ctx_graphic_delete / ctx_graphic_key"]
  end
  subgraph R5["R5 追加 · +136 字节 · 17 个指针"]
    E1["属性注册表 5 个：attr_register / unregister / count / name_at / info"]
    E2["span 表 3 个：attr_place / attr_clear / attr_spans_json"]
    E3["选择器 2 个：attr_selector_compile / attr_select"]
    E4["列 diff 4 个：diff_mode / diff_mode_set / col_diff / col_diff_stats"]
    E5["ctx 属性 2 个：ctx_attr_place / ctx_attr_bits + attr_apply"]
    E6["混合 diff 1 个：hybrid_diff（R5 扩展，+8B）"]
  end
  subgraph R6["R6 追加 · +120 字节 · 15 个指针"]
    F1["安装 3 个：attention_install / clear / installed"]
    F2["焦点 2 个：attention_focus / focus_set"]
    F3["视口 2 个：attention_viewport / viewport_set"]
    F4["计算 3 个：attention_watch / dirty_rows / frame"]
    F5["诊断 2 个：attention_decisions / stats"]
    F6["ctx 访问器 3 个：ctx_attention_weight / decision / focus"]
  end
  subgraph R7["R7 追加 · +96 字节 · 12 个指针"]
    G1["安装 3 个：parallel_install / clear / configured"]
    G2["预算 1 个：parallel_budget"]
    G3["任务 4 个：task_submit / cancel / drain / stats"]
    G4["帧内 4 个：task_wait / take / results / trace"]
  end
  subgraph R8["R8 追加 · +48 字节 · 6 个指针（边界补齐）"]
    H1["parallel_epoch_bump / parallel_epoch / parallel_epoch_bumps"]
    H2["parallel_budget_deferred / parallel_host_calls / parallel_state_write_touches"]
  end
  subgraph R9["R9 追加 · +56 字节 · 7 个指针（收口）"]
    I1["parallel_replay_drain / replay_applied / replay_dropped"]
    I2["parallel_cost_observe / parallel_cost_profile"]
    I3["parallel_effect_owner / parallel_effect_trace"]
  end
  subgraph R10["R10 追加 · +136 字节 · 17 个指针（契约闭环）"]
    J1["scroll_install / apply / view / stats"]
    J2["term_misc_install / emit ; reactive_diag"]
    J3["trace_sink_install / emit / history ; frame_history"]
  end
  subgraph R11["R11 追加 · +144 字节 · 18 个指针（C 组模型升级）"]
    K1["draw_install / cell / dirty_rect / layer / frame / compose / raw"]
    K2["graphic_create / destroy / query / list / count"]
    K3["probe_config_install / clear / installed / view"]
  end
  subgraph R13["R13 追加 · +280 字节 · 35 个指针（清单收口）"]
    L1["caps 后继 4 个：abi_revision / capability_query / names / count"]
    L2["A4 构造面 4 个；A2 帧预算 4 个；D2 语法扩展 5 个"]
    L3["D1 .or 互通 4 个；D5 插件元数据 4 个；C3 解码/超链接 7 个"]
    L4["结构化 commit 3 个 + 其余数据面/诊断指针"]
  end
  subgraph R14["R14 追加 · +272 字节 · 34 个指针（动画/页面/CSS/模块）"]
    M1["动画 9 个：anim_create/destroy/list/count/start/stop/tick/value/stats"]
    M2["页面 11 个：page_push/pop/back/replace/current/list/depth/store_set/store_get/view"]
    M3["CSS 8 个：css_load/rule_add/query/theme/classes/view/clear"]
    M4["模块 9 个：load_file/load/import/export/resolve/symbols/view/clear"]
  end
  HEADER --> R1 --> R2 --> R3 --> R4 --> R5 --> R6 --> R7 --> R8 --> R9 --> R10 --> R11 --> R13 --> R14
```

| 修订 | 尺寸宏 | 累计字节 | 新增能力位 | 核心类型 |
|---|---|---|---|---|
| R1 | `VAPOR_ABI_SIZE_R1` | 408 | `FUNCTION/CONSTANT/ATTR/PLUGIN/EVAL/DEPS/JSON` | `vapor_value_t`, `vapor_ctx_t`, `vapor_plugin_t`, `vapor_fn_desc_t` |
| R2 | `VAPOR_ABI_SIZE_R2` | 536 | `IO/HOST/DATA` | `vapor_io_t`(72B), `vapor_host_t`(40B), `vapor_data_format_t` |
| R3 | `VAPOR_ABI_SIZE_R3` | 776 | `APP/COMPONENT` | `vapor_app_t`, `vapor_component_ctx_t`, `vapor_component_desc_t`(R3=48B) |
| R4 | `VAPOR_ABI_SIZE_R4` | 856 | `GRAPHIC/FRAME/CAPS` | `vapor_caps_t`(72B), `vapor_frame_t`(32B), `vapor_graphic_intent_t`(104B), `component_desc` R4=56B(+`graphic_render`) |
| R5 | `VAPOR_ABI_SIZE_R5` | 992 | `ATTRS/SELECTOR/COL_DIFF` | `vapor_attr_def_t`(48B), `vapor_attr_span_t`(80B), `vapor_attr_selector_t`(68B), `vapor_col_stats_t`(48B) |
| R6 | `VAPOR_ABI_SIZE_R6` | 1120 | `ATTENTION` | `vapor_attention_t`(80B), `vapor_attention_item_t`(160B), `vapor_attention_stats_t`(112B) |
| R7 | `VAPOR_ABI_SIZE_R7` | 1216 | `PARALLEL/TASK` | `vapor_parallel_t`(48B), `vapor_task_desc_t`(104B), `vapor_task_result_t`(192B), `vapor_task_stats_t`(96B) |
| R8 | `VAPOR_ABI_SIZE_R8` | 1264 | `REPLAY` | **无新描述符**（只追加 6 个函数指针） |
| R9 | `VAPOR_ABI_SIZE_R9` | 1320 | `REPLAY_QUEUE/COST_PROFILE/EFFECT_OWNER` | **无新描述符**（只追加 7 个函数指针） |
| R10 | `VAPOR_ABI_SIZE_R10` | 1456 | `SCROLL/TERM_MISC/REACTIVE_DIAG/TRACE_SINK` | `vapor_scroll_t`(56B), `vapor_scroll_stats_t`(56B), `vapor_term_misc_t`(64B), `vapor_trace_sink_t`(32B) |
| R11 | `VAPOR_ABI_SIZE_R11` | 1600 | `CELL_GRID/DRAW_BUS/GRAPHIC_HANDLE` | `vapor_draw_t`(64B), `vapor_graphic_t`(80B), `vapor_probe_config_t`(32B) |
| R13 | `VAPOR_ABI_SIZE_R13` | 1880 | **0（caps 用满 32 位）** | `vapor_plugin_meta_t`(48B), `vapor_parser_provider_t`(48B), `vapor_hyperlink_t`(48B) |
| R14 | `VAPOR_ABI_SIZE_R14` | 2152 | **0（改用命名能力）** | `vapor_anim_t`(296B), `vapor_anim_stats_t`(48B), `vapor_page_t`(332B), `vapor_css_rule_t`(456B), `vapor_module_t`(840B) |

**兼容契约**：`abi_version` 恒为 1，只在末尾追加字段，老插件检查 `abi->struct_size >= VAPOR_ABI_SIZE_Rn` 判断可用修订；`VAPOR_ABI_REVISION=14` 仅作信息位；caps 饱和后能力发现改用 `vapor_capability_query(name)`（18 个 R13 + 17 个 R14 命名能力，合计 67 项）。R4 组件描述符按 `struct_size >= VAPOR_COMPONENT_DESC_SIZE_R4` 判断 `graphic_render` 可见，R3 尺寸（48B）组件原样能跑。描述符统一 `struct_size + abi_version` 打头，校验失败返回 `VAPOR_ERR_BAD_VERSION`。

**统一规则**：返回/写出的句柄归调用者，参数一律借用；`vapor_component_ctx_t` 只在 render 回调期间有效；字符串类 API 返回「所需字节数含 NUL」，二进制类用 `status + needed`；C++ 异常不跨边界 → 状态码 + 线程局部 `last_error`；扩展/宿主/组件失败分别渲染成 `<ExtError: ...>` / `<HostError: ...>` / `<ComponentError: ...>`，不中断整帧。

---

## 6. R2 注入面与 R3 控制面（组合视图）

```mermaid
sequenceDiagram
  participant H as 宿主（C / ctypes）
  participant ABI as expr_abi.h 函数表
  participant R2 as host_abi.cpp
  participant R3 as app_abi.cpp
  participant E as C++ 引擎
  participant IO as IO 后端

  H->>ABI: vapor_abi_table() 检查 struct_size / caps
  H->>R2: io_install(vapor_io_t) / host_install(vapor_host_t)
  H->>R3: component_register(desc)
  H->>R3: app_create(tpl,data_json,width) 或 app_create_json(root_json)
  R3->>E: define_component + create_app(comp_value, data, width)
  H->>R3: app_render / app_frame_tick
  R3->>E: App::render / App::frame_tick
  E->>R2: hostabi::io_dimensions / io_now / io_is_tty
  R2->>IO: dimensions(user,&w,&h) / now(user)
  E->>R2: hostabi::host_call(group,method,args)
  R2->>H: host.call(user,group,method,argv,argc,&out)
  H-->>R2: VAPOR_OK + out 或 NOT_FOUND（回落中性实现）
  E->>R3: appabi::is_abi_component(tag) → true
  R3->>H: desc.render(user, ctx, &out)
  H->>ABI: ctx_eval / ctx_interp / ctx_prop / ctx_width ...
  H-->>R3: out（字符串或列表值）
  R3-->>E: Value → rc.lines() → 帧行
  E->>R2: hostabi::io_write(bytes)
  R2->>IO: io.write(user,bytes,n) → io.flush(user)
  H->>R3: app_json / app_eval / app_dispatch / app_mount
  H->>R3: app_free → component_unregister → host_clear → io_clear
```

**推荐装配顺序**：`io_install` → `host_install` → `component_register` → `app_create*` → 渲染循环 → `app_free` → `component_unregister` → `host_clear` → `io_clear`。`io_install`/`io_clear` 会同步全局 `TTY` 的 `live`/`color` 与帧缓冲有效性；`host_install`/`host_clear` 触发 `host::api()` 重建 `bindings.B` 的 callable 包装。

### 回落语义矩阵

| 注入项 | 已安装 | 未安装 / 失败 |
|---|---|---|
| `io.write` | 全部 `tty_out` 改走后端 | `fwrite(stdout)+fflush` |
| `io.dimensions` | 宿主尺寸 | `ioctl(TIOCGWINSZ)` → 环境变量 → 80×24 |
| `io.read_key` | 宿主键盘，引擎做鼠标序列归一化 | `termios + select` |
| `io.now` | `frame_tick` 缺省时钟、帧回调 `now` | 0 |
| `host.call` 命中 | 宿主值进入 `{{ }}` 等所有求值路径 | — |
| `host.call` = `NOT_FOUND` | 回落中性 VFS/pkg/mpx/debug | 同左（无宿主表时） |
| 组件 `render` 失败 | `<ComponentError: tag>` | 内置 tag 分支 / `paint()` |
| `caps_install` | 出口层能力生效，帧边界挂 `render_seq` | 默认路径零变化（无图形能力） |
| 编码器失败 / 超 `max_bitmap_bytes` | `<GraphicError>` 只进 `debug_trace` | 回落 halfblock，不中断整帧 |
| `diff_mode` = LINE（默认） | `merge_window` 行级产物 | 旧路径零变化 |
| `diff_mode` = COLUMN / AUTO | 列级产物经 commit 第 3 步或独立 diff 出口 | AUTO 取更省者 |

---

## 7. 插件生命周期与回滚

```mermaid
sequenceDiagram
  participant H as 宿主
  participant P as vapor_plugin_load
  participant D as dlopen
  participant I as vapor_plugin_init
  participant REG as 扩展注册表 / 组件注册表

  H->>P: plugin_load(path)
  P->>P: begin = R().next_id<br/>comp_begin = component_checkpoint()
  P->>D: dlopen(path) / dlsym("vapor_plugin_init")
  P->>I: init(abi, abi_version=1, &out_user)
  I->>REG: ext_register_function / constant / attr<br/>component_register
  REG-->>I: OK
  I-->>P: OK + out_user
  P->>P: end = R().next_id<br/>p->id_begin/id_end, p->comp_id_begin
  P-->>H: vapor_plugin_t*

  Note over P,I: init 失败路径
  P->>REG: 按 id >= begin 回收扩展 + dispose(destroy)
  P->>REG: component_rollback(comp_begin)
  P->>D: dlclose

  Note over H,REG: 卸载路径
  H->>P: plugin_unload(p)
  P->>REG: 按 [id_begin,id_end) 精确回收
  P->>REG: component_rollback(comp_id_begin)
  P->>I: fini(user)
  P->>D: dlclose
```

`user` 由 `std::shared_ptr<void>` 保活，deleter 调 `destroy`；回调前取表快照再解锁，回调内可重入任意 `vapor_*` API。

---

## 8. 构建、测试与交付拓扑

```mermaid
flowchart LR
  SRC["37 src/*.cpp<br/>utf8proc.c 以 -std=c99"] --> PIC["build/pic/*.o<br/>单一 -fPIC 对象集"]
  NUM["numeric.cpp 独立规则<br/>exprtk 裁剪宏 + 分节"] --> PIC
  HDR["include/vapor/*.hpp/.h<br/>expr_abi.h 纯 C"] -->|"-MMD -MP 头依赖"| PIC
  STAMP["build/pic/.flags<br/>选项变化触发重编"] --> PIC
  CACHE["ccache / tools/vapor-cache.sh<br/>exact/all 双模式 + 别名双写"] -.->|"clean 后 38 命中 0 miss"| PIC
  PIC --> SO["build/libvapor.so<br/>主产物 · soname=.1 · 268 导出<br/>gold + --gc-sections"]
  PIC --> AR["build/libvapor.a<br/>可选 · C++ 内部 API"]

  AR --> CPP["build/hello · build/demo · build/test_core"]
  SO --> CSET["build/test_* (13 个纯 C)<br/>build/*_host (6 个纯 C)"]
  SO --> CTPY["test_expr_abi_ctypes.py"]
  SO --> INS["install → PREFIX/lib + vapor.pc"]

  CPP & CSET --> SUITE["make test = 872 断言"]
  CTPY -->|"303"| CT["make test_ctypes"]
  SO --> CHK["make check_shared<br/>只链接 -lvapor"]
  SUITE & CT --> ZIP["vapor_c++实现.zip<br/>排除 build/"]
  CMAKE["CMakeLists.txt<br/>CTest 14 项 · cmake-build/"] -.->|"等价构建"| SUITE
  FAST["make FAST=1<br/>-O0 + 跳过 .a/C++ 示例"] -.->|"开发档"| SO
  JOBS["默认 -j$(nproc)<br/>命令行 -jN 优先"] -.->|"并行度"| PIC
  GOLD["ld.gold + --threads<br/>可执行文件 -Wl,-s"] -.->|"链接加速 1.86×"| SO
```


| 断言集 | 数量 | 语言 | 覆盖 |
|---|---|---|---|
| `test_core.cpp` | 103 | C++17 | 全引擎 + R2 后端接入 + R3 组件覆盖硬编码 tag |
| `test_expr_abi.c` | 46 | C99 | R1 函数表/句柄/求值/注册/插件生命周期 |
| `test_host_abi.c` | 48 | C99 | R2 尺寸/能力、io/host 安装与 destroy、宿主服务入 `{{ }}`、6 格式往返、BASE64 二进制安全、SHA-256、`.or` 闭环、configure |
| `test_app_abi.c` | 49 | C99 | R3 App 完整生命周期、组件 ctx 访问器、JSON VNode 自定义 tag、错误渲染、插件注册/卸载回滚 |
| `test_graphic_abi.c` | 70 | C99 | R4 函数表/能力位、caps 恒值/探测、commit 五步顺序、四编码器形状、tmux 信封、DEDUP/replay、清理挂钩、`<Image>` halfblock |
| `test_attr_abi.c` | 76 | C99 | R5 属性位/SGR、选择器编译匹配、span 表、列簇归并、CJK 列对齐、AUTO 成本、ctx 访问器、清理挂钩 |
| `test_attention_abi.c` | 53 | C99 | R6 注意力：focus owner 可读 / viewport 求交 / deps / 预算 / DEFER+carry / ctx 访问器 / 清理挂钩 |
| `test_parallel_abi.c` | 56 | C99 | R7 固定池：lane/cost/budget、epoch stale≠defer、deadline、drain 早于 fini、io.write 单线程 |
| `test_boundary_abi.c` | 39 | C99 | R8 边界：epoch 同步切换点、budget 截断、HOST_CALL 真实 payload、写状态被拒、未知 kind UNSUPPORTED |
| `test_replay_abi.c` | 42 | C99 | R9 收口：写状态主线程重放、cost EMA、组件真绑定、effect 归属 |
| `test_r10_abi.c` | 55 | C99 | R10：滚动悬空债、终端杂项、只读诊断、trace 总线与帧历史 |
| `test_r11_abi.c` | 64 | C99 | R11：Cell 网格/z-index/占位符、compose 零 ANSI、图形句柄、探测可配 |
| `test_expr_abi_ctypes.py` | 242 | Python | 跨语言：io/host 表安装、CBOR 往返、`or_build→or_verify`、**从 Python 注册组件并驱动完整一帧**、R4 caps/frame/graphic_render/`<Image>`、R5 attr/selector/col_diff/AUTO |

---

## 9. 当前渲染模型的准确定位（R11 落地后）

```mermaid
flowchart TB
  subgraph MODEL["引擎持有的模型（R6 未建 Cell 网格）"]
    LINES2["vector&lt;string&gt; 行<br/>每行 = UTF-8 + 已嵌入 SGR/OSC8"]
    FB["_frame_buf 行缓冲"]
    FR["App::frames 帧历史（≤200）"]
    LINES2 --> FB & FR
  end
  subgraph DIFF["diff 层：行级 / 列级并存可切换"]
    MW["merge_window 行级"]
    CD["column_bytes 列级<br/>无状态列切分 → run → 列簇"]
    AT["属性 span 表<br/>require/forbid/tag/范围 选择器"]
    AUTO["AUTO：整帧二选一"]
    HY["HYBRID：逐行二选一后合并"]
    MW --> AUTO
    CD --> AUTO
    MW --> HY
    CD --> HY
    AT --> CD
  end
  subgraph ATTN6["R6 注意力面（只读裁决，不进模型）"]
    A6F["focus owner 可读状态"]
    A6V["视口 ∩ 脏行求交"]
    A6C["weight + budget_ops/us"]
    A6P["probe_bind / place_allowed"]
    A6F & A6V & A6C --> A6P
  end
  subgraph SIDE["R4 旁路（与 diff 并列，绝不进模型）"]
    CAPS2["vapor_caps_t 全局只读单例"]
    INT["vapor_graphic_intent + epoch 注册表"]
    COMMIT["commit 五步<br/>sync h → delete → diff → place → sync l"]
    ENC["出口层编码器<br/>halfblock / Sixel / Kitty / iTerm2"]
    CAPS2 --> INT --> COMMIT --> ENC
  end
  subgraph SINK2["单一出口"]
    TO["tty_out(bytes) · 既有 7 个调用点一个都不动"]
    IW["R2 io.write 或 stdout"]
    TO --> IW
  end
  subgraph TERM["终端 / pty 对端拥有"]
    SR["滚动区 · scrollback"]
    ALT["备用屏 ?1049h"]
    GR["图形协议解码（Sixel/Kitty/iTerm2）"]
  end
  AUTO --> SINK2
  HY --> SINK2
  COMMIT -.->|"R4 新增第 8 个出口"| SINK2
  AUTO -.->|"R5 独立 diff 出口（mode≠LINE 且无 caps）"| SINK2
  SINK2 --> TERM
  NOTE["仍无完整 Cell 网格 · 无 layer/z-order · 无 Unicode 占位符<br/>无 scrollback 缓冲 · scroll_shift/decstbm 仍悬空"]
  DIFF -.-> NOTE
```

对应上一轮四个关键问题，R4/R5 之后的状态：

1. **不是字符网格，也不是分层绘制指令**：仍是「按行组织的字符串网格 + 直接生成的 ANSI 字节流」；R5 的列切分是**无状态**的，不存 glyph 状态表。
2. **滚动与 scrollback 归终端**：`?1049h` 备用屏 + `CSI r` 恢复滚动区；`scroll_shift` / `decstbm` 全仓仍无调用点。
3. **单一 sink，后端不拼序列**：`tty_out` 既有 7 个调用点一个都不动，`vapor_io_t` 仍是 72B；R4 commit 与 R5 独立 diff 各新增一个出口，拿到的仍是已编码字节串。
4. **图形有身份（R4）、属性有身份（R5）**：图形 = `vapor_graphic_intent` + epoch 注册表，不进 `vector<string>`/`frames`；属性 = 位掩码 + `vapor_attr_span_t` + 选择器，只在列 diff 产物里以 SGR 开/关序列出现。组件 ABI 返回值形状始终不变。

**用户点出的列 diff 收益**：三行各改一个字符（同列）时，行级 `merge_window` 要 3 个整行重画；列级
`changed_lines=3 runs=3 columns=1`，只发一个列簇里的 3 个 `CSI r;2H + 字符`，不重发未变行、不擦整行。
`AUTO` 实测 line=15B / col=7B → 选 COLUMN；
**`HYBRID` 实测全行级 43B / 纯列级 50B / 混合 33B**（`line_rows=1 column_rows=2`），比 AUTO 能选到的两种都省。

---

## 10. R11 已落地 / R12 明确不做

```mermaid
flowchart LR
  subgraph R7D["R7 已落地：并行昂贵纯计算，不是渲染"]

    B1["固定 worker pool（不每帧起线程）<br/>vapor_io_t 仍 72B / tty_out 7 调用点不动"]
    B2["lane=weight 饥饿顺序<br/>cost=槽内序+入池资格<br/>budget=槽数+deadline"]
    B3["不可变 Ctx/intent 快照<br/>computed_ 与 fold_sgr 留主线程"]
    B4["epoch 代际取消：过期丢弃<br/>超时才 defer（防饿死 carry）"]
    B5["collect 只等 deadline 不 join 全池<br/>commit 五步 / CSI ?2026 h-l 串行"]
    B6["task_drain 早于 fini<br/>parallel_stats / task_trace / 4 个真实 io 计数"]
    B1 --> B2 --> B3 --> B4 --> B5 --> B6
  end
  subgraph R8D["R8 已落地：边界补齐（不是新模型）"]
    C1["epoch 同步 bump 挂 7 个切换点<br/>+ 宿主显式 parallel_epoch_bump"]
    C2["budget_bytes 逐条截断 place<br/>超预算 replay_placement 下帧"]
    C3["HOST_CALL 真接入 hostabi::host_call<br/>VAPOR8/DATA 三 op，无占位 JSON"]
    C4["写状态 API 只读守卫<br/>明确拒绝 + state_write_defer trace"]
    C1 --> C2 --> C3 --> C4
  end
  subgraph R12["R12 才启动（需要独立决断）"]
    H["完整 Cell 网格对象"]
    I["Unicode 占位符"]
    K["z-index 合成器"]
    L["真实图像解码 / 像素重采样"]
    M["effect name 反查组件归属<br/>真实耗时剖析替代字节启发式"]
    H --> K
    I --> K
    L --> H
  end
  R9D["R9 已落地：收口<br/>重放队列 / cost EMA / 组件真绑定 / effect 归属"]
  R10D["R10 已落地：契约闭环<br/>滚动表 / 终端杂项 / 只读诊断 / trace 总线"]
  R11D["R11 已落地：结构化绘制面<br/>Cell 网格 / 指令总线 / 图形句柄 / 探测可配"]
  R7D --> R8D --> R9D --> R10D --> R11D -.->|"条件满足才启动"| R12
```

**R8 已补齐**：epoch 同步 bump、`budget_bytes` 逐条截断 place、HOST_CALL 真接入与数据面去占位、
工作线程写状态 API 可观测拒绝（`docs/BOUNDARY_ABI.md`）。
**R12 明确不做**：完整 Cell 网格、Unicode 占位符、z-index 合成器、真实图像解码、
真实 PNG/JPEG 解码与像素重采样、OSC8 超链接升格、A4 App 构造面补全、
D1/D2/D5 数据面增量、注意力直接驱动 `auto_refresh` 调度、把 commit 五步整体迁到结构化面
（R11 起是双轨）。C1/C2/C3 已在 R11 落地，详见 `docs/R11_ABI.md`。
**R8 明确不改**：`vapor_io_t`（72B）、`tty_out` 七个调用点、`merge_window`、R4 commit 五步顺序、
R3 组件 ABI 返回值形状（`cost_hint` 是纯追加字段）。
**默认关闭**：`parallel_configured()==0` 时 `frame_submit`/`collect` 是 no-op，
第 4 步完全回落 R4 串行 `encode_place`，R1~R7 路径零变化。

完整规范见 `docs/PARALLEL_ABI.md` 与 `docs/BOUNDARY_ABI.md`，纯 C 演示见 `examples/parallel_host.c`，
56 项断言见 `tests/test_parallel_abi.c`，39 项 R8 断言见 `tests/test_boundary_abi.c`，
242 项跨语言实证见 `tests/test_expr_abi_ctypes.py`，R11 规范见 `docs/R11_ABI.md`。

## 附录：关键常量与入口速查

| 项 | 值 |
|---|---|
| `VAPOR_VERSION` / `TUI_VERSION` | 5.2.0（对齐 Python 原版） |
| `VAPOR_ABI_VERSION` / `VAPOR_ABI_MAGIC` | 1 / `0x56504142` |
| `VAPOR_ABI_REVISION` | 11 |
| 函数表 / `vapor_io_t` / `vapor_host_t` / `vapor_caps_t` / `vapor_frame_t` / `vapor_graphic_intent_t` | 1600 / 72 / 40 / 72 / 32 / 104 字节 |
| `vapor_attr_def_t` / `vapor_attr_span_t` / `vapor_attr_selector_t` / `vapor_col_stats_t` | 48 / 80 / 68 / 72 字节（基础 48） |
| `vapor_component_desc_t` R3 / R4 | 48 / 56 字节（末尾追加 `graphic_render`） |
| 能力位 | 32 个，`vapor_abi_capabilities()=0xFFFFFFFF`（用尽） |
| `vapor_attention_t` / `_item_t` / `_stats_t` | 80 / 160 / 112 字节 |
| `vapor_parallel_t` / `vapor_task_desc_t` / `_result_t` / `_stats_t` | 48 / 104 / 192 / 96 字节 |
| diff 模式 | LINE（默认）/ COLUMN / AUTO（整帧二选一）/ HYBRID（逐行二选一后合并） |
| ABI 尺寸 | R5=992，R5_HYBRID=1000，R6=1120，R7=1216，R8=1264，R9=1320，R10=1456，R11=1600 |
| 状态码 | 13 个（OK + 12 ERR），线程局部 `last_error` |
| 值类型 | 8 种：None/bool/int/real/str/list/dict/callable |
| 数据格式 | JSON / CBOR / MessagePack / UBJSON / BASE64 / REPR |
| `app_json` 视图 | 13 个：`snapshot/frame_stats/vapor_info/vapor_stats/or_info/size/diff/patch/replay/frames/debug_trace/termux_info/mouse_caps` |
| 内置组件 | 24 个（R4 新增 `image`/`Image`）；`component_count` 只统计 ABI 注册项 |
| `app_json` 视图 | 13 个；`termux_info`/`mouse_caps`/`debug_trace` 在 R4 扩 caps 列 |
| 唯一 C++ 聚合入口 | `#include "vapor/vapor.hpp"` |
| 唯一 C ABI 入口 | `#include "vapor/expr_abi.h"` |
