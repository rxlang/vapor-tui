# Vapor C++

`Vapor.zip`（Python 版 5.2.0，独立终端 UI 引擎）的 C++17 等价实现。

> **鼠标输入穿透修复**：`docs/MOUSE_INPUT.md`（termios 回显根因、持久 non-ECHO、`vapor_tty_raw`、`MOUSE_*` 派发接线、pty 回归）。
> **编译优化复核**：`docs/COMPILE_OPT.md`（两批共 7 篇材料的复核：Clang / PCH / 前向声明 / `extern template` / IWYU / -O3 / PGO / sanitizer 各自的实测结论）。
> **修订纵览**：`docs/REVISION_HISTORY.md` 用一张总表 + 逐轮详解串起 R4→R14 十一轮修订（主线、确切形状、三条贯穿约束、数字曲线）。
> **构建与目录布局**：`docs/BUILD.md`（build/ 统一产物、双模式内容哈希缓存、共享库主产物、exprtk 裁剪、`FAST=1` 开发档、gold 链接器、`TRACE=1` / `PCH=1` / `SANITIZE=1` 可选项、install）。
> **架构总览**：`docs/ARCHITECTURE.md` 给出 10 张视图（分层、模块映射、渲染管线、
> 响应式回路、ABI 演进、注入/控制面时序、插件生命周期、构建测试拓扑、模型边界、R4 落地 / R5 方向）。
> **R4 实现规范**：`docs/GRAPHIC_ABI.md`；**R5 实现规范**：`docs/ATTR_ABI.md`；**R6 实现规范**：`docs/ATTENTION_ABI.md`；**R7 实现规范**：`docs/PARALLEL_ABI.md`；**R8 实现规范**：`docs/BOUNDARY_ABI.md`；**R9 实现规范**：`docs/REPLAY_ABI.md`；**R10 实现规范**：`docs/R10_ABI.md`；**R11 实现规范**：`docs/R11_ABI.md`；**R12 构建规范**：`docs/BUILD.md`；**R13 实现规范**：`docs/R13_ABI.md`；**R14 实现规范**：`docs/R14_ABI.md`；
> `docs/R4_DESIGN.md` 是已被八条硬决策取代的历史候选稿。
不依赖 Python、不需要包管理器，只用标准库 + POSIX 终端接口 + 随源码附带的
5 个单文件/轻量第三方库（见 `third_party/`，R13 新增 `stb_image.h` 做真实图像解码）。

## 构建

**R12 起所有编译产物统一放进 `build/`**，源码树只留 `src/ include/ examples/ tests/ docs/ tools/ third_party/`。
共享库 `build/libvapor.so` 是主产物（纯 C ABI，`soname=libvapor.so.1`），
`build/libvapor.a` 为可选静态库（`make static`），供使用 C++ 内部 API 的示例链接。

```bash
make            # build/libvapor.so + libvapor.so.1 + libvapor.a + 全部示例/测试/插件
make test       # 跑全套：C++ 115 + 表达式 ABI 46 + R2 48 + R3 49 + R4 70 + R5 76 + R6 53 + R7 56 + R8 39 + R9 42 + R10 55 + R11 64 + R13 66 + R14 105 + 鼠标 pty 8（共 892 项）
make test_ctypes   # Python ctypes 跨语言实证（303 项，自动依赖 build/libvapor.so）
make check_shared  # 纯 C 宿主只链接 -lvapor（rpath=$ORIGIN）跑通，验证 .so 是完整交付物
make install PREFIX=/usr/local   # 安装 .so、公共头、vapor.pc

build/hello         # README 等价示例
build/demo          # 综合演示
build/app_host      # 纯 C 宿主驱动完整 Vapor 应用（IO 后端 + 自定义组件 + App 控制面）
build/image_host    # 纯 C 宿主：caps + graphic_render 驱动一帧（默认 kitty，参数 halfblock 切默认后端）
build/attr_host     # 纯 C 宿主：属性选择器 + 列簇 diff + AUTO 渲染
build/attention_host # 纯 C 宿主：四路注意力信号 → 统一预算裁决 → defer carry
build/parallel_host  # 纯 C 宿主：固定池 / lane / deadline / epoch stale / drain
build/host_backend  # 纯 C 宿主注入 IO/终端后端 + 宿主服务表的闭环
```

**编译缓存**：有 `ccache` 就自动用它；没有就用仓库自带的 `tools/vapor-cache.sh`
（内容哈希缓存，key = 编译器版本 + 完整命令行 + 源文件 + 全部公共头内容，
存在 `build/.cache/`，**`make clean` 后仍可命中**）。手动指定：
`make USE_CCACHE=/path/to/ccache` 或 `make USE_CCACHE=none`。
`make clean` 删产物保留缓存，`make distclean` 连 `build/` 一起删。

也可以用 CMake（3.10+，出源码构建目录用 `cmake-build/` 避免与 Makefile 的 `build/` 冲突）：

```bash
cmake -S . -B cmake-build && cmake --build cmake-build && ctest --test-dir cmake-build --output-on-failure
# CTest 注册了 core / expr_abi / host_abi / app_abi / graphic_abi / attr_abi / attention_abi / parallel_abi / boundary_abi / replay_abi / r10_abi / r11_abi 十二个测试
```

编译选项：C++ 侧 `-std=c++17 -O2 -Iinclude -DVAPOR_ABI_BUILD`，共享库对象额外
`-fPIC -fvisibility=hidden`（只导出 `VAPOR_API` 标注的 C ABI 符号，199 个）；
只编译**一套 PIC 对象**同时供 `.so` 与 `.a` 复用，冷构建编译量比双套对象减半。
`third_party/utf8proc.c` 以 `-std=c99` 单独编成目标文件。纯 C 目标
（`tests/test_*.c` 除 `test_core.cpp`、`examples/*.c`、两个插件）用 `-std=c99`
编译并链接 `.so`（`rpath=$ORIGIN`）；C++ 示例（`hello`/`demo`/`test_core`）用 C++ 内部 API，
链接静态库。Makefile 启用了 `-MMD -MP`，ABI 头文件改动也会触发重编。

## 快速上手

对应 Python 版 README 的示例：

```cpp
#include "vapor/vapor.hpp"
using namespace vapor;

ComponentSpec spec;
spec.with_data([](State&) -> VDict { return {{"n", Value(1)}}; })
    .tpl("hello {{ n }}")
    .vapor_mode(true);

auto C   = ui::define_component(spec);
auto app = ui::create_app(C, {}, 40);
std::cout << app->render() << "\n";       // hello 1
std::cout << app->set("n", 7) << "\n";   // hello 7
```

只需 `#include "vapor/vapor.hpp"` 即可拿到与 `import Vapor` 对等的门面
（`__all__` 的 115 个名字全部可用，已用编译期 `using` 探测验证）。

## 模块映射

| Python 部件 | C++ 实现 | 内容 |
|---|---|---|
| `parts/00_runtime.py` | `util.hpp/.cpp` | 字节输出 / ANSI / 合并窗口 / 滚动平移 / IO 统计 |
| `parts/10_color.py` | `color.hpp/.cpp` | `C` / `col` / `color` / 颜色模式与降级 |
| `parts/20_i18n.py` | `i18n.hpp/.cpp` | zh / en / ru 三语文案与命名 bundle |
| `parts/30_size.py` | `size.hpp/.cpp`、`tty.cpp` | `Size` / 实时与虚拟尺寸 / resize |
| `parts/40_mouse.py` | `mouse.hpp/.cpp` | Termux 探测 / `MouseEvent` / SGR 与 X10 协议 |
| `parts/50_tty.py` | `tty.hpp/.cpp` | `TTY` / `paint_frame` 双缓冲差异重绘 / `read_key` |
| `parts/60_reactive.py` | `reactive.hpp/.cpp`、`expr.hpp/.cpp` | `Ref` / `Computed` / effect / batch / `ReactiveDict` / `ReactiveList` / `State` / `VNode` / `h` / 表达式求值 |
| `parts/70_vnode.py` | `vnode.hpp/.cpp` | `_interp` / `_parse_attrs` / `_render_node` / `auto_table` |
| `parts/80_md_doc.py` | `md_doc.hpp/.cpp` | Markdown 渲染 / 内置文档（可由 host VFS 扩展） |
| `parts/90_components.py` | `components.hpp/.cpp` | `RenderContext` / 注册表 / 22 个内置组件 |
| `parts/100_vapor.py` | `vapor_ir.hpp/.cpp` | Vapor 编译器（编译期指令、段级缓存）+ `VaporRuntime` |
| `parts/110_app.py` | `app.hpp/.cpp` | `App` / 刷新帧 / 事件、鼠标、键盘派发 / 快照存取 |
| `parts/120_sgr.py` | `sgr.hpp/.cpp` | `Style` / parse / strip / fold / diff / OSC8 |
| `parts/130_ui.py` | `ui.hpp/.cpp`、`vapor.hpp` | `ui` 门面与顶层快捷入口 |
| `parts/140_or.py` | `or_ir.hpp/.cpp` | `.or` 预编译 IR / `branch` / `define_branches` / `build` / `load_or` / `verify_or` / 多变体 `OrRuntime` |
| `_bindings.py` | `bindings.hpp/.cpp`、`host.hpp/.cpp` | **唯一耦合点**：纯数据注入 + 可用的中性宿主实现 |
| `__init__.py` | `vapor.hpp` | 聚合入口、版本常量、顶层门面 |
| （新增能力） | `json_ir.hpp/.cpp` | JSON / CBOR / MessagePack / UBJSON / SHA-256 / base64 |
| （新增能力） | `unicode.hpp/.cpp` | NFC/NFD/NFKC/NFKD / casefold / 字素 / UTF-16 / 码点宽度 |
| （新增能力） | `numeric.hpp/.cpp` | exprtk 数学表达式（`math_eval` 内建） |
| （扩展 ABI） | `expr_abi.h`、`expr_ext.hpp`、`src/expr_abi.cpp` | **稳定 C ABI v1/R1**：不透明句柄、函数表、全局扩展注册表、dlopen 插件与 C++ 薄封装；规范见 `docs/EXPR_ABI.md` |
| （R2 修订） | `host_ext.hpp`、`src/host_abi.cpp` | 函数表末尾追加 `vapor_io_t` / `vapor_host_t` 与数据面；规范见 `docs/HOST_ABI.md` |
| （R3 修订） | `app_ext.hpp`、`abi_handles.hpp`、`src/app_abi.cpp` | 再追加 `vapor_app_t` 控制面、组件渲染器描述符与 ctx 访问器；规范见 `docs/APP_ABI.md` |
| （R4 修订） | `graphic_ext.hpp`、`src/graphic.cpp`、`src/graphic_abi.cpp` | 追加 `vapor_caps_t` / `vapor_frame_t` / 图形意图旁路 + epoch 注册表 + 四编码器；规范见 `docs/GRAPHIC_ABI.md` |
| （R5 修订） | `attr_ext.hpp`、`src/attr.cpp`、`src/attr_abi.cpp` | 追加命名属性位掩码 / CSS 风格选择器 / span 表 / 列级脏区 diff（与行级并存可切换）；规范见 `docs/ATTR_ABI.md` |
| （R6 修订） | `attention_ext.hpp`、`src/attention.cpp`、`src/attention_abi.cpp` | 追加组件注意力：焦点/视口/计算/能力四路信号收编成统一权重/预算面；规范见 `docs/ATTENTION_ABI.md` |
| （R7 修订） | `parallel_ext.hpp`、`src/parallel.cpp`、`src/parallel_abi.cpp` | 追加固定 worker pool：只并行昂贵纯计算，commit/pty 仍串行；规范见 `docs/PARALLEL_ABI.md` |
| （R8 修订） | `tests/test_boundary_abi.c`、`docs/BOUNDARY_ABI.md` | 边界补齐：epoch 同步、budget 截断、HOST_CALL 真接入、写状态可观测；只追加 6 个函数指针，描述符尺寸不变 |
| （R9 修订） | `tests/test_replay_abi.c`、`docs/REPLAY_ABI.md` | 收口：写状态主线程重放队列、真实耗时剖析、组件回调真绑定、effect 归属反查；只追加 7 个函数指针，描述符尺寸不变 |
| （R10 修订） | `src/r10_abi.cpp`、`tests/test_r10_abi.c`、`docs/R10_ABI.md` | 契约闭环：响应式只读诊断、滚动契约表、终端杂项表、统一 trace 总线与帧历史；新表 + 17 个函数指针，既有描述符尺寸不变 |
| （R11 修订） | `src/r11_abi.cpp`、`tests/test_r11_abi.c`、`docs/R11_ABI.md` | C 组模型升级：Cell 网格/Layer/列级脏区/z-index 合成、指令总线、图形句柄化、能力探测可配；caps 用满 32 位 |

### 随源码附带的第三方库

| 库 | 用途 | 许可 |
|---|---|---|
| `third_party/json.hpp`（nlohmann/json 3.12.0） | JSON 与二进制编解码、`.or` IR | MIT |
| `third_party/exprtk.hpp` | 数值表达式求值 | CPL 1.0 |
| `third_party/utf8proc.{h,c}` + `utf8proc_data.c` | Unicode 归一化、大小写、字素、字符宽度 | MIT（含 Unicode 数据许可） |
| `third_party/utf8.h` + `utf8/*`（utf8cpp 4.0.6） | UTF-8 有效性校验与 UTF-16 互转 | Boost-like |

## 主要 API

- **值**：`Value` 统一承载 None / bool / int / double / str / list / dict / callable，
  `str()` 与 `repr()` 分别对齐 Python 的两种字符串化。
- **响应式**：`ref()`、`computed()`、`effect()`、`batch()`、`next_tick()`、
  `reactive()`、`ReactiveDict`、`ReactiveList`、`prop()`、`State::set/get/keys/ctx`、
  `define_component(ComponentSpec)`、`create_app(...)`。
- **模板**：`{{ expr }}` 插值、`v-if` / `v-else`、`v-for`、`:bind`、`@event`、
  `v-model`；`vapor_mode(true)` 时走编译期指令路径（运行期不构造整帧 VNode）。
- **渲染**：`render_node()` 覆盖 text / span / p / spacer / divider / button / input /
  progress / autotable / table / list / tabs / box / modal / badge / sparkline /
  gauge / center / keyhint / vbox / hbox / grid 等标签，支持自定义组件注册。
- **终端**：`color`、`Style`、`sgr::*`、`tty`（`paint_frame`、`frame`、`fullscreen`、
  `read_key`）、`merge_window`、`fold_sgr`、`disp_width`（CJK=2、ANSI 不占宽，
  由 utf8proc 数据表驱动）。
- **`.or` 预编译 IR**：与 Python 版**双向互通的纯 JSON 格式**（`schema=1`、
  `sdk=5.2.0`、6 个 opcode、SHA-256 `src_sha`、manifest）。`build()` 接受模板
  字符串/文件、`BranchesDef`（声明式多变体）、`ComponentDef`；`verify_or()` 做
  schema/SDK/opcode/校验和/变体/op 上限检查；`load_or()` 零编译解码；
  `OrRuntime` 按 `selector` 查表选变体并统计 `or_hits`/`or_misses`。
  旧版 `VAPOR-OR 1` 轻量文本格式仍可读取（向后兼容）。
- **其他**：`i18n`、`md`/`doc`、鼠标事件、Unicode 模块、exprtk 的 `math_eval`、
  `host::vfs_*` / `pkg_*` / `mpx_*` / `configure_json`、`io_stats()` /
  `frame_stats()` / `vapor_stats()` / `or_stats()` 等统计视图。

## 模板表达式扩展 ABI

`include/vapor/expr_abi.h` 是 v1 冻结的纯 C ABI，让宿主 / `dlopen` 插件在不包含任何
C++ 头文件的前提下注册自定义函数、常量和属性钩子，自动进入 `{{ }}`、`v-if`、
`v-for`、`@event`、Vapor 指令与 `.or` IR 的求值上下文。完整规范、所有权规则、
版本兼容契约、函数表清单与 ctypes 示例见 **`docs/EXPR_ABI.md`**。

```c
#include "vapor/expr_abi.h"

/* 插件入口：只依赖传入的 vapor_abi_t 函数表 */
VAPOR_API vapor_status_t VAPOR_CALL vapor_plugin_init(
        const vapor_abi_t* abi, uint32_t ver, void** user) {
    vapor_fn_desc_t d; memset(&d, 0, sizeof d);
    d.struct_size = sizeof d; d.abi_version = VAPOR_ABI_VERSION;
    d.name = "twice"; d.fn = &my_twice;
    d.min_args = 1; d.max_args = 1;
    return abi->ext_register_function(&d);
}
```

```bash
gcc -std=c99 -shared -fPIC -Iinclude -o twice.so twice.c
```

C++ 侧可用 `ext::register_function` / `ext::register_constant` / `ext::Context` /
`ext::evaluate` 薄封装（`#include "vapor/vapor.hpp"` 即可）。可运行的完整插件示例在
`examples/plugin/vapor_demo_plugin.c`，覆盖变参函数、容器返回、错误传播、属性钩子、
常量与 `fini`；插件卸载会按注册 id 区间精确回滚。

## R2：IO/终端后端、宿主服务与数据面

R2 是 `vapor_abi_t` 的**末尾追加修订**（`abi_version` 仍为 1，发布时 `VAPOR_ABI_REVISION=2`，
靠 `VAPOR_ABI_SIZE_R2` / `struct_size` 判可用字段，老插件不受影响）。完整规范见
**`docs/HOST_ABI.md`**。

| 能力 | 入口 | 效果 |
|---|---|---|
| IO/终端后端表 `vapor_io_t` | `vapor_io_install` / `vapor_io_clear` / `vapor_io_installed` | `tty_out`、键盘、尺寸、isatty、单调时钟改由宿主提供；缺项自动回落 POSIX 实现 |
| 宿主服务表 `vapor_host_t` | `vapor_host_install` / `vapor_host_clear` / `vapor_host_groups` | 一个 `group.method(args)` 分派回调覆盖 vfs/pkg/mpx/debug/cfg；`NOT_FOUND` 回落中性实现，其他错误渲染成 `<HostError: ...>` |
| 数据面 | `value_from_json/to_json/encode/decode`、`sha256_hex`、`or_verify`、`or_build`、`configure`、`get_json` | 6 种格式（JSON/CBOR/MessagePack/UBJSON/BASE64/REPR）、二进制安全、模板→`.or`→校验闭环 |

宿主服务与 `configure()` 注入的对象会进入 `install_builtins`，因此对
`{{ }}`、`v-if`、`v-for`、`@event`、Vapor 指令与 `.or` IR 一律生效。
`examples/host_backend.c` 是纯 C 完整示例；`tests/test_host_abi.c` 是 48 项纯 C 断言；
`test_core.cpp` 另从 C++ 侧实证 `tty_out` 被捕获、尺寸/键盘/时钟来自宿主。

## R3：App 控制面 + 组件渲染器

R3 是第二次末尾追加（当前 `VAPOR_ABI_REVISION=3`，`VAPOR_ABI_SIZE_R3`）。至此
**非 C++ 宿主可以跑起一个完整 Vapor 应用**：`examples/app_host.c` 纯 C 驱动
创建→渲染→set→事件→帧→mount→快照→卸载，全程输出由 C 侧 IO 后端捕获；
`tests/test_expr_abi_ctypes.py` 用 Python ctypes 注册 `py_tag` 组件并渲染出
`PY:[py_tag] n=5 w=40`。完整规范见 **`docs/APP_ABI.md`**。

| 能力 | 入口 | 效果 |
|---|---|---|
| App 控制面 `vapor_app_t` | `app_create` / `app_create_json` / `app_free` / `app_render` / `app_set` / `app_dispatch` / `app_dispatch_key` / `app_frame_tick` / `app_mount` / `app_unmount` / `app_close` | 不透明句柄 + 字符串/JSON 双通道；`app_create_json` 可直接传 JSON VNode 根 |
| 状态与诊断 | `app_json`（13 个视图）、`app_eval`、`app_inject_json`、`app_provide`、`app_on_key` | 一个字符串分派收口 App 的 40+ 方法，不逐个冻符号 |
| 组件渲染器 | `component_register/unregister/count/name_at/info` + `vapor_component_desc_t` | 自定义 tag 进入 `register_component()`，与 C++ 组件共用注册表；优于 `vnode.cpp` 硬编码 tag 分支 |
| 组件 ctx | `ctx_eval/interp/prop/child/width/region/tag/text/color` | 只暴露 9 个借用访问器，渲染失败成 `<ComponentError: ...>` 不中断帧 |

插件联动：`vapor_plugin_load` 按 checkpoint 精确回滚组件注册；
`examples/plugin/vapor_component_plugin.c` 是只用函数表注册组件的纯 C 插件。
## R4：图形意图旁路 + 帧边界 + 能力探测

R4 是第三次末尾追加（`VAPOR_ABI_REVISION=4`，`VAPOR_ABI_SIZE_R4=856`，能力位 15 个 → `caps=32767`），
**`vapor_io_t` 仍是 72B、`tty_out` 既有 7 个调用点一个都不动**。核心规范见 **`docs/GRAPHIC_ABI.md`**，
纯 C 演示 `examples/image_host.c`，70 项断言 `tests/test_graphic_abi.c`。

| 能力 | 入口 | 效果 |
|---|---|---|
| 能力探测 | `caps_install` / `caps_clear` / `caps_installed` / `caps_detect` + `vapor_caps_t` | 出口层探测状态机（DA1 屏障、短超时、tmux 不发查询、不按 `TERM_PROGRAM` 分支）；结果写全局只读单例并经 R3 `provide` inject，组件只读 |
| 帧边界 | `frame_begin` / `frame_commit` + `vapor_frame_t` | 挂 `App::do_render` 的 `render_seq`，三条渲染路径一起生效；commit 按 `sync h → delete → 行 diff → place → sync l` 一次性发 |
| 图形身份 | `vapor_graphic_intent_t` + epoch 注册表 | 与行 diff 并列的旁路意图：`id` / `z`（仅同 row 排序）/ `placement` / `source` / `owner` / `epoch` / `delete_cb`；三集合结算，与 `frames`（≤200）对齐；绝不进 `vector<string>` / `frames` 快照 |
| 组件侧 | `graphic_render` 纯追加、`Op::Graphic`、`<Image>` | `vapor_component_desc_t` R3=48B / R4=56B，R3 组件原样能跑；ctx 加 `ctx_caps` / `ctx_graphic_place` / `ctx_graphic_delete` / `ctx_graphic_key`；组件返回字符串/列表的形状不变 |
| 出口层编码器 | halfblock / Sixel / Kitty / iTerm2 | 默认 halfblock（`▀` + 24 位色，零重构退化）；Kitty 强制 `t=d` in-band；iTerm2 每帧全删全放；tmux `ESC P tmux;` 信封 ESC 双写；失败/超限回落 halfblock + `<GraphicError>` 只进 `debug_trace` |

**两处必改点已落地**：DEDUP 分支加「本帧 intent 集合非空不得跳过 commit」条件；`replay()` 按该帧 epoch
从注册表取存活集合重放 place，绝不反解字节。清理挂钩 `app_free → component_unregister → plugin_unload`
（`fini` 前发 delete）`→ host_clear → io_clear` 按 owner 区间结算，`io_clear` 一并 dispose 注册表。
`app_json` 的 `termux_info` / `mouse_caps` / `debug_trace` 扩列显示 caps 与 `probe_epoch`，不进帧文本。

**R4 明确不做**：cell 网格、Unicode 占位符、z-index 合成器（R5 才启动）。
## R5：命名属性 / 属性选择器 / 列级脏区 diff

R5 是第四次末尾追加（`VAPOR_ABI_REVISION=5`，`VAPOR_ABI_SIZE_R5=992`，能力位 18 个 → `caps=262143`），
**`vapor_io_t` 仍是 72B、`tty_out` 既有 7 个调用点一个都不动**。核心规范见 **`docs/ATTR_ABI.md`**，
纯 C 演示 `examples/attr_host.c`，66 项断言 `tests/test_attr_abi.c`。

| 能力 | 入口 | 效果 |
|---|---|---|
| 属性 | 12 个内建位（`bold` / `dim` 变暗 / `highlight` 高亮 / …）+ `attr_register` 自定义属性 + `attr_apply` | 位掩码编译成 SGR 开/关参数串；`faint` 别名按位去重，绝不输出 `2;2m` |
| 属性选择器 | `attr_selector_compile("[bold][!dim] #hl @1-3:2")` + `attr_select` | CSS 风格（支持连写 `[bold][!dim]`），5 条件匹配 span 表，返回 JSON |
| 属性 span | `attr_place` / `attr_clear` / `attr_spans_json` + `ctx_attr_place` / `ctx_attr_bits` | 宿主持久声明跨帧存活，组件每帧声明随回调收走；组件只读、不自己发查询 |
| 列 / 混合 diff | `diff_mode` / `diff_mode_set` / `col_diff` / `hybrid_diff` / `col_diff_stats` | `LINE`（默认零变化）/ `COLUMN` / `AUTO`（整帧二选一）/ **`HYBRID`（逐行二选一后合并）** 四态；无状态列切分 + 水平 run + **跨行同列归并成列簇** |

**直接解决「改三个字符要三行，列只要一列」**：`abc/def/ghi → aXc/dXf/gXi` 三行各改一个字符（同列）时，
行级 `merge_window` 要 3 个整行重画；列级 `changed_lines=3 runs=3 columns=1`，只发一个列簇里的
3 个 `CSI r;2H + 字符`，不重发未变行、不擦整行。CJK 宽字符按 `cp_width` 对齐显示列；行变短才补 `CSI K`。
**行+列混合才是关键**：`AUTO` 只能整帧二选一；`HYBRID` 逐行比较 `line_redraw(row,y)` 与该行列级
定位成本，密集变化行整行重画、稀疏变化行走列定位，**两种序列合并成同一份 diff 产物**交给 commit 第 3 步。
实测 `abcdefghij/abc/def → aXcXeXgXiX/aXc/dXf`：全行级 43B、纯列级 50B、**混合 33B**（`line_rows=1 column_rows=2`，
比 AUTO 能选到的两种都省 10B 以上）。`examples/attr_host.c` 另实测单行改 1 字符 line=15B / col=7B。

接入点只有 `App::do_render` 一处：`attr::frame_diff` 按 mode 选产物，`graphic::commit_frame` 第 3 步**一行未改**；
未装图形 caps 而 mode≠LINE 时走新增的独立 diff 出口。属性 span 命中变更列时，在 payload 前后注入
`apply_bits` / `off_bits`。`app_json` 的 `termux_info`/`mouse_caps`/`debug_trace` 扩列显示
`attrs` / `diff_mode` / `attr_spans` / `col_diff_stats`，不进帧文本。清理挂钩按 owner 区间结算，与 R4 同构。

**R5 仍未做**：完整 Cell 网格对象、Unicode 占位符、z-index 合成器、真实图像解码（R6 才启动）。
## R6：组件注意力机制（统一权重 / 预算面）

R6 是第六次末尾追加（`VAPOR_ABI_REVISION=6`，`VAPOR_ABI_SIZE_R6=1120`，能力位 19 个 → `caps=524287`），
**`vapor_io_t` 仍是 72B、`tty_out` 既有 7 个调用点一个都不动**。核心规范见 **`docs/ATTENTION_ABI.md`**，
纯 C 演示 `examples/attention_host.c`，53 项断言 `tests/test_attention_abi.c`。

**不是新模型**：把「焦点 / 视口 / 计算 / 能力」四路散落的现成件收编成一份本帧裁决，由
effect 依赖 + 视口可见区间 + 焦点 + 脏行号算出本帧哪些组件**重算、重绘、图形 place、defer**。

| 注意力 | 现成件 | 缺的那一刀（R6 补上） |
|---|---|---|
| 焦点 | `on_key`/`dispatch_key`/`key_handlers`、`HitRegion`/`region()`/`hit()`/`mouse_handlers` | **没有可读的当前 focus owner** → `attention_focus()` 可读，`hit()` 自动写 |
| 视口 | `disp_width`/`clip`/`pad`、`size`、`check_resize`/`watch_resize`、`CSI {i};1H` | `patch_spans` 变化行号**没和屏幕可见行区间求交** → `dirty_in_view` |
| 计算 | `install_render_effect`、effect 队列、`expr::deps`、`frame_tick(now)`/ticks/io.now | **没有帧预算与优先级，一帧全量 exec_ops** → `budget_ops`/`budget_us` + 权重排序 |
| 能力 | `vapor_caps_t.probe_epoch`、`max_bitmap_bytes`、探测短超时、halfblock 回落 | **昂贵操作没绑定「被注意的组件」** → `probe_bind` + `place_allowed`/`probe_allowed` |

```
weight = focus_boost·focus + visible_boost·(row∩可见区间) + dirty_boost·(脏行∩可见∩row)
       + dep_boost·(deps∩本帧变更名) + carried(def 累积)
```
按权重降序在 `budget_ops` / `budget_bytes` / `budget_us` 内给 `RECOMPUTE` / `REDRAW` /
`GRAPHIC_PLACE` / `DEFER` / `SKIP`；`defer_carry` 把 DEFER 权重累积到下一帧防饿死。
候选集是 `attention_watch` + `HitRegion` + 图形 intent tag + 属性 span tag + 组件注册表的**并集**（收编而非另立模型）。

接线点只有 8 处：`App::hit()` / `dispatch_key()` / `set()` 写信号，`do_render()` 零副作用注入
等价脏行号（不直接调 `vapor_patch_spans()` 以免污染 `renders_`/`events`），`frame_tick()` 按权重排序
`owned_effects` 并跳 DEFER，`graphic::commit_frame()` 的 place 循环按 `place_allowed(tag)` 过滤
（被 defer 的 `replay_placement(id)` 保留 id 下帧重放），`run_probe()` 按 `probe_allowed()` 放行，
`app_json` 三视图扩 `attention` 列。**默认关闭**，未装注意力面时四路拦截全部放行，旧路径零变化。

组件侧只给 `ctx_attention_weight` / `ctx_attention_decision` / `ctx_attention_focus` 三个**只读**访问器，
不自己发查询；`vapor_component_desc_t` 与组件 ABI 返回值形状都不改。清理挂钩按 owner 区间结算，与 R4/R5 同构。

**R7 才启动**：从 effect name 反查组件归属做精确排序、真实耗时剖析替代字节启发式、注意力直接驱动
`auto_refresh` 调度。R6 明确不做 Cell 网格、Unicode 占位符、z-index 合成器、真实图像解码。

## R7：固定 worker pool（并行昂贵纯计算，不是渲染）

**总决断**：并行的是「产出副作用之前的昂贵纯计算」，不是渲染本身。
`exec_ops` 产行、`join_lines`、`merge_window`、`tty_out`、commit 五步**永远单线程串行**；
工作线程只产结构化产物，**绝不碰 pty**。核心规范见 **`docs/PARALLEL_ABI.md`**，
纯 C 演示 `examples/parallel_host.c`，56 项断言 `tests/test_parallel_abi.c`。

`VAPOR_ABI_REVISION=7`，`VAPOR_ABI_SIZE_R7=1216`（R6 1120 → +96），新增
`PARALLEL (1<<19)` / `TASK (1<<20)`，`caps=2097151`，151 导出符号；
**`vapor_io_t` 仍是 72B、`tty_out` 七个调用点一个都不动**。

**三个量各管各的**（不折算成一个优先级数）：
- **lane**（由 `attention.weight` 决定）→ `FOCUS/VISIBLE/OFFSCREEN`，只管饥饿顺序，高 lane 空了才给低 lane 放槽；
- **cost**（source 字节数 / 表达式节点数估算）→ 入池资格 + 槽内降序；`BIND_COST` 让低 weight 高 cost 一律 defer，不许后台巨型 Sixel 饿死 focus 组件；
- **budget**（`budget_ms`/`budget_bytes`）→ 槽数 + deadline（与探测短超时同量级但独立）。

**线程与所有权**：任务只拿**不可变输入快照**（主线程一次性冻结 `State::ctx` + caps + intent placement/source，`submit` 深拷贝），不拿 State/App/TTY 引用；`computed_` 惰性共享缓存写与 `sgr::fold` 的 `22m` 共用复位规则留在主线程。任务带 **epoch**（对齐 render_seq/probe_epoch/attention.epoch/intent.epoch），resize / 换宿主 / tmux / probe_epoch 递增时 `epoch_bump`；**代际过期直接丢弃**（不进 commit/frames/replay），**超时才是 defer**（下帧仍可用）。C++ 异常升级为「不跨线程」：结果自带 `status`，commit 侧灌回 `last_error`。
`collect` 用条件变量**只等 deadline 内已完成结果，不 join 全池**——不阻塞帧提交，也不阻塞 `read_key`/`dispatch_key`/`dispatch_mouse`/`frame_tick` 输入回路；`caps` 探测是 I/O 应答状态机，不进池，只把结果当任务输入。

**接缝**：`App::do_render` 生成 text 后 `frame_submit` 生成任务图（intent + 属性选择器 + 表达式节点），`graphic::commit_frame` 第 3 步前 `collect`，第 4 步 place 优先用池中已完成编码产物、按 id 归位；**未配置 parallel 时两者都是 no-op，第 4 步完全回落 R4 串行 `encode_place`，默认关闭零变化**。`plugin_unload` 在 `fini` 之前按 `[id_begin,id_end)` `task_drain`；`app_free`/`io_clear` drain 全池；`tty_out` 与 `io.write` 各有一处守卫，`parallel_stats.worker_write_touches` 可实证为 0。

视图：`app_json` 扩 `parallel_stats` / `task_trace`（记 defer/epoch 丢弃原因），`IoStats` 扩 4 个**有调用点**的真实计数。`vapor_component_desc_t` 纯追加 `cost_hint`（`_R3=48 / _R4=56 不变 / _R7=64`），**不新增组件回调、签名不变**。

装配顺序：`io_install` → `caps_install` → **`parallel_install`** → `host_install` → `component_register` → `app_create*` → 渲染循环 → 清理（`task_drain` 早于 `fini`）。

**四条红线**：不并行 diff/写 pty/commit；工作线程不碰 State/App/TTY/`io.write`；不用阻塞式等待换完整性；并行不等于列级脏区。

## R8：边界补齐（不是新模型）

R8 补的是 R7 四条诚实边界里**会实际影响行为**的部分，以及「静默占位」类误导。
**只追加 6 个函数指针，不改任何既有描述符尺寸**（R7 刚修过 stats 截断写入的回归）：
`VAPOR_ABI_REVISION=8`，`VAPOR_ABI_SIZE_R8=1264`（R7 1216 → +48），
新增 `REPLAY (1<<21)`，`caps=4194303`，157 导出符号。规范见 **`docs/BOUNDARY_ABI.md`**，
39 项断言 `tests/test_boundary_abi.c`。

| R7 边界 | R8 处理 |
|---|---|
| `epoch_bump` 只挂 resize（**唯一可能出可见错字节**） | 挂到 `caps_install`/`caps_clear`/`caps_detect`/`io_install`/`io_clear`/`host_install`/`check_resize`，并暴露 `parallel_epoch_bump` 给宿主显式调用 |
| `budget_bytes` 不逐条截断 place | 第 4 步逐条累计「定位 + 编码产物」，超预算 `replay_placement(id)` defer 下帧；sync h/l 与五步顺序不变 |
| `HOST_CALL` 等 kind 返回占位 JSON | `VAPOR8/HOST` 真接入 `hostabi::host_call`；`VAPOR8/DATA` 支持 `sha256`/`json_round`/`or_verify`；其余 kind 明确 `VAPOR_ERR_UNSUPPORTED` + 错误文本 |
| 工作线程调写状态 API 静默不生效 | 7 个写状态 C ABI 入口加只读守卫：明确拒绝 + `task_trace` 记 `state_write_defer` + `parallel_state_write_touches` 计数 |

新计数一律走 `parallel_stats` JSON 视图 + `IoStats` + `task_trace`，不进描述符。
**完整「回主线程重放队列」仍是 R9 边界**——R8 不排队回放（app 句柄生命周期与重放时点需单独设计），
但至少踩坑不再看不出原因。四条红线、`vapor_io_t` 72B、`tty_out` 七个调用点全部不动。

## R9：收口（写状态重放 / 真实耗时剖析 / 组件真绑定 / effect 归属）

R9 不做新模型，把 R8 剩下的半条边界和静默占位类能力接上执行机构。
**仍只追加 7 个函数指针，不改任何既有描述符尺寸**：
`VAPOR_ABI_REVISION=9`，`VAPOR_ABI_SIZE_R9=1320`（R8 1264 → +56），
新增 `REPLAY_QUEUE (1<<22)` / `COST_PROFILE (1<<23)` / `EFFECT_OWNER (1<<24)`，
`caps=33554431`（25 位全 1），164 导出符号。规范见 **`docs/REPLAY_ABI.md`**，
42 项断言 `tests/test_replay_abi.c`。

| R8 剩余 | R9 处理 |
|---|---|
| 写状态 API 只明确拒绝 | **重放队列**：worker 只记 opaque token + 不可变字符串参数；主线程 `frame_tick`/`app_render`/`app_frame_tick`/显式 `parallel_replay_drain` 重放。app 已释放 → dropped，绝不 deref 悬垂句柄。实测 `line 1` → `line 42` |
| `cost` 是字节启发式 | **真实耗时剖析**：每任务完成按 kind 喂 EMA，未填 cost 用 `derived_cost`；`cost_hint` 真正落地到注册表与任务图 |
| `PLUGIN_RENDER` 不能从 C ABI 绑真回调 | **真绑定**：`VAPOR9/RENDER` 快照按 tag 取组件注册表快照，worker 调真实 `desc.render`；不改 `vapor_task_desc_t` |
| `effect:0` 假 key | **归属反查**：`parallel_effect_owner(key, tag)` 绑定后 `frame_tick` 用 tag 作 attention key，并记 `effect_trace` |

四刀分别通过 `parallel_replay_drain`/`replay_applied`/`replay_dropped`、
`parallel_cost_observe`/`parallel_cost_profile`、`parallel_effect_owner`/`parallel_effect_trace`
暴露；`parallel_stats` 视图同步扩列。四条红线、`vapor_io_t` 72B、`tty_out` 七个调用点全部不动。

**R10 才启动**（需要独立决断，不是 ABI 追加能承载）：Cell 网格对象、Unicode 占位符、
z-index 合成器、真实图像解码/像素重采样、注意力直接驱动 `auto_refresh` 调度。
这些要动 `vector<string>` 模型根与 `join_lines`/`merge_window`/`patch_spans`，属于渲染模型换代。

## R10：契约闭环 + 历史悬空债（A5 / B1 / B2 / D4）

按候选清单 ABCD 自选四条，**不碰冻结面**；C 组（Cell 网格/指令总线/真实解码）整体推迟到 R11 独立重构。
**只追加 17 个函数指针 + 新建带 `struct_size`+`abi_version` 打头的描述符**，既有描述符尺寸一字不改：
`VAPOR_ABI_REVISION=10`，`VAPOR_ABI_SIZE_R10=1456`（R9 1320 → +136），
新增 `SCROLL (1<<25)` / `TERM_MISC (1<<26)` / `REACTIVE_DIAG (1<<27)` / `TRACE_SINK (1<<28)`，
`caps=536870911`（29 位全 1，**剩 3 位**），181 导出符号。规范见 **`docs/R10_ABI.md`**，
55 项断言 `tests/test_r10_abi.c`。

| 组 | 落地 |
|---|---|
| **B1 滚动契约表** `vapor_scroll_t`(56B) | 选「引擎持 ring buffer + 视口」；`decstbm`/`scroll_shift` 两个只有定义无调用点的工具函数接上 `scroll_apply`，`io_stats().scroll_ops` 不再空转；宿主 `set_region`/`scroll`/`view`/`attach` 回调 |
| **B2 终端杂项表** `vapor_term_misc_t`(64B) | OSC52 剪贴板、OSC0/2 标题、bell、DECSCUSR 光标、raw mode 归属、mouse_caps 外露；不塞进 72B io 表 |
| **A5 响应式只读诊断** | `vapor_reactive_diag` 与 `app_json("reactive_diag")` 同视图：refs/computed/effects/render_seq/defer 原因，`readonly=1` 契约，不给 C 写 |
| **D4 统一 trace 总线** `vapor_trace_sink_t`(32B) | 汇 `debug_trace`/`task_trace`/attention/`io_stats`/`<GraphicError>` 等旁路；`frame_history` 三模式（JSON 列表 / 录屏导出 / 只读裁剪统计） |

四组全部默认关闭，装表才有行为；字节统一走 R2 `io_write`（**不新增 `tty_out` 调用点**），
回调取表快照再解锁可重入任意 `vapor_*`。`scroll_stats` 固定写完整描述符，不依赖调用方初始化
`struct_size` —— 延续 R7 教训的处理。

**R11 才启动**：C 组模型重构（`docs/R10_ABI.md` §8 有硬决策表草稿：模型/diff/sink/图形/兼容五点）、
A4 App 构造面补全、D1~D3/D5 数据面增量。

## R11：C 组模型升级（结构化绘制面）

用户明确授权放宽红线（无旧兼容负担），本轮做 **C1 + C2 + C3 + D3**，C 组不再推迟。
**实际放宽的那条**：`write` 降级为 raw passthrough 逃生舱，backend 拿结构化绘制描述而非拼好的
ANSI 字节串——这正是 R10 §8 硬决策表里与「`tty_out` 七调用点不动」冲突的 D3。做法是**新表旁路**
而非改旧出口：`vapor_draw_t` 装表后 `draw_compose` 按 z 升序派发 `layer_begin` / `dirty_rect` /
`draw_cell` / `compose(desc_json)`，**全程零 ANSI 字节**；`vapor_draw_raw` 是唯一字节口，未装表回落
R2 `io_write`。旧 `vapor_io_t`(72B)、`tty_out` 调用点、commit 五步、所有既有描述符尺寸**一字未删未改**，
所以 R1~R10 断言继续全过。`caps` 用满 32 位（0xFFFFFFFF），后续不能再加能力位。

`VAPOR_ABI_REVISION=11`，`VAPOR_ABI_SIZE_R11=1600`（R10 1456 → +144，18 个函数指针），
199 导出符号。规范见 **`docs/R11_ABI.md`**，64 项断言 `tests/test_r11_abi.c`。

| 组 | 落地 |
|---|---|
| **C1 Cell 网格** | `Cell{cp,width,fg,bg,attrs}` + `Layer(id,z,visible)` + `(row,col)` 脏矩形；`width=2` 自动写 `width=0` Unicode 占位符；按 z 升序合成。R5 混合 diff 的逐行决策第一次有列级落点 |
| **C2 指令总线** | `vapor_draw_t`(64B) 五回调；`draw_frame` / `app_json("cell_grid")` 给结构化 JSON，多个 backend 各自编码 ANSI/Sixel/Kitty/GUI 不必反解字节 |
| **C3 图形句柄化** | `vapor_graphic_t`(80B) 注册表深拷贝 source、`delete_cb` 生命周期；compose 描述带存活句柄与 `"removed":[id]` 帧差。**真实 PNG/JPEG 解码仍不做**（需外部图像库） |
| **D3 探测可配** | `vapor_probe_config_t` 自定义查询序列 / XTVERSION 白名单 / 超时，接进 `run_probe`；未装配置时回落内置白名单，R4 默认路径零变化 |

**R12+**：caps 已满需换能力查询机制、C3 真实图像解码与像素重采样、OSC8 超链接升格、
A4 App 构造面补全、D1/D2/D5、把 commit 五步整体迁到结构化面（现在双轨）。

## R13：清单收口（A2 / A4 / C3 / D1 / D2 / D4 / D5 + R11 §7 后续）

用户授权「没有旧东西需要兼容，红线可以不执行」，本轮把 `tmp.txt` 剩余项与 `docs/R11_ABI.md` §7 后续一次性做完。`VAPOR_ABI_REVISION=13`，`VAPOR_ABI_SIZE_R13=1880`（R11 1600 → +280，35 个函数指针），`caps` 保持 `0xFFFFFFFF` 饱和但**不再是能力发现的唯一机制**。规范见 **`docs/R13_ABI.md`**，66 项断言 `tests/test_r13_abi.c`。

| 项 | 落地 |
|---|---|
| **caps 后继机制** | `vapor_abi_revision()` + `capability_query(name)` / `names` / `count` / `negotiate`；命名能力不占 uint32 位 |
| **A2** | `attention_auto_refresh` 按 defer/pressure 派生帧间隔；`auto_refresh_tick` + `frame_budget_ms` + `frame_timing_view`，`ms_saved` 走 `io.now` 真时钟 |
| **A4** | `app_create_full` / `app_create_html` / `app_on_key_event`（绑事件名）/ `app_construct_view`：title/setup/computed/methods/生命周期钩子 |
| **C3** | `stb_image.h` 真实 PNG/JPEG 解码 → `image_decode`；`graphic_from_image` 重采样为 `▀` + 24 位色结构化 cell；`vapor_hyperlink_t` 让 OSC8 升格为带 id/placement/`removed` 的对象 |
| **D1** | `or_segments_align`（Python 两块布局）/ `or_inject_data`（`$inject`）/ `vapor_vapor_key` / `or_interop_view` |
| **D2** | `vapor_parser_provider_t`（eval/expand/deps 三级接管）+ 内建 f-string / 切片 / 推导式 / lambda 语法降级 |
| **D4** | `<GraphicError>` 升格为 `graphic_error` trace 总线来源 |
| **D5** | `vapor_plugin_meta_t` 依赖声明 + 能力协商；`plugin_load` 自动登记 `vapor_plugin_meta()` 导出 |
| **R11 §7** | 装 `vapor_draw_t` 后 commit 五步改道结构化面，`commit_structured` 零 ANSI 字节 |

## R14：动画 / 页面 / CSS 语义 / 跨文件模块

把四组需求统一收编到已有的注意力面，不另立渲染模型：`VAPOR_ABI_REVISION=14`，
`VAPOR_ABI_SIZE_R14=2152`（R13 1880 → +272，34 个函数指针），269 个导出符号，
`caps` 仍 `0xFFFFFFFF` 饱和，新能力走 `vapor_capability_query(name)` 命名机制。规范见
**`docs/R14_ABI.md`**，105 项断言 `tests/test_r14_abi.c`。

| 组 | 内容 |
|---|---|
| 动画时间轴 | `vapor_anim_t`：duration / easing（linear/in/out/in-out/spring/bounce）/ spring 刚度阻尼 / delay / repeat；`anim_tick` 只把活动 target 塞进脏集合，`defer_carry` + 预算裁决不拖整屏 |
| 降级联动 | 同一次 tick 落地 R5 属性 span（进度条/光标闪/颜色渐变）与 R11 结构化 cell（`▀`+24 位色，面板滑入），CSS `fallback` 统一决定 halfblock/sixel |
| 页面栈 | `vapor_page_t`：push/pop/back/replace、keep-alive 保留 store+帧快照+焦点、返回恢复 focus owner；`set_page_scope` 让非当前页降权甚至 SKIP |
| CSS 语义 | `.vcss` 类/属性/状态选择器、变量、主题、`@extend`、`fallback` 统一图形降级；`css_query` 返回合并 props/bits/fg/bg |
| 工程化 | `.vcss/.vanim/.vpage/.vstore/.vtpl/.vmod` 六类跨文件资源，`module::symbol` 隔离 + import/export 授权，17 个命名能力 |

`frame_begin` 挂 `App::do_render`，合成时间轴（<1e9）下不用墙钟自动 tick；
`settle` 前重注入动画脏集合，避免被无关的 `app_create` 渲染消费。


## 与 Python 版对齐的行为

- `hello {{ n }}` + `vapor=True` → `hello 1`，`set("n", 7)` → `hello 7`，逐帧记录 `frames`。
- 颜色模式推断链 `NO_COLOR` → `VAPOR_COLOR_MODE` → `COLORTERM` → `TERM`，
  truecolor / 256 / basic / none 四级降级；`#ff0000` 在 256 模式下得到 `38;5;196`。
- `v-if` / `v-else`、`v-for`、事件派发触发响应式重渲染（`@click=inc(1)` 可改状态）。
- 显示宽度：`中文`=4，`\033[31m红\033[0m`=2；`clip` / `pad` 按显示宽度计算。
- SGR：`parse("\033[1;31m")` → `[1, 31]`，`strip`、`diff`、`normalize`、`fold` 与 OSC8 超链接。
- Vapor 编译期把模板切段，静态段运行期复用产行缓存；`.or` 生成的文件可被
  Python 原版 `verify_or` / `load_or` / `or_info` 校验并加载渲染，反之亦然；
  多变体 `define_branches(on="mode")` 在两侧都能按 state 值切换变体。

## 诚实边界

1. 模板表达式由内置的小型解释器求值，覆盖字面量、名字、属性/下标/调用、
   算术/比较/逻辑、三元、列表/字典字面量与常用内建函数；不等于完整 Python 语法
   （不支持推导式、lambda 直接写在模板里、切片、f-string、任意 import）。
   数值类重表达式可通过 `math_eval` 交给 exprtk 处理。
2. `Value` 用 `std::string`(UTF-8) 存文本；码点长度、显示宽度与 Unicode 归一化
   由 `unicode` 模块提供，Value 自身的 `len()` 仍是列表/字典元素数或字符串码点数。
3. 内置组件以同名同职责实现，排版结果按显示宽度对齐；Python 版里依赖宿主 SDK
   注入对象的部分，C++ 版由 `host` 模块给出**可用的**中性实现（内存 VFS、
   本地目录挂载、包注册表、事件钩子、调试日志、JSON 配置），而非空占位；
   需要真实宿主数据时用 `configure()` / `host::configure_json()` 注入或覆盖。
4. `.or` 文件的结构与 Python 版互通，但两侧编译器的段划分策略不同：Python 侧把
   静态/动态分别合并成至多两块，C++ 侧按模板行分段（Python `load_or` 同样能读）。
   `BranchesDef` 的模板字符串变体完整对齐；VNode 树结构支持 `_or_walk` 式的
   编译期展开（`or-if` / `or-each` / `or-as`、reuse 复杂 tag），但 `$inject` 数据注入
   规格与 `vapor_key` 缓存键策略尚按 C++ 运行时的简化语义处理。
5. 非 TTY 环境下 `paint_frame` 走纯文本输出，不写控制符；全屏差异重绘、
   原始键盘读取只在真实终端生效。SIGWINCH 回调链需宿主自行调用 `watch_resize`。
6. `ReactiveDict` / `ReactiveList` 是独立可用的响应式容器；放进 `State` 时以快照
   Value 承载，依赖通知仍由 `State::set` 的 ref 机制负责。
7. 扩展 ABI 的 v1 不提供从 C 侧构造 `CALLABLE` 值的工厂，也不暴露 `Value` 的引用
   计数语义；扩展异常渲染成 `<ExtError: ...>` 而非中断整帧。
   `expr_deps` 基于词法分析（已修正属性名误判），与 Python 的 `ast.walk` 语义等价
   而非逐字相同。
8. R5 的 `col_diff` / `hybrid_diff` 是**无状态列切分**，不存 glyph 状态表；`diff_mode` 是全局单例（非 per-App），
   多 App 共存时最后设置者生效；`AUTO` / `HYBRID` 只比较字节数不解终端状态；`HYBRID` 输出按 row 升序、
   不保留 `COLUMN` 的跨行物理分组（`columns` 仍按列簇口径统计）；自定义属性位最多到 `1<<30`。
   R4 的编码器以确定性载荷构造出口字节形状，**不做真实图像解码**；
   `frame_begin`/`frame_commit` 与 `App::do_render` 内部 FrameScope 不应在同一帧内混用；
   图形能力装了之后 commit 接管本帧行 diff，宿主应走 `app_render`/`frame_commit` 循环，
   不再叠加 `app_mount` 的整帧文本输出。R3 的 `vapor_app_t` 只覆盖 `create_app` 的主要构造参数；title、`use_vapor`、
   setup/computed/methods、生命周期钩子注册仍需 C++ 门面或 `vapor_configure` 注入。
   `app_on_key` 只能绑定按键名到表达式，`app_create_json` 接受引擎 VNode JSON
   而非 HTML（JSON 无法表达 callable）。`vapor_io_t.now` 目前只接进 `frame_tick`
   缺省值与帧回调 `now` 字段；`vapor_host_t` 的 group/method 集合由 `bindings.B`
   决定、未冻进头文件；BASE64 只作用于字符串值。

## 自检

`make test` 覆盖：README 示例、Vapor 编译路径、VDOM 路径、事件驱动重渲染、
颜色降级、SGR、表达式与 exprtk 求值、Unicode 归一化/字素/宽度、JSON 与二进制编解码、
`.or` JSON IR 校验与零编译加载、声明式多变体构建/切换渲染、宿主 VFS/包/配置、
响应式容器、App 快照与鼠标命中区、顶层门面、组件注册表、AutoTable、
i18n、Size、MouseEvent、IO 统计、R2 终端后端接入与 R3 组件覆盖硬编码 tag，
共 103 项断言；
`tests/test_expr_abi.c` 以纯 C99 运行 46 项表达式 ABI 断言，`tests/test_host_abi.c`
另跑 48 项 R2 断言（函数表尺寸/能力位、io/host 安装与 destroy 回滚、宿主服务进入
`{{ }}`、6 种格式往返、BASE64 二进制安全、SHA-256、`.or` 闭环、configure）。
`tests/test_app_abi.c` 另跑 49 项 R3 断言（函数表尺寸/能力位、App 完整生命周期、
组件注册与 ctx 访问器、JSON VNode 自定义 tag、错误渲染、destroy 回滚、插件注册/卸载
回滚）。`tests/test_graphic_abi.c` 另跑 70 项 R4 断言（函数表/能力位、caps 恒值/探测、
commit 五步顺序、四编码器形状、tmux 信封、DEDUP/replay、清理挂钩、`<Image>` halfblock）。
`tests/test_attr_abi.c` 再跑 76 项 R5 断言，`tests/test_attention_abi.c` 再跑 53 项 R6 断言，`tests/test_parallel_abi.c` 再跑 56 项 R7 断言，`tests/test_boundary_abi.c` 再跑 39 项 R8 断言
（边界补齐：epoch 同步切换点、budget 截断、HOST_CALL 真实 payload、写状态被拒、未知 kind UNSUPPORTED）；
R7 断言（修订契约、固定池、lane 饥饿、BIND_COST、epoch stale≠defer、deadline 有界、结果自带 status、视图扩列、
`worker_write_touches=0`、commit 五步不变、cost_hint 纯追加、drain 早于 fini）。
`make test_ctypes` 再以 Python ctypes 跑 303 项跨语言断言（自动加载 `build/libvapor.so`，可用 `VAPOR_LIB` 覆盖），
其中包含从 Python 注册组件并驱动完整一帧，以及 R4 的 caps/frame/graphic_render/`<Image>`、
R5 的 attr_apply/selector/attr_place/col_diff/AUTO/hybrid_diff/HYBRID、
R6 的 attention_install/focus/viewport/dirty_rows/frame/decisions/stats/carry、
R7 的 parallel_install/budget/task_submit/cancel/drain/stats/wait/take/results/trace、
R8 的 parallel_epoch_bump/epoch/state_write_touches/budget_deferred/host_calls/epoch_bumps、
R9 的 parallel_replay_drain/replay_applied/replay_dropped/cost_observe/cost_profile/effect_owner/effect_trace、
R10 的 scroll_install/apply/view/stats、term_misc_emit、reactive_diag、trace_sink_install/emit/history、frame_history、
R11 的 draw_install/cell/dirty_rect/layer/frame/compose/raw、graphic_create/destroy/query/list/count、probe_config_install/view。
