# R3 ABI 规范：App 控制面 + 组件渲染器

`include/vapor/expr_abi.h` 的 **R3 修订**补齐了「从别的语言跑起一个完整 Vapor 应用」所需的最后两块：不透明 `vapor_app_t` 控制面，以及可注册的组件渲染器 `vapor_component_desc_t`。
R1 见 `docs/EXPR_ABI.md`，R2 见 `docs/HOST_ABI.md`。

## 1. 修订契约

| 项 | 值 |
|---|---|
| `VAPOR_ABI_VERSION` | **仍为 1** |
| `VAPOR_ABI_REVISION` | **3** |
| `vapor_abi_t.struct_size` | `VAPOR_ABI_SIZE_R3` |
| 新增能力位 | `VAPOR_ABI_CAP_APP (1<<10)`、`VAPOR_ABI_CAP_COMPONENT (1<<11)` |

仍然只做**函数表末尾追加**：R1 字段（到 `plugin_path`）、R2 字段（到 `or_build`）顺序与签名一律未动，
R3 字段排在 `or_build` 之后，以 `app_dispatch_key` 收尾。

```c
#define VAPOR_ABI_SIZE_R1  VAPOR_ABI_FIELD_END(plugin_path)
#define VAPOR_ABI_SIZE_R2  VAPOR_ABI_FIELD_END(or_build)
#define VAPOR_ABI_SIZE_R3  VAPOR_ABI_FIELD_END(app_dispatch_key)
```

`abi->struct_size >= VAPOR_ABI_SIZE_R3` 才可使用 R3 字段；老插件（R1/R2 编译）看到更大的
`struct_size` 与不变的 `abi_version=1`，前部字段照常访问。测试里对此有专门断言。

新增 opaque 句柄：

```c
typedef struct vapor_app_s  vapor_app_t;             /* 应用实例 */
typedef struct vapor_component_ctx_s vapor_component_ctx_t; /* 组件渲染上下文（借用） */
```

## 2. App 控制面

### 2.1 生命周期与渲染

| 函数 | 语义 |
|---|---|
| `app_create(tpl, data_json, width, &out)` | 模板 + 初始 state（JSON dict，可为 NULL）+ 宽度 → 新 `vapor_app_t` |
| `app_create_json(root_json, data_json, width, &out)` | 直接以 **JSON VNode / 节点列表 / 字符串** 作为根，让纯 C 宿主能构造整棵 VDOM |
| `app_free(a)` | 释放句柄（`shared_ptr<App>` 随之析构） |
| `app_render(a, buf, cap)` | 执行一帧，返回 UTF-8 帧文本所需字节数（含 NUL） |
| `app_set(a, name, value, buf, cap)` | `App::set`，返回新帧文本 |
| `app_dispatch(a, event, target, args_json, buf, cap)` | 事件分派，结果 JSON 化 |
| `app_dispatch_key(a, name, args_json, buf, cap)` | 键盘事件分派（`on_key` 绑定的表达式），结果 JSON 化 |
| `app_frame_tick(a, now, buf, cap)` | 走帧钩子 / effects，返回帧文本；`now=0` 时用 R2 的 `vapor_io_t.now` |
| `app_mount(a, clear, buf, cap)` | `App::mount`，返回帧文本；输出走 R2 IO 后端 |
| `app_unmount(a)` / `app_close(a)` | 生命周期 |

`app_create` 与 `app_create_json` 都返回**新句柄**，调用者必须 `app_free`；所有 `vapor_app_t*`
参数都是借用。`buf=NULL` 或 `cap=0` 是合法的"查询长度"用法。

### 2.2 状态 / 注入 / 诊断

| 函数 | 语义 |
|---|---|
| `app_json(a, what, buf, cap)` | 统一诊断入口，返回 JSON 文本 |
| `app_eval(a, expr, &out)` | 用该 App 的 state ctx（`install_builtins` 后）求值，返回新句柄 |
| `app_inject_json(a, json)` | `App::inject_data` |
| `app_provide(a, name, value)` | `App::provide` |
| `app_on_key(a, name, expr)` | 绑定按键名到模板表达式，`app_dispatch_key` 触发时求值 |

`app_json` 的 `what` 取值：`snapshot`、`frame_stats`、`vapor_info`、`vapor_stats`、
`or_info`、`size`、`diff`、`patch`、`replay`、`frames`、`debug_trace`、
`termux_info`、`mouse_caps`。未知名字返回 `{"error":"unknown view: ..."}` 并写 `last_error`，
不中断渲染。用「一个字符串分派」而非 13 个独立符号，避免把 App 的 40+ 方法逐个冻进 ABI。

### 2.3 与 R2 的组合

`app_mount` 的输出、`app_frame_tick` 的缺省时钟、模板表达式里的宿主服务，
全部沿用 R2 的 `vapor_io_t` / `vapor_host_t`。
**推荐顺序**：`io_install` → `host_install` → `component_register` → `app_create*` →
渲染循环 → `app_free` → `component_unregister` → `host_clear` → `io_clear`。

## 3. 组件渲染器 ABI

### 3.1 描述符与回调

```c
typedef vapor_status_t (*vapor_component_render_fn)(
    void* user, vapor_component_ctx_t* ctx, vapor_value_t** out);

typedef struct vapor_component_desc {
    uint32_t struct_size, abi_version;
    const char* name;                  /* tag 名 */
    vapor_component_render_fn render; /* 必填 */
    void* user;
    vapor_destroy_fn_t destroy;
    const char* doc;
} vapor_component_desc_t;
```

- `ctx` 是**借用句柄，只在 render 回调期间有效**，不得跨回调保存、不得释放。
- `*out` 写一个新句柄交回引擎，可以是字符串值（按 `\n` 拆行）或字符串列表值；
  引擎沿用 `RenderContext::lines` 归一化，与 C++ `ComponentRenderer` 完全同路径。
- 回调返回非 OK / 无 out → 渲染成 `<ComponentError: tag>`，不中断整帧
  （与 `<ExtError: ...>` / `<HostError: ...>` 同一策略）。
- 同名重复注册覆盖旧项（覆盖前调 `destroy`），`user` 由 `shared_ptr<void>` 保活。

注册管理：`component_register`、`component_unregister`、`component_count`、
`component_name_at`（字典序）、`component_info(name)`（空名返回全表 JSON）。
`component_count` 只统计 **ABI 注册项**，不含 22 个内置组件。

### 3.2 ctx 访问器（9 个）

按上一轮设计只暴露最小集合，其余让宿主用 `vapor_value_*` 自己拼行：

| 函数 | 对应 `RenderContext` |
|---|---|
| `ctx_eval(c, expr, &out)` | `eval()`（在 app state ctx 中求值） |
| `ctx_interp(c, text, buf, cap)` | `interp()`（`{{ }}` 模板插值） |
| `ctx_prop(c, name, &out)` | `p` 中的属性 |
| `ctx_child(c, index, &out)` | `child(i)`，返回字符串列表值 |
| `ctx_width(c)` | `width` |
| `ctx_region(c, out[4])` | `region()` |
| `ctx_tag` / `ctx_text` / `ctx_color` | `tag` / `text` / `color` |

字符串类返回所需字节数（含 NUL），句柄类返回新句柄归调用者。

### 3.3 渲染管线接入与优先级

组件登记进 `register_component()`（与 C++ 组件共用注册表），因此 VDOM 的
`<tag>` 路径、`.or` 的组件/Reuse 降级路径都走同一分派。

`vnode.cpp` 的 `render_node` 原本先硬编码一批 tag 分支（`text`/`button`/`badge`/`box`…），
最后才 `has_component(tag)`。R3 在硬编码分支**之前**插入
`appabi::is_abi_component(tag)` 判定：C ABI 注册的组件优先级最高，可以覆盖内置 tag 的渲染；
未注册时原有分派一字未改。这个判定放在 `p`/`kids`/`t`/`cc` 都算好之后，
因此 `RenderContext` 字段与 C++ 路径完全一致。

### 3.4 插件联动

`vapor_plugin_load()` 在调 init 前取 `appabi::component_checkpoint()`；
`init` 失败或 `vapor_plugin_unload()` 时按 `[begin, ∞)` 精确回滚组件注册并调 `destroy`。
`examples/plugin/vapor_component_plugin.c` 演示只用函数表注册一个 `plugtag` 组件，
`tests/test_app_abi.c` 验证加载→渲染→卸载后注册表回到 0。

## 4. 完整闭环示例

**纯 C 宿主**：`examples/app_host.c` —— 注入 IO 后端（捕获 58 字节输出/2 次 flush）、
注册 `greet_tag`、用 JSON VNode 根创建 App、跑
`render → set → dispatch → frame_tick → mount → snapshot → app_eval → unmount`，
输出如：

```
frame 1      : APP:[greet_tag] count=1 w=60
after set    : APP:[greet_tag] count=9 w=60
snapshot     : {..."state":{"n":9}...}
app_eval     : 27
io captured  : 58 bytes, 2 flushes
```

```bash
gcc -std=c99 -Iinclude examples/app_host.c -Lbuild -lvapor \
    -Wl,-rpath,'$ORIGIN' -o build/app_host_manual && build/app_host_manual
```

**Python ctypes**：`tests/test_expr_abi_ctypes.py` 末尾用 ctypes 定义
`vapor_component_desc_t` 与 `vapor_io_t`，注册 `py_tag` 组件并调用
`app_create` / `app_render` / `app_set` / `app_dispatch` / `app_frame_tick` /
`app_json` / `app_eval` / `app_create_json`，实证
`"PY:[py_tag] n=5 w=40"` —— **从 Python 驱动了一帧含自定义组件的 Vapor 应用**。

**纯 C 一致性测试**：`tests/test_app_abi.c`（49 项断言），可用插件 `.so` 路径作参数启用插件回滚段。

## 5. 所有权、错误与线程

- 返回/写出的句柄归调用者（`app_create*`、`app_eval`、`ctx_eval`、`ctx_prop`、
  `ctx_child`、组件回调的 `*out`）；参数一律借用；`ctx` 仅在回调期间有效。
- C++ 异常不跨边界，统一 `vapor_status_t` + 线程局部 `last_error`。
- 组件注册表与 ctx 访问器由互斥锁/快照保护；`user` 用 `shared_ptr<void>` 保活，
  `destroy` 在最后一个引用释放时调用，卸载与在途回调并发不会悬垂。
- v1 仍建议**单线程、无重入**使用 App 控制面；`vapor_app_t` 不提供跨线程同步语义。

## 6. 已知边界

1. `vapor_app_t` 是 `shared_ptr<App>` 的包装，未提供 `create_app` 的全部构造参数
   （title、use_vapor、props spec、setup/computed/methods、生命周期钩子注册）。
   需要这些能力时仍走 C++ 门面或 `vapor_configure` 注入宿主对象。
2. `app_on_key` 只能绑定"按键名 → 表达式"，不能绑定任意 C 回调；
   更细的事件面可用 R1 的 `ext_register_function` + 表达式调用宿主函数。
3. `app_create_json` 接受的是**引擎 VNode 的 JSON 表示**（`__vnode__`/`tag`/`props`/
   `children`/`text`/`on`/`key`），不是 HTML；JSON 里的 callable 无法表达，
   事件请用 `@event` 属性或 R1 扩展函数。
4. `app_json` 的视图集合固定 13 个；新增视图只需引擎侧加分支，不改 ABI 符号。
5. 组件名不要与 `vnode.cpp` 硬编码 tag 混淆：注册后**优先**于硬编码分支，
   这正是覆盖内置 tag 的方式；未注册时保持旧行为。
