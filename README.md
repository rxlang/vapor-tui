# Vapor TUI（C++）

> Python 版 [Vapor](https://github.com/) 5.2.0 终端 UI 引擎的 **C++17 等价实现**。
> 零 Python 依赖、零包管理器，只用标准库 + POSIX 终端接口 + 随源码附带的 5 个单文件库。
> 同时提供 **纯 C ABI**（`libvapor.so`，269 个符号）与 **x-lang 原生包**（`@rxlang/vapor`）。

> **鼠标协议穿透修复**：开启 SGR 1006 追踪后保持 stdin 持久 non-ECHO，杜绝协议字节被回显成可见文本；
> 新增 `vapor_tty_raw` C ABI 与 `MOUSE_*` 派发接线，详见 [docs/MOUSE_INPUT.md](docs/MOUSE_INPUT.md)。

## 两种用法

### 1. 作为 C/C++ 库

```bash
git clone https://github.com/rxlang/vapor-tui.git && cd vapor-tui
make                           # build/libvapor.so（主产物）+ libvapor.a + 示例/测试
make test                      # 全套断言（C++ / C ABI / 表达式 / R1–R14 / 鼠标 pty，892 项）
make test_mouse_echo           # 真实 pty 验证 SGR 鼠标序列不被 ECHO 回显
make test_ctypes               # Python ctypes 跨语言实证（303 项）
make check_shared              # 纯 C 宿主只链接 -lvapor 的闭环验证
make install PREFIX=/usr/local # .so + 公共头 + vapor.pc
```

开发档可选：`make FAST=1`（-O0 冷构建最快）、`TRACE=1`（Clang -ftime-trace）、
`PCH=1`（预编译头）、`SANITIZE=1`（ASan/UBSan），详见 [docs/BUILD.md](docs/BUILD.md)。

```cpp
#include "vapor/vapor.hpp"
using namespace vapor;
ComponentSpec spec;
spec.with_data([](State&) -> VDict { return {{"n", Value(1)}}; })
    .tpl("hello {{ n }}").vapor_mode(true);
auto app = ui::create_app(ui::define_component(spec), {}, 40);
std::cout << app->render() << "\n";   // hello 1
```

### 2. 作为 x-lang 原生包（`@rxlang/vapor`）

把整个引擎编进桥接 `.so`，用 ABI 2 一键导出普通 C++ 函数，脚本里直接 `import`：

```bash
# CI 自动交叉编译多平台并发布；本地也可一站式构建
cd xen
xen pack build . --targets x86_64,i686,aarch64,armv7,aarch64-bionic,armv7-bionic \
    -o vapor-5.2.0.xe
xen install vapor-5.2.0.xe

# 只需单个平台时用单平台小包，显著减小下载体积
xen pack build . --single-platform=aarch64-bionic -o vapor-5.2.0-aarch64-bionic.xe
```

```python
# x 脚本
import vapor
print(vapor.vp_version())                        # 5.2.0
print(vapor.vp_render("hello {{ n }}", "n", "7")) # hello 7
print(vapor.vp_eval("1 + 2 * 3"))                 # 7
print(vapor.vp_width("中文ab"))                   # 6

# TTY 窄腰（终端生命周期 / 差分刷帧 / 键鼠 / resize）
vapor.set_autosize(False)
vapor.init(80, 24)
vapor.draw(["hello", "world"], "Title", "Footer")
key = vapor.getkey(0.1)                          # 方向键/SGR 鼠标/单字节
vapor.finish()
```

**全部导出函数**（ABI 2 一键导出，共 19 个）：

| 模块 | 函数 |
|---|---|
| 引擎层 | `vp_version` `vp_tui_version` `vp_render` `vp_eval` `vp_strip` `vp_width` `vp_md` `vp_paint` |
| TTY 窄腰 | `init` `finish` `set_autosize` `mouse` `cols` `rows` `draw` `pad` `clip` `beep` `getkey` |

- 引擎层 8 个函数在 `vapor` 模块。
- TTY 窄腰 11 个函数**同时**注册到 `vapor` 和 `vaportui` 两个模块——原配套
  `vaportui` 包已并入本包，装好 `@rxlang/vapor` 后 `import vaportui` 的旧脚本无需改动
  （加载 `vapor.so` 后两个模块都可用）。`draw(list, title, footer)` 直接接收 x 列表，
  走 ABI 2 容器直达，无需手工拼行。

本地包管理：`xen list` 列出已安装包，`xen remove vapor` 卸载。

> 原生包依赖 x-lang 的 `native:true` + 自定义 Makefile 编译能力（见
> [x-lang EXTENSION.md §8](https://github.com/rxlang/x-lang/blob/master/docs/api/EXTENSION.md)）。
> `xen/abi/` 随仓库附带 ABI 头，构建不依赖 x-lang 源码树。

## 能力一览

- **模板与响应式**：`{{ }}` 插值、`v-if`/`v-for`、`:bind`、`@event`、`v-model`；`ref`/`computed`/`effect`/`State`
- **渲染**：22 个内置组件、SGR 样式、双缓冲差异重绘、Termux 鼠标探测
- **扩展 ABI（R1–R14）**：宿主注入、IO/终端后端、App 控制面、图形意图旁路、属性选择器、注意力、并行池、多平台 .so 打包
- **数据/文本**：JSON/CBOR/MessagePack/UBJSON、Unicode 归一化、exprtk 数学表达式、Markdown
- **`.or` 预编译 IR**：与 Python 版双向互通的纯 JSON 格式

## 文档

- [完整技术文档（模块映射 / ABI 演进 / 渲染管线 / 构建 / 自检）](docs/README_FULL.md)
- [鼠标协议穿透修复（根因 / 持久 raw / pty 回归）](docs/MOUSE_INPUT.md)
- [架构总览（10 张视图）](docs/ARCHITECTURE.md)
- [构建与目录布局](docs/BUILD.md)
- [编译优化复核（Clang / PCH / exprtk 裁剪 / gold / sanitizer）](docs/COMPILE_OPT.md)
- [修订纵览（R4 → R14 十一轮）](docs/REVISION_HISTORY.md)
- 各修订规范：`docs/R4_ABI.md` … `docs/R14_ABI.md`

## CI

GitHub Actions 矩阵自动构建 **glibc**（x86_64 / aarch64 / armv7 / i686）与 **bionic**（aarch64 / armv7，供 Termux / Android）的桥接 `.so`，
跑全套测试后打包成全平台 `.xe` 与 6 个单平台小包，发布到 rolling release 并同步 registry。

## 许可

MIT（见 [LICENSE](LICENSE)）。第三方库声明见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。
