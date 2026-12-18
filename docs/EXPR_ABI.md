# 模板表达式扩展 ABI 规范（v1 / R1）

> **R2 / R3 已发布**：IO/终端后端表、宿主服务表与数据面（R2，见 `docs/HOST_ABI.md`）、
> App 控制面与组件渲染器（R3，见 `docs/APP_ABI.md`）作为「函数表末尾追加」落在
> 同一个 `expr_abi.h` 里。本文描述 R1 基线，其字段顺序、签名与枚举数值在 R2/R3
> 中完全未变。

`include/vapor/expr_abi.h` 是 Vapor 模板表达式求值器（`{{ expr }}` / `v-if` / `v-for` /
`@click` 等）的**稳定 C 应用二进制接口**。它把小型 Python 子集解释器从"封闭内建集合"
变成可插拔能力：宿主或第三方插件注册的函数、常量、属性钩子，会自动出现在所有模板
表达式、Vapor 编译指令、`.or` 预编译 IR 的求值上下文里。

## 1. 设计目标

| 目标 | 做法 |
|---|---|
| 语言无关 | 纯 C99 头文件，只有 `<stddef.h>` / `<stdint.h>`；无 STL、无异常、无 C++ 类型 |
| 零链接依赖 | `dlopen` 插件不需要链接引擎，只接收一张函数表 `vapor_abi_t` |
| 二进制稳定 | opaque 句柄 + size/version/magic 前缀描述符 + 只追加的函数表 |
| 渲染友好 | 扩展异常被渲染成 `<ExtError: ...>` 字符串，不中断整帧（与 `_eval` 一致） |
| 静态分析一致 | 扩展名自动进入 `builtin_names()`，不会被 `expr_deps` 误判为 state 依赖 |
| 可回滚 | 插件 `init` 失败或 `unload` 时，按注册 id 区间精确注销，并调用 `destroy` |

## 2. 版本与兼容契约

```c
#define VAPOR_ABI_VERSION_MAJOR 1
#define VAPOR_ABI_VERSION_MINOR 0
#define VAPOR_ABI_VERSION       1u
#define VAPOR_ABI_MAGIC         0x56504142u   /* "VPAB" */
```

- **v1 冻结内容**：所有枚举数值、`vapor_fn_desc_t` / `vapor_attr_desc_t` 布局、
  `vapor_abi_t` 已有字段顺序、所有导出符号签名。
- **后续版本**（v2+）：只能在 `vapor_abi_t` **末尾追加**函数指针；不得重排、删除、
  改签名。`struct_size` 让插件与引擎互相探测对方版本：
  - 引擎看到 `desc.struct_size < sizeof(vapor_fn_desc_t)` → `VAPOR_ERR_BAD_VERSION`；
  - 插件看到 `abi->struct_size < sizeof(vapor_abi_t)` → 拒绝加载；
  - 高版本引擎传给低版本插件时，插件只访问自己编译时的字段，天然向前兼容。
- `VAPOR_ABI_REVISION` 表示函数表修订号（R1=1、R2=2、R3=3）；`abi_version` 主版本不变，
  靠 `VAPOR_ABI_SIZE_R1` / `_R2` / `_R3` 与 `abi->struct_size` 判断可用字段。
- `vapor_abi_capabilities()` 返回能力位；插件应先检查再调用对应函数。
  R2 增加了 `VAPOR_ABI_CAP_IO` / `_HOST` / `_DATA`，R3 增加 `_APP` / `_COMPONENT`。
- `VAPOR_API` / `VAPOR_CALL` 可由构建系统覆盖（Windows 下默认 `__declspec` / `__cdecl`）。
- 定义 `VAPOR_NO_DLOPEN` 可编译出无插件能力的精简版：
  `vapor_plugin_load()` 返回 `VAPOR_ERR_UNSUPPORTED`，`VAPOR_ABI_CAP_PLUGIN` 不置位。

## 3. 类型与所有权

### 3.1 句柄

```c
typedef struct vapor_value_s  vapor_value_t;   /* 动态值 */
typedef struct vapor_ctx_s    vapor_ctx_t;     /* 名字 -> 值 上下文 */
typedef struct vapor_plugin_s vapor_plugin_t;  /* 已加载插件 */
```

三者都是**不完整类型**，只有 C++ 实现侧知道布局（内部就是 `vapor::Value` /
`vapor::Ctx` 的包装）。C 侧只能通过函数表访问。

### 3.2 所有权规则（必须遵守）

> **返回 / 写出的句柄归调用者；参数中的句柄一律借用。**

| 场景 | 规则 |
|---|---|
| `value_*` 工厂、`value_clone`、`value_at`、`value_dict_get`、`ctx_get`、`expr_eval` 的 `*out`、`ctx_new*` | 返回**新句柄**，调用者必须 `value_release` / `ctx_free` |
| `value_call` 的 `*out`、`vapor_ext_fn_t` 的 `*out`、`vapor_ext_attr_fn_t` 的 `*out` | 回调写**新句柄**，所有权交给引擎 |
| 所有 `*args`、`self`、`fn`、`v`、`x` 参数 | **借用**，被调用方不得释放 |
| `ext_doc()` / `plugin_path()` / `build_id()` / `status_message()` 返回的 `const char*` | **借用**，生命周期由引擎静态存储或插件对象决定 |

`ctx_set` 与 `ext_register_constant` **复制**值，不接管传入句柄。

### 3.3 值类型

`vapor_type_t` 与内部 `Value::K` 一一对应，数值冻结：
`NONE=0, BOOL=1, INT=2, REAL=3, STR=4, LIST=5, DICT=6, CALLABLE=7`。
新增类型只能追加到末尾。

字符串用 UTF-8 `std::string`，**可含 NUL**：`value_strn(s, n)` 构造，
`value_str_size()` 取字节数，`value_str_copy()` 返回所需字节数（含结尾 NUL）并尽力拷贝。

## 4. 错误模型

`vapor_status_t` 为固定枚举（0=OK，1..12 见头文件）。要点：

- `VAPOR_ERR_BUFFER_TOO_SMALL` 语义由「返回所需字节数」表达：字符串类 API
  （`value_str_copy` / `value_stringify` / `expr_deps` / `ext_name_at`）返回 `need`，
  调用者比较 `need` 与 `cap` 决定是直接使用还是重新分配重试；`buf == NULL` 或
  `cap == 0` 是合法的"查询长度"用法。
- `vapor_last_error(char* buf, size_t cap)` 返回**线程局部**最近一次内部异常的说明，
  同样返回所需字节数。C++ 异常不会跨越 ABI 边界：全部由 `safe()` 捕获并转成状态码。
- 求值时扩展回调失败会渲染成 `<ExtError: 名字 failed: 状态说明 (详情)>`；
  arity 不符渲染成 `<ExtError: 名字 expects N..M args>`。这与 Python 版
  `_eval` 把异常吞成 `<TypeError: ...>` 的渲染友好策略一致。

## 5. 函数表 `vapor_abi_t`

`vapor_abi_table()` 返回填满的静态表；`vapor_plugin_load()` 把它传给插件。
直接链接的宿主也可直接调用同名的 `VAPOR_API` 导出符号（签名一一对应）。

| 分组 | 函数 |
|---|---|
| 版本/诊断 | `version` `capabilities` `build_id` `status_message` `last_error` |
| 值构造 | `value_none` `value_bool` `value_int` `value_real` `value_str` `value_strn` `value_list` `value_dict` `value_clone` |
| 值访问 | `value_release` `value_type` `value_get_bool` `value_get_int` `value_get_real` `value_str_size` `value_str_copy` `value_len` `value_at` `value_dict_get` `value_stringify` |
| 值修改/调用 | `value_list_append` `value_dict_set` `value_call` |
| 上下文 | `ctx_new` `ctx_new_default` `ctx_free` `ctx_set` `ctx_get` `ctx_has` `ctx_del` `ctx_count` |
| 求值/分析 | `expr_eval` `expr_deps` |
| 扩展注册 | `ext_register_function` `ext_register_constant` `ext_register_attr` `ext_unregister` `ext_clear` `ext_count` `ext_name_at` `ext_doc` |
| 插件 | `plugin_load` `plugin_unload` `plugin_path` |

`ctx_new_default()` = `install_builtins()` + 全部已注册扩展；等价于
`State::ctx()` 的求值上下文。`expr_deps()` 输出以 `\n` 分隔的依赖名，
对齐 Python `_vapor_deps` 的 frozenset 语义（空集返回 `*`）。

## 6. 扩展注册

### 6.1 自定义函数

```c
typedef vapor_status_t (VAPOR_CALL *vapor_ext_fn_t)(
    void* user, const vapor_value_t* const* args, size_t argc, vapor_value_t** out);

typedef struct vapor_fn_desc {
    uint32_t struct_size; uint32_t abi_version;
    const char* name;          /* [A-Za-z_][A-Za-z0-9_]*，也支持 UTF-8 标识符 */
    vapor_ext_fn_t fn;
    void* user; vapor_destroy_fn_t destroy;
    int32_t min_args, max_args;  /* max_args = -1 表示不限 */
    const char* doc;
} vapor_fn_desc_t;
```

- `name` 不得与 Python 关键字冲突；同名重复注册**覆盖**旧项（与 dict 语义一致），
  覆盖前调用旧的 `destroy`。
- `install_builtins` 末尾才注入扩展，因此扩展可以覆盖内建名。
- 扩展名自动进入 `builtin_names()`，`expr_deps` / Vapor 块 deps 不会把它当 state 依赖。

### 6.2 自定义常量

`ext_register_constant(name, value)` 复制值进注册表；新建 default ctx 时以普通
名字注入，可被表达式直接引用。

### 6.3 属性/方法钩子

```c
typedef vapor_status_t (VAPOR_CALL *vapor_ext_attr_fn_t)(
    void* user, const vapor_value_t* self, const char* name, vapor_value_t** out);
```

`vapor_attr_desc_t.type` 限定作用类型（`VAPOR_TYPE_NONE` = 全类型）。
`attr_of()` 优先调用钩子；钩子返回 `VAPOR_ERR_NOT_FOUND` 表示未命中，
继续走内建属性规则（dict 键、字符串/列表/字典方法、`length`/`size`）。
因此 `'hi'.upper()` 等内建行为不受影响。

> `vapor_ext_fn_t` / `vapor_ext_attr_fn_t` 的 `*out` 可以返回一个 `CALLABLE` 值吗？
> v1 的 C 侧没有构造 callable 的工厂；如需"方法"，让 `*out` 返回计算结果，
> 或用 `vapor_value_call()` 调用从 ctx 取出的 callable。

## 7. 插件生命周期

```c
VAPOR_API vapor_status_t VAPOR_CALL vapor_plugin_init(
    const vapor_abi_t* abi, uint32_t abi_version, void** out_user);
VAPOR_API void VAPOR_CALL vapor_plugin_fini(void* user);  /* 可选 */
```

1. `vapor_plugin_load(path)`：`dlopen(RTLD_NOW|RTLD_LOCAL)` → `dlsym("vapor_plugin_init")`
   → 记录当前注册 id 上界 `begin` → 调 `init(vapor_abi_table(), 1, &user)` → 记录 `end`。
2. 插件在 `init` 里用 `abi->ext_register_*` 注册任意数量的扩展；`*out_user` 可回传
   私有状态给 `fini`。
3. `init` 返回非 OK：注销 `[begin, end)` 区间所有注册（含 `destroy`），`dlclose`，
   返回 `VAPOR_ERR_PLUGIN` 并写入 `last_error`。
4. `vapor_plugin_unload(p)`：注销 `[begin, end)` 的扩展与属性钩子 → 调用 `fini(user)`
   → `dlclose` → 释放插件对象。之后新建的 `ctx_new_default()` 不再含该插件的名字。
5. 函数/常量/属性共用同一个单调 id 空间，回滚精确且不误伤其他插件或宿主注册。

`init` 中应校验 `abi->abi_version`、`abi->magic`、`abi->struct_size`，
见 `examples/plugin/vapor_demo_plugin.c`。

## 8. 与求值引擎的集成点（内部）

| 位置 | 接入 |
|---|---|
| `install_builtins(Ctx&)` 末尾 | `ext::install(ctx)`：把注册表项转成 `VFn` 或常量注入 |
| `builtin_names()` | 静态内建集 + `ext::names()`，供 `expr_deps` 排除 |
| `expr_deps()` | 跳过 `.` 后的属性名 token（对齐 Python AST 的 `Attribute` 语义） |
| `attr_of()` | 先 `ext::attr()`，命中即返回；否则走内建 |
| `State::ctx()` / `VaporRuntime` / 组件 `RenderContext::eval()` | 全部经由 `install_builtins` / `eval()`，因此自动获得扩展 |

`.or` IR 运行期同样通过 `State::ctx()` 求值，所以插件扩展对
`{{ }}` 插值、`v-if`、`v-for`、`:bind`、`@event` 一律生效。

## 9. 线程安全

- 全局扩展注册表与属性表由 `std::mutex` 保护；`last_error` 是 `thread_local`。
- 求值上下文本身不共享；`ext_clear` / `plugin_unload` 与正在进行的求值并发时，
  已创建的 `Ctx` 仍持有注册时刻的 `VFn` 副本（值语义），不会出现悬垂函数指针。
- `user` 数据的生命周期由 `destroy` / `fini` 负责；并发注销与回调之间的同步由宿主保证。

## 10. 三种接入示例

### 10.1 C 插件（推荐）

```c
#include "vapor/expr_abi.h"
static const vapor_abi_t* A;
static vapor_status_t VAPOR_CALL twice(void* u, const vapor_value_t* const* args,
                                      size_t argc, vapor_value_t** out) {
    (void)u;
    *out = A->value_int(A->value_get_int(args[0]) * 2);
    return VAPOR_OK;
}
VAPOR_API vapor_status_t VAPOR_CALL vapor_plugin_init(const vapor_abi_t* abi,
                                                     uint32_t v, void** user) {
    if (!abi || abi->abi_version != VAPOR_ABI_VERSION || abi->magic != VAPOR_ABI_MAGIC)
        return VAPOR_ERR_BAD_VERSION;
    A = abi;
    vapor_fn_desc_t d; memset(&d, 0, sizeof d);   /* 需 #include <string.h> */
    d.struct_size = sizeof d; d.abi_version = VAPOR_ABI_VERSION;
    d.name = "twice"; d.fn = &twice; d.min_args = 1; d.max_args = 1;
    return abi->ext_register_function(&d);
}
```

```bash
gcc -std=c99 -shared -fPIC -Iinclude -o twice.so twice.c
build/test_expr_abi ./twice.so    # 或直接 vapor_plugin_load("./twice.so", &p)
```

完整可运行示例见 `examples/plugin/vapor_demo_plugin.c`（含变参、容器返回、
错误传播、属性钩子、常量、`fini`）。

### 10.2 C++ 宿主（`expr_ext.hpp` 薄封装）

```cpp
#include "vapor/vapor.hpp"
using namespace vapor;
ext::register_function("triple", [](std::vector<Value> a) {
    return Value(a.empty() ? 0 : a[0].integer() * 3);
}, 1, 1, "triple(x) -> 3*x");
ext::register_constant("K", Value(9));
ext::Context ctx;                      // = ctx_new_default()
Value v = ext::evaluate("triple(K)", ctx.get());   // 27
Value h = ext::to_handle(v);           // RAII 句柄
```

### 10.3 Python ctypes（先把引擎构建成共享库）

R12 起共享库是默认主产物：只编译一套 `-fPIC` 对象，同时供
`build/libvapor.so`（导出全部 `vapor_*` C ABI 符号，`soname=libvapor.so.1`）
与可选 `build/libvapor.a` 复用。`make` 即生成，`make shared` 是同一目标的别名：

```bash
make             # -> build/libvapor.so（+ libvapor.so.1 / libvapor.a）
```

```python
import ctypes
lib = ctypes.CDLL("./build/libvapor.so")
lib.vapor_abi_version.restype = ctypes.c_uint32
assert lib.vapor_abi_version() == 1
lib.vapor_value_int.restype = ctypes.c_void_p
lib.vapor_value_int.argtypes = [ctypes.c_int64]
h = lib.vapor_value_int(42)
lib.vapor_value_get_int.restype = ctypes.c_int64
lib.vapor_value_get_int.argtypes = [ctypes.c_void_p]
assert lib.vapor_value_get_int(h) == 42
lib.vapor_value_release.argtypes = [ctypes.c_void_p]
lib.vapor_value_release(h)
```

仓库内 `tests/test_expr_abi_ctypes.py` 是完整可运行的实证（13 项断言，含从 Python
注册 C ABI 扩展函数、常量、错误渲染与依赖分析），`make test_ctypes` 一键执行。

## 11. 已知边界

1. 描述符的 `struct_size` 采用「不小于 `sizeof`」判定，允许未来追加字段；
   但插件不得假设引擎会读取自己追加的字段。
2. `expr_deps` 基于词法而非 AST：已修正属性名误判，但仍是保守集合
   （解析不出/空集合返回 `*`），与 Python `_vapor_deps` 的 `ast.walk` 语义等价而非逐字相同。
3. v1 不提供「自定义 callable 值」的 C 侧工厂，也不暴露 `Value` 的引用计数语义；
   句柄是值语义的深/浅拷贝混合（容器 `shared_ptr`），修改容器请用
   `value_list_append` / `value_dict_set`，不要假设别名传播。
4. `vapor_plugin_init` / `fini` 的符号名固定；同名符号在多个插件里通过
   `RTLD_LOCAL` 隔离。
5. 能力位 `VAPOR_ABI_CAP_JSON` 在 R1 只是声明，R2 才提供 `value_from_json` /
   `value_to_json` / `value_encode` / `value_decode` / `or_verify` / `or_build` 等
   入口（见 `docs/HOST_ABI.md`）。
