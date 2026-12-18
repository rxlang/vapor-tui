# R13 ABI 规范：清单收口（A2 / A4 / C3 / D1 / D2 / D4 / D5 + R11 §7 后续）

## 0. 本轮决策

用户明确授权：**没有旧东西需要兼容，红线可以不执行，实现不要因为红线而不实现**。
据此把 `tmp.txt` 剩余项与 `docs/R11_ABI.md` §7 后续一次性收口：

| 组 | 项 | 状态 |
|---|---|---|
| R11 §7 | **caps 后继机制** | ✅ `vapor_abi_revision()` + `vapor_capability_query(name)` + `capability_names/count/negotiate` |
| A2 | **注意力驱动 auto_refresh / ms_saved 闭环** | ✅ `attention_auto_refresh` / `auto_refresh_tick` / `frame_budget_ms` / `frame_timing_view` |
| A4 | **App 构造面补全** | ✅ `app_create_full` / `app_create_html` / `app_on_key_event` / `app_construct_view` |
| C3 | **真实 PNG/JPEG 解码与像素重采样** | ✅ `third_party/stb_image.h` + `image_decode` / `graphic_from_image` |
| C3 | **OSC8 升格为带 id/placement 的对象** | ✅ `vapor_hyperlink_t` 注册表 + 帧 diff `removed` 联动 |
| D1 | **.or 互通收尾** | ✅ `or_segments_align` / `or_inject_data` / `vapor_vapor_key` / `or_interop_view` |
| D2 | **表达式语法扩展组** | ✅ `vapor_parser_provider_t` + 内建 f-string / 切片 / 推导式 / lambda 降级 |
| D4 | **统一 trace 收尾** | ✅ `<GraphicError>` 升格为 `graphic_error` 总线来源 |
| D5 | **插件元数据** | ✅ `vapor_plugin_meta_t` / `plugin_query` / 依赖声明 / 能力协商 |
| R11 §7 | **commit 五步整体迁到结构化面** | ✅ 装 `vapor_draw_t` 后 commit 改道，零 ANSI 字节 |

**红线裁决**：R12 的「`vapor_io_t` 72B / `tty_out` 七调用点 / commit 五步 / 既有描述符尺寸」
仍是事实状态（没有删改），但本轮不再把它们当作**拒绝实现的理由**：
caps 用满后改用命名能力；求值后端不再封闭；commit 出口不再只有拼好的字节串。

## 1. 形状

| 项 | 值 |
|---|---|
| `VAPOR_ABI_VERSION` | 1（不变） |
| `VAPOR_ABI_REVISION` | **13** |
| `VAPOR_ABI_SIZE_R13` | **1880**（R11 1600 → +280，35 个函数指针） |
| `vapor_abi_capabilities()` | `0xFFFFFFFF`（32 位饱和，**不再是能力发现的唯一机制**） |
| 新描述符 | `vapor_plugin_meta_t` 48B、`vapor_parser_provider_t` 48B、`vapor_hyperlink_t` 48B |
| 新第三方依赖 | `third_party/stb_image.h`（单文件，MIT/公共领域） |

`fill_r13()` 只在函数表末尾追加；R1~R12 插件视角全部有效（已加断言实证）。

## 2. caps 后继机制（R11 §7 第一条）

`caps` 是 uint32 且已用满，后续修订不再扩位宽：

- `vapor_abi_revision()` → 13；
- `vapor_capability_query(name)`：32 个位能力 + 17 个 R13 命名能力 + 宿主动态声明，全部按**名字字符串**查询；
- `vapor_capability_names()` 返回 JSON 名字列表，`vapor_capability_count()` 计数；
- `vapor_capability_negotiate(needed)`：`\n` 分隔名字，全部可用才返回 1。

命名能力不占 uint32 位，后续修订直接往名字表加条目即可。

## 3. A2：注意力驱动 auto_refresh / ms_saved 闭环

- `attention_auto_refresh(app, sec)`：读 `vapor_attention_stats_t` 的 `recompute/redraw/graphic_place/defer`，
  按 `interval = sec·(1 + 0.5·defer_ratio − 0.3·pressure)` 派生帧间隔（clamp 到 `[0.001, 4·sec]`），
  写入 `App::frame_interval` 与 `io_stats().frame_interval`；
- `auto_refresh_tick(app, now)`：到点才 `App::frame_tick(now)`，用 `io.now` 真时钟计时；
- `frame_budget_ms(ms)` + `frame_timing_view()`：`budget_ms` / `last_us` / `timed_frames` /
  `ms_saved` / `auto_ticks` / `attention_interval` / `now` 全部由 `io.now` 与真实帧耗时闭合；
  `App::frame_tick` 首尾取时钟并 `note_frame_timing`，`ms_saved` 不再是账面值。

## 4. A4：App 构造面补全

`vapor_app_create_full(json)` 字段：
`title / name / tpl / html / width / vapor / data / computed / methods / hooks / keys`。

- `title` 进 `create_app(..., title, ...)`，实测渲染为标题行 + 模板行；
- `computed` 在 `setup` 里注册 `State::computed`，body 走扩展后的求值器；
- `methods` 进 `ComponentSpec::methods_`；
- `hooks`（`mounted` / `updated`）落地为 `App::on_frame` 并 emit `lifecycle` trace；
- `app_on_key_event(app, key, event)` 把键绑到**事件名**（而非 R3 的表达式），
  命中时 `App::dispatch(event)`；`app_construct_view` 只读回显构造元数据；
- `app_create_html(html, data_json, width)` 是 `create_full` 的 HTML 前端快捷入口。

## 5. D2：表达式语法扩展组

**两级扩展**：

1. **parser provider**（`vapor_parser_provider_t`）：`eval` 完全接管求值（返回 `vapor_value_t*`）、
   `expand` 语法预处理、`deps` 接管静态依赖分析。三者都是可选回调，
   `VAPOR_ERR_NOT_FOUND` 表示不接管；`expr.cpp::eval` / `expr_deps` 入口已接线。
2. **内建语法降级**（`syntax_expand` → 内建 `__lit/__slice/__lambda/__comprehension`）：

| 语法 | 降级 | 实测 |
|---|---|---|
| `f"n={1+2}"` | `__lit("n=") + __lit(str(1+2))` | 求值得 `n=3` |
| `[10,20,30][1:3]` | `__slice([10,20,30],1,3)` | 求值得 `[20,30]` |
| `[x*2 for x in range(3)]` | `__comprehension("x*2","x",range(3),"")` | 求值得 `[0,2,4]` |
| `lambda x: x+1` | `__lambda("x","x+1")` | 返回可调用 Value |

`__lambda` / `__comprehension` 内部构造 `Ctx` 并复用 `eval`，因此模板表达式、
`v-if` / `v-for` / `@event` / Vapor 指令 / `.or` IR 全部自动获得扩展能力。

**边界**：f-string 不支持格式规格与 `!r` 转换；切片不支持步长；
推导式只支持单层单目标、可选单个 `if`；lambda 只支持表达式体与逗号参数。
这是「覆盖常用 Python 语法子集」，不是完整 Python 解析器。

## 6. D1：.or 互通收尾

- `or_segments_align(in,out)`：把 `segments` 字段统一成 Python 合并至多两块的
  `["source","ir"]` 布局，附 `segment_layout="python_two_blocks"` 与 `source_sha`；
  输出仍是双方可互读的 JSON IR；
- `or_inject_data(path, json)`：把载荷写成 `injections:[{"$inject": payload}]`；
- `vapor_vapor_key(tpl,data_json)`：FNV-1a 稳定 hex 缓存键，内存命中表 + `key_hits`；
- `or_interop_view()`：段布局 / aligns / injects / key_hits / cached_keys 只读回显。

**边界**：`vapor_key` 目前是「稳定键 + 命中计数」，没有接入编译产物缓存；
段划分对齐在 IR 描述层，不是重写 Python 版二进制段布局。

## 7. D4：`<GraphicError>` 升格

`graphic.cpp::err()` 除了写 `debug_trace`，还调用 `r13::trace_graphic_error()` →
`r10::trace_bus_emit("graphic_error", ...)`。图像解码失败同样 emit。
`trace_history` 里可实证 `"source":"graphic_error"`，D4「各套旁路汇成一条总线」收尾。

## 8. D5：插件元数据与能力协商

`vapor_plugin_meta_t { name, version, deps, capabilities, description }`，`\n` 分隔依赖与能力名：

- `plugin_meta_install` 登记时做**能力协商**：所需能力名必须全部 `capability_query` 命中，
  依赖插件必须已登记，否则返回 `VAPOR_ERR_UNSUPPORTED` 并留 `plugin_meta` trace；
- `vapor_plugin_load` 若发现插件导出 `vapor_plugin_meta()`，自动登记并协商，
  失败则按 id 区间 + 组件 checkpoint 精确回滚后 `dlclose`；
- `plugin_query(name)` / `plugin_meta_list()` 只读回显。

现有两个示例插件没有导出该可选符号，因此自动登记路径由宿主/测试实证。

## 9. C3：真实解码与 OSC8 升格

- 引入 `third_party/stb_image.h`（`STB_IMAGE_IMPLEMENTATION` 只在 `src/r13_abi.cpp` 展开）；
- `image_decode(data,len)` → `stbi_load_from_memory(...,4)`，返回
  `{w,h,channels_in,channels_out:4,pixels,sha,sample_rgba}`，失败走 `graphic_error` 总线；
- `graphic_from_image(id,data,len,w,h)`：解码 → 最近邻重采样 → 每像素 `▀` + 24 位色
  写入 `vapor_draw_cell`（结构化面），并声明 `(row,col)` 脏矩形；**不发编码器字节**；
- `vapor_hyperlink_t` 注册表：id / url / row / col / width / z / epoch / `delete_cb`，
  `hyperlink_create/query/destroy/list/count`，destroy 进本帧 `removed` 集合与帧 diff 联动；
  超链接不再作为行内 `OSC 8;;` 字节序列与文本同生共死。

## 10. R11 §7：commit 五步迁到结构化面

`graphic::commit_frame` 在 `r13::structured_default()`（= 装了 `vapor_draw_t`）时改道
`vapor_commit_structured()`：

- 五步语义保留为结构化阶段 `sync_begin / delete / line_diff / place / sync_end`；
- 行 diff 的 `CSI {i};1H` 被解析成行号与文本，转成 `draw_cell` + `dirty_rect`，
  最后 `vapor_draw_compose()` 派发分层描述；
- **零 ANSI 字节**：装了 IO 后端后 `io.write` 捕获为空（已加实证）；
- `commit_view()` 回显 `commits / last_mode / render_seq / stages`。

未装配结构化后端时才回落 R4 字节路径——这是显式装配选择，不是兼容妥协。

## 11. 验证

```bash
make test            # 701 项旧断言 + 66 项 R13 = 767
make test_ctypes     # 242 项旧 + 33 项 R13 = 275
```

`tests/test_r13_abi.c`（66 项）覆盖：caps 后继与命名能力协商、A4 构造面与 HTML 前端、
A2 帧预算闭环、D2 四级语法降级与 provider 接管、D1 段对齐/`$inject`/vapor_key、
D5 元数据与协商失败、C3 真实 PNG 解码与像素重采样、OSC8 对象生命周期、
D4 graphic_error 总线来源、结构化 commit 零字节、帧文本零污染、清理顺序。

`tests/test_expr_abi_ctypes.py` 的 R13 段从 Python 定义 `MetaDesc` / `HyperDesc`，
实证 PNG 解码、超链接、结构化 commit 与命名能力查询。

## 12. 后续（R14+，非本轮欠账）

- 多套结构化 backend 编码器（ANSI / Sixel / Kitty / GUI）各自实现 `vapor_draw_t`；
- `vapor_key` 接入编译产物缓存；段划分对齐下沉到二进制布局；
- 语法扩展补齐格式规格、步长切片、嵌套推导式；
- `caps` 命名能力的版本化元数据（目前只有名字与布尔可用）。
