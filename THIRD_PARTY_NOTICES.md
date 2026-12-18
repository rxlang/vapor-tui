# 第三方声明

vapor-tui 源码附带以下第三方库（见 `third_party/`），各自许可如下。vapor 本体为 MIT（见 `LICENSE`）。

| 库 | 版本 | 用途 | 许可 |
|---|---|---|---|
| nlohmann/json | 3.12.0 | JSON 与二进制编解码、`.or` IR | MIT |
| exprtk | — | 数值表达式求值 | CPL 1.0 |
| utf8proc | — | Unicode 归一化、大小写、字素、字符宽度 | MIT（含 Unicode 数据许可） |
| utf8cpp | 4.0.6 | UTF-8 校验与 UTF-16 互转 | Boost-like |

`xen/abi/abi.h` 与 `xen/abi/abi2.h` 来自 [x-lang](https://github.com/rxlang/x-lang)（MIT），
用于 `@rxlang/vapor` 原生包的 ABI 2 桥接层。
