# R2 ABI 规范：IO / 宿主服务 / 数据面

> **R3 已发布**：App 控制面与组件渲染器作为函数表末尾追加落在同一个 `expr_abi.h`，
> 规范见 `docs/APP_ABI.md`。R2 字段顺序与签名在 R3 中完全未变。

`include/vapor/expr_abi.h` 的 **R2 修订**在表达式扩展 ABI（R1）之上补齐了三块：
可注入的 IO/终端后端表 `vapor_io_t`、宿主服务表 `vapor_host_t`，以及数据面编解码入口。
完整定义与所有导出符号都在同一个纯 C 头文件里；`docs/EXPR_ABI.md` 描述 R1。

## 1. 修订契约（重要）

| 项 | 值 |
|---|---|
| `VAPOR_ABI_VERSION` | **仍为 1**（主版本不变） |
| `VAPOR_ABI_REVISION` | **3**（R2 本身是修订 2） |
| `VAPOR_ABI_MAGIC` | `0x56504142`（不变） |
| `vapor_abi_t.struct_size` | `sizeof(vapor_abi_t)` = `VAPOR_ABI_SIZE_R2` |

R1 承诺过「`vapor_abi_t` 只能在末尾追加字段」，R2 就是第一次追加：
所有 R2 字段排在 `plugin_path` 之后，**已有字段顺序、签名、枚举数值一个都没动**。
因此：

- 老插件（用 R1 头编译）看到 `abi->struct_size` 变大、`abi->abi_version` 仍是 1，
  `abi->abi_version != VAPOR_ABI_VERSION` 检查照常通过，前部字段照常访问；
- 新插件用 `abi->struct_size >= VAPOR_ABI_SIZE_R2` 判断 R2 是否可用
  （R3 用 `VAPOR_ABI_SIZE_R3`）；
- 老引擎（R1）传给新插件时 `struct_size` 较小，新插件应先检查再访问 R2 字段。

```c
#define VAPOR_ABI_FIELD_END(f) (offsetof(vapor_abi_t, f) + sizeof(((vapor_abi_t*)0)->f))
#define VAPOR_ABI_SIZE_R1      VAPOR_ABI_FIELD_END(plugin_path)   /* 408 on x86-64 */
#define VAPOR_ABI_SIZE_R2      VAPOR_ABI_FIELD_END(or_build)       /* 536 on x86-64 */
```

新增能力位：`VAPOR_ABI_CAP_IO (1<<7)`、`VAPOR_ABI_CAP_HOST (1<<8)`、
`VAPOR_ABI_CAP_DATA (1<<9)`。`vapor_abi_capabilities()` 在完整构建下返回这些位的或。

> 构建提示：Makefile 已启用 `-MMD -MP` 生成头文件依赖。ABI 头是稳定契约，
> 漏掉头依赖会拿到旧的 `struct_size`（曾出现过 528 vs 536 的不一致）。

## 2. IO / 终端后端表 `vapor_io_t`

### 2.1 字段

| 字段 | 签名 | 引擎接入点 | 未安装 / 回调为空时 |
|---|---|---|---|
| `write` | `(user, bytes, n) -> status` | `tty_out()` 全部输出 | `fwrite(stdout)` |
| `flush` | `(user) -> status` | `tty_out()` 写完 | `fflush(stdout)` |
| `read_key` | `(user, buf, cap, timeout) -> 字节数` | `TTY::read_key()` | POSIX `termios` + `select` |
| `dimensions` | `(user, int32* w, int32* h) -> status` | `probe()`（被 `dimensions`/`size`/`width`/`height`/`paint_frame` 调用） | `ioctl(TIOCGWINSZ)` → `COLUMNS/LINES` → `80x24` |
| `is_tty` | `(user) -> int32` | `TTY()` 构造、`io_install` 时同步 | `isatty(STDOUT_FILENO)` |
| `now` | `(user) -> double` 单调秒 | `App::frame_tick(0)` 的 `now` 缺省、帧回调的 `now` 字段 | 0 |
| `user` | `void*` | 回调透传 | — |
| `destroy` | `(user) -> void` | 覆盖安装 / `io_clear` 时调用一次 | — |

`read_key` 写入的字节**可含 NUL**，返回实际长度；`0` 表示后端已处理但无输入。
引擎仍对返回结果做鼠标序列归一化（`\033[<` / `\033[M` → `MouseEvent.key`）。
`write` 也必须接受任意字节（含 ANSI CSI / OSC 控制符与 NUL）。

### 2.2 安装与生命周期

```c
vapor_io_t io = {0};
io.struct_size = sizeof(vapor_io_t);
io.abi_version = VAPOR_ABI_VERSION;
io.write = &my_write;  /* ... */
io.user = &my_state;
io.destroy = &my_destroy;
vapor_io_install(&io);       /* 引擎 clone 整张表，调用者不必长期持有 */
...
vapor_io_clear();            /* 恢复 POSIX 兜底 */
```

- 校验：`struct_size >= sizeof(vapor_io_t)`、`abi_version == 1`；失败返回
  `VAPOR_ERR_BAD_VERSION` / `VAPOR_ERR_INVALID_ARG`。
- 引擎用 `std::shared_ptr<void>` 持有 `user`，deleter 调 `destroy`；
  **覆盖安装时旧 `user` 在最后一次快照释放后才析构**，不会让正在执行的回调悬垂。
- 回调执行前先取表快照再解互斥锁，回调里可以重新进入任意 `vapor_*` API。
- `io_install` 会同步全局 `TTY` 对象的 `live`/`color` 并清帧缓冲有效性
  （`TTY` 构造早于宿主安装）；`io_clear` 按 `isatty` 恢复。
- `write` 返回非 OK 时引擎记 `last_error` 并**回落 stdout**，不中断渲染帧。

### 2.3 为什么值得做

除了把引擎嵌进 GUI / Web 终端 / 测试框架 / 远程终端，它还让帧差异重绘、
超时键盘、SIGWINCH 时序、`ms_saved` 这类原本依赖真实终端与真实时钟的行为
变成**确定性可测**的（见 `tests/test_core.cpp` 的 R2 段）。

## 3. 宿主服务表 `vapor_host_t`

### 3.1 设计：一个分派回调，不冻 20+ 个方法

Python 版 `_bindings.py` 的语义就是「宿主注入对象字典」（`B` 里一堆 dict of callable）。
逐个把方法冻进 C ABI 会让接口臃肿且无法演进，所以 R2 只暴露：

```c
typedef vapor_status_t (*vapor_host_call_fn)(
    void* user, const char* group, const char* method,
    const vapor_value_t* const* args, size_t argc, vapor_value_t** out);
typedef int32_t        (*vapor_host_probe_fn)(void* user, const char* group);

typedef struct vapor_host {
    uint32_t struct_size, abi_version;
    vapor_host_call_fn  call;    /* 必填 */
    vapor_host_probe_fn probe;   /* 可选 */
    void* user;
    vapor_destroy_fn_t destroy;
} vapor_host_t;
```

`group` / `method` 沿用现有注入面（`vfs`、`pkg`、`mpx`、`debug`、`host`、`cfg`、
`terminal`、`fs` …），方法名沿用 `bindings.B` 里已有 dict 的键（`vfs.read`、
`pkg.list`、`mpx.fire`、`debug.log` …）。`args` 是借用句柄数组，
`*out` 写一个新句柄交回引擎。

### 3.2 回落语义

1. `probe` 返回 0（或未提供 `probe` 时 `call` 返回 `VAPOR_ERR_NOT_FOUND`）→
   该 group / method **回落到引擎的中性实现**（内存 VFS、包注册表、事件钩子、调试日志）。
2. `host::api()` 现在返回 `bindings().B` 全量，`install_builtins` 再把每个
   `callable` 包一层「先问宿主表，未命中调原 VFn」。所以 `configure()` 注入的
   自定义对象也会进入表达式上下文。
3. `call` 返回其他错误码 → 已由宿主接管，渲染成
   `<HostError: group.method>`，**不回落、不中断整帧**（与 `<ExtError: ...>` 同策略）。
4. `host_install` / `host_clear` 会触发 `host::api()` 重建包装；已存在的 `Ctx`
   持有的是包装后的 `VFn` 副本，卸载后再调用会自然回落到原 VFn，无悬垂。

`probe` 存在的意义是让 `vapor_host_groups()` 能报告宿主实际提供的组，
并避免把中性实现的每个方法都问一遍宿主。

### 3.3 接入效果

安装后，所有经由 `install_builtins` 的求值路径自动获得宿主服务：
`{{ vfs['read']('/x') }}`、`v-if`、`v-for`、`:bind`、`@event`、Vapor 编译指令、
`.or` IR 的运行期插值。见 `tests/test_host_abi.c` 与 `examples/host_backend.c`。

## 4. 数据面

### 4.1 格式枚举

| `vapor_data_format_t` | 值 | encode | decode |
|---|---|---|---|
| `VAPOR_DATA_JSON` | 0 | `json_dumps` 紧凑 | `json_loads` |
| `VAPOR_DATA_CBOR` | 1 | `cbor_encode` | `cbor_decode` |
| `VAPOR_DATA_MSGPACK` | 2 | `msgpack_encode` | `msgpack_decode` |
| `VAPOR_DATA_UBJSON` | 3 | `ubjson_encode` | `ubjson_decode` |
| `VAPOR_DATA_BASE64` | 4 | 字符串值 → base64 文本 | base64 文本 → 字符串值 |
| `VAPOR_DATA_REPR` | 5 | Python `repr()` 形式文本 | 不支持（`VAPOR_ERR_UNSUPPORTED`） |

### 4.2 函数

| 函数 | 语义 |
|---|---|
| `vapor_value_from_json(text, &out)` | JSON 文本 → 新句柄 |
| `vapor_value_to_json(v, pretty, buf, cap)` | 返回所需字节数（含 NUL），`buf=NULL` 可查询长度 |
| `vapor_value_encode(v, fmt, buf, cap, &needed)` | 二进制/文本编码；`cap < needed` 或 `buf=NULL` 返回 `VAPOR_ERR_BUFFER_TOO_SMALL`，`needed` 恒填所需字节数 |
| `vapor_value_decode(fmt, bytes, n, &out)` | 解码；**必须带 `n`**，负载可含 NUL |
| `vapor_sha256_hex(data, n, out[65])` | SHA-256 十六进制（64 字符 + NUL） |
| `vapor_or_verify(src, n, buf, cap)` | `.or` 校验结果 JSON 化，返回 needed |
| `vapor_or_build(tpl, buf, cap)` | 模板 → `.or` JSON IR 文本（不落盘），返回 needed |
| `vapor_configure(json)` | 等价 `host::configure_json`，注入 `bindings.B` |
| `vapor_get_json(name, buf, cap)` | 读 `bindings.B` 的键并 JSON 化，返回 needed |

`value_encode`/`value_decode` 用统一入口收口所有格式，避免为每种格式冻一个符号；
字符串类 API 统一「返回所需字节数」风格（与 R1 的 `value_stringify`、`expr_deps` 一致），
二进制类 API 用 `status + needed` 风格。

`VAPOR_ABI_CAP_JSON` 在 R1 里只是能力位声明，R2 才真正提供入口；
`or_build` + `or_verify` 让纯 C / ctypes 宿主也能完成「模板 → `.or` → 校验」闭环。

## 5. 所有权与错误（与 R1 一致）

- **返回/写出的句柄归调用者**（`vapor_value_from_json`、`value_decode`、`ctx_get`、
  `expr_eval` 的 `*out`、回调的 `*out`）；**参数一律借用**。
- `io_install` / `host_install` **clone** 描述表；`user` 的生命周期由 `destroy` 负责，
  引擎用 `shared_ptr<void>` 保活到最后一个快照释放。
- `vapor_last_error()` 是线程局部；C++ 异常不跨边界，统一转状态码。
- 全局 io/host 表由互斥锁保护，取快照后解锁再回调。

## 6. 接入示例

**纯 C 宿主**：`examples/host_backend.c`（安装 io + host 表、表达式求值走宿主 VFS、
回落路径演示、`.or` 数据面闭环），编译：

```bash
gcc -std=c99 -Iinclude examples/host_backend.c -Lbuild -lvapor \
    -Wl,-rpath,'$ORIGIN' -o build/host_backend_manual && build/host_backend_manual
```

**纯 C 一致性测试**：`tests/test_host_abi.c`（48 项断言，含 R2 函数表完整性、
版本/尺寸校验、宿主桥接、6 种格式往返、BASE64 二进制安全、SHA-256、
`.or` 闭环、configure、destroy 回滚）。

**C++ 引擎内部**：`include/vapor/host_ext.hpp` 声明接入点
（`hostabi::io_write/io_dimensions/io_read_key/io_now/host_call/fill_r2`），
实现在 `src/host_abi.cpp`；`src/util.cpp`、`src/tty.cpp`、`src/host.cpp`、
`src/app.cpp` 各只加了几行「有后端就走后端，否则回落」。

**Python ctypes**：`tests/test_expr_abi_ctypes.py` 末尾用 ctypes 定义
`vapor_io_t` / `vapor_host_t` 并安装，跨语言验证 io/host 状态、宿主服务进入 `{{ }}`、
CBOR 往返、SHA-256、`or_build`→`or_verify`、`configure`→`get_json`（29 项断言）。

## 7. 已知边界 / 下一步

1. ~~R2 没有 App 控制面~~ **已由 R3 补齐**：`vapor_app_create` / `app_render` /
   `app_dispatch` / `app_create_json` 等让纯 C、ctypes 宿主能驱动完整一帧，
   见 `docs/APP_ABI.md` 与 `examples/app_host.c`。
2. `vapor_io_t.now` 目前只接进 `App::frame_tick` 的缺省值与帧回调的 `now` 字段；
   `auto_refresh` 的实际调度、`ms_saved` 统计仍由引擎自行计时。
3. `vapor_host_t` 的 `group`/`method` 集合未冻进头文件（由 `bindings.B` 决定），
   宿主应通过 `probe`/`NOT_FOUND` 表达支持范围；新增 group 不需要改 ABI。
4. `value_encode(VAPOR_DATA_BASE64)` 只作用于字符串值；对容器/数值返回空文本。
   通用二进制序列化请用 CBOR / MessagePack / UBJSON。
5. `configure()` 注入的键现在会进入表达式上下文，但 `expr_deps` 的 `builtin_names()`
   不含这些自定义名 —— 它们被模板引用时会被当作 state 依赖，这是符合预期的
   （宿主数据变化确实应触发重算）。
