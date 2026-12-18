# 用两篇编译优化指南复核本项目：Clang、PCH 与「还能优化吗」

参考：

- 《GCC 编译优化指南》（博客园）：`CFLAGS/CXXFLAGS/LDFLAGS` 分工、`-O2` 已启用绝大多数安全优化、`-O3`/`-march`/LDFLAGS、以及「优化适可而止」的忠告。
- 《C++ 项目编译优化：记一次提速 60% 的实践》（知乎）：`-ftime-trace` 量化、按 `Title × detail` 聚合找复杂头、**反向依赖**找增量编译瓶颈、前向声明移除头依赖、`-E` 验证、C++20 modules。

**结论先行**：把两篇的方法论原样套到本项目，得到的是「**知乎文那刀在这里没有可砍的对象**」。
本项目没有「被多数 TU 依赖、单次处理几十秒的巨型头」，瓶颈结构完全不同；
Clang 在本沙盒装不上，PCH 实测净收益可疑。真正剩下的优化空间在**链接侧的收尾**，
以及把 Clang 剖析能力做成可选项，而不是再动编译器 flags。

---

## 1. 知乎文方法在本项目的复现

### 1.1 反向依赖聚合（用现有 `-MMD` 的 `.d`）

38 个 TU、45 个不同头，被最多 TU 依赖的：

| TU 数 | 大小 | 头 |
|---|---|---|
| 36 | 2.7K | `value.hpp` |
| 26 | 2.7K | `util.hpp` |
| **23** | **100.0K** | **`expr_abi.h`** ← 唯一的「大」头 |
| 18 | 1.2K | `json_ir.hpp` |
| 17 | 7.5K | `reactive.hpp` |
| 17 | 1.1K | `abi_handles.hpp` |

加权成本（TU 数 × 头大小）前四：`expr_abi.h` 2.2 MB·TU、
`exprtk.hpp` 1.6 MB·TU（**仅 1 个 TU**）、`json.hpp` 0.9 MB·TU（**仅 1 个 TU**）、
`stb_image.h` 0.3 MB·TU（**仅 1 个 TU**）。

对照知乎文的案例：`xxx_data.h` 单次处理 28s、被多数 TU 依赖，`include_pb_xxx.h` 17s。
本项目最大的 `expr_abi.h` 单独编译 `-fsyntax-only` **只要 0.6s**，
三个单文件库各只被一个 TU 引用，且 `exprtk.hpp` 已在上一轮裁掉字符串/循环能力
（编译 57→49s，对象 17→15M）。**不存在「单次耗时长 × 处理次数多」的象限**。

`expr_abi.h` 的 100K 里：268 行 `VAPOR_API` 声明、911 行「code」（主要是
`struct vapor_abi` 的 229 个函数指针字段）、242 行注释、77 个宏、68 个 typedef。
它大但不难解析——纯 C 结构体与函数原型，没有模板。

### 1.2 阶段耗时剖析（GCC `-ftime-report` 等价物）

```
phase parsing          : wall  9.41s (95%)
  preprocessing        : wall  8.73s (88%)   ← 读头/IO 主导
  template instantiation: user 0.38s (51%)   ← CPU 主导
phase lang. deferred   : wall  0.39s
```

实测固定门槛：`expr_abi.h` 单头 0.6s；典型 STL 集 + 公共头 **3.8s**；
普通 TU 6~10s；`numeric.cpp`（exprtk）57s。

也就是说，即使把 `expr_abi.h` 从 23 个 TU 里彻底前向声明掉，
收益上限 ≈ `0.6s × 23 ≈ 14s` 串行量，3 核并行约 **5s**，
代价是改动 13 个 `*_ext.hpp` 公共头 + 若干实现文件、且要拆动 C ABI 稳定头。
**投入产出比不成立**——这正是博客园文「优化适可而止」的具体版本。

### 1.3 拆头方案为何放弃

曾评估把 `expr_abi.h` 拆成 `vapor_abi_types.h`（0~789 行，45K：宏/opaque typedef/
状态码/40 个描述符 struct）+ 主头（790~1671 行，50K：函数表 + `SIZE_Rn` + 268 个声明），
让 13 个 `*_ext.hpp` 只 include 小头。技术上可行（`-E` 可验证 C 宿主预处理结果等价），
但：

- ext 头用到的 `vapor_attr_bits_t`、`vapor_attr_span_t`、`vapor_col_stats_t` 等是**值类型**，
  不能用前向声明，必须吃下 45K 的类型头；
- `fill_rN(vapor_abi_t&)` 只需不完整类型，但 `VAPOR_ABI_SIZE_Rn` 宏依赖完整 `vapor_abi_t`；
- 净收益约 55K/TU × 13 TU = 串行几秒，却把「C ABI 头是稳定契约」这条红线从
  「单文件字节兼容」变成「多文件布局兼容」，install / ctypes / 第三方插件都要跟着改。

**判定：不做。** 知乎文的刀要砍的是 28s 的头，本项目最贵的头 0.6s。

---

## 2. Clang

### 2.1 本沙盒装不上（硬限制）

```
clang / clang++ / clang-1x / ld.lld / lld / mold：均未安装
g++ 11.4.0 (Ubuntu), GNU ld 2.38, ld.gold 可用
apt-get update：E: The repository ... does not have a Release file
apt-get -s install clang：E: Unable to locate package clang（且需 root）
apt.llvm.org：HTTP 403
```

因此 `-ftime-trace` 火焰图、`clang++` 与 GCC 的编译速度对比、lld 链接对比，
**本环境均无法实证**，下面不编造数字。

### 2.2 已落地为可选项（在有 Clang 的机器直接可用）

```bash
make CXX=clang++ CC=clang TRACE=1 clean
make CXX=clang++ CC=clang TRACE=1       # build/pic/*.json 火焰图
make trace_report                        # 知乎文式聚合
```

`Makefile` 用 `IS_CLANG` 判定，`TRACE=1` 时加 `-ftime-trace`；非 Clang 时给警告并忽略，
不破坏 GCC 路径。`tools/trace_report.py` 输出三张表：

1. 各 TU `ExecuteCompiler` 耗时降序（找最慢编译单元）；
2. 按 `name × detail` 聚合总耗时降序（知乎文的核心指标，找被反复处理的复杂头）；
3. `Source` 类头的反向依赖（读 `.d`），并打印 `trace_source` 累计耗时。

末尾提示用 `-E` 确认依赖是否真的移除。CMake 侧对应 `-DVAPOR_TRACE=ON`
（`CMAKE_CXX_COMPILER_ID MATCHES "Clang"` 时生效）。

`CXX`/`CC` 本来就是 `?=`，`make CXX=clang++` 会贯通所有编译规则、
`IS_CLANG` 判定、PCH 分支与缓存 key（完整命令行进 key，自动隔离两套编译器的对象）。

---

## 3. 预编译头 PCH

**严谨验证过命中**（`-H` 输出 `! /.../pch2.hpp.gch`，不是猜的）：

| 项 | 实测 |
|---|---|
| PCH 生成 | 21.9s，产物 **56M** |
| `util.cpp` 无 PCH | 11.3s / 12.1s（两次） |
| `util.cpp` 有 PCH | **9.6s**（≈15%） |
| 上一轮独立抽样 | 6.7→6.1s（9%），PCH 56M |

问题不在命中率，而在**净账**：

- 生成 22s 的 PCH 要先付，且它把 `-include ...` 塞进所有 38 个 TU 的命令行 →
  内容哈希缓存 key 全变，首次 38 个全 miss；
- 56M PCH 会吃掉 `build/.cache` 的 512MB 预算（当前 102M，其中两份 15M 级对象占大头）；
- 15% 只作用在「前端预处理」，而 `preprocessing` 里大头是 STL 集（3.8s），
  `expr_abi.h` 只 0.6s；PCH 覆盖的正是已经不贵的部分。

**判定：默认关闭**，但做成可选项以便用户在自己机器（尤其 Clang + 更大项目规模）复核：

```bash
make PCH=1          # GCC 用 -x c++-header 生成 .gch + -include
make CXX=clang++ PCH=1   # Clang 用 --precompile 生成 .pch + -include-pch
cmake -DVAPOR_PCH=ON     # CMake >=3.16 用 target_precompile_headers，自动处理两者差异
```

**决定性净账（同段 A/B，gold 优化后）**：

| 场景 | 耗时 | 缓存 |
|---|---|---|
| 默认路径 `clean && make` | **121s** | 38 命中 / 0 miss |
| `PCH=1 clean && make`（**冷**，PCH 首次生成 + 命令行全变） | **309s** | 1 命中 / 37 miss |
| `PCH=1 clean && make`（**热缓存**） | **137s** | 38 命中 / 0 miss |

即使缓存全热，PCH 仍比默认慢 16s（56M `.gch` 的生成与复制成本 > 38 个 TU 省下的前端时间）。
至此 PCH 在本项目是**净负收益**，默认关闭是唯一合理选择；保留开关只为在更大规模、
Clang 或不同 IO 特征的机器上复核。`PCH=1` 路径已实跑全量构建与 `make test`（见 §5）；
`clean` 会删 `build/pch/`，
`FLAGS_STAMP` 纳入 `PCHFLAGS`，切换开关会正确触发重编而不误判缓存。

---

## 4. 博客园文的 flags：逐个复核

| 选项 | 本轮实测 | 判定 |
|---|---|---|
| `-O3` | `util` 11.2→12.0s，`app` 10.8→11.4s（**变慢 5~8%**） | 不采用；`-O2` 已启用绝大多数安全优化，且本项目瓶颈是 IO/链接不是运行时算力 |
| `-O2 -march=native` | `util` 11.2→11.9s（变慢） | 不采用；部署机 CPU 不确定，还会破坏缓存可移植性 |
| `LDFLAGS` 常被忽视 | 上一轮已用 `ld.gold` + `--threads` + `--gc-sections` + `-Wl,-s`，全量构建 225→121s | **已做完**，是本系列收益最大的一刀 |
| `-flto` / LTO | 未实测（会把链接拖回 bfd 时代，与刚优化的 100s 直接冲突） | 明确不做 |
| C++20 modules | 需重写 38 个 TU 的 include 为 import、改构建图，且 GCC 11 支持不完整 | 远超收益，不做 |
| 变量分工 | 本项目 `CXXFLAGS/CFLAGS/LDFLAGS/ABIFLAGS/PICFLAGS/NUMERIC_TRIM` 各自归位，未把优化选项塞进 `CXX` | 已符合该文建议 |

博客园文开头那句忠告在这里应验了：**「使用编译器优化得到的小幅度性能提升，与它带来的风险相比微不足道」**。
本项目连续两轮真正拿到数量级收益的，是链接器与缓存正确性，不是编译器 flags。

---

## 5. 验证

```
默认路径零变化：make（无改动）→ 0 行输出、0 次 launcher
make             → gold 链接器，268 导出
make test        → 872 项全过
make test_ctypes → 303 项全过
make check_shared → OK
make TRACE=1 -n  → 非 Clang 时仅警告，不报错
make PCH=1       → 生成 build/pch/vapor_pch.hpp.gch，全量构建 + make test 通过
make trace_report → 无 json 时给出正确提示
```

`docs/BUILD.md` 负责 R12 布局 / 缓存 / 链接优化；本文负责「还哪些优化可做、为何不做」。
两份文档的实测数字都标注了场景，不与不同时段的绝对值直接比较（沙盒 IO 波动可达 2×）。

---

## 6. 真正还剩下的空间（按性价比）

| 优先 | 刀 | 预估 | 障碍 |
|---|---|---|---|
| P1 | 3 个 C++ 示例不再链接 25M `.a`（如第二套不 hidden 的 PIC 对象组成的 `libvapor_cxx.so`） | 省 3×~10s 链接 | 编译量翻倍 + 新增交付物，与「C++ 内部符号不导出」的设计取舍冲突 |
| P2 | 24 个纯 C 测试合并为单一可执行文件 | 省 ~24×1.7s 链接 | 破坏测试隔离与 dlopen 插件路径（上一轮已评估不做） |
| P2 | 真 `ccache`（若部署机有） | 比自制脚本更快，且支持预处理展开 | 本沙盒无，但 `USE_CCACHE=/path` 已预留 |
| P3 | 装 Clang + lld 后复核 `-ftime-trace` / lld 链接 | 未知，需实证 | 本环境无权限 |

**一句话**：两篇文章给的方法论是对的，但套到这个 37 TU、2 万行、单一巨型头只值 0.6s 的
项目上，结论是「**别再优化编译了**」。可选项已经铺好，等有 Clang 的机器再量化；
默认路径保持 `-O2` + gold + 双模式缓存，是最稳的状态。

---

## 7. 第二批五篇复核（编译速度侧 × 生成代码质量侧）

第二批材料：

| 文档 | 主题 | 属哪一侧 |
|---|---|---|
| CSDN《Code::Blocks 编译优化：解决 C++ 项目编译缓慢的 6 大方案》 | 依赖组织 / PCH / 杀软扫描 / 优化级别 / Linking 卡顿 | 编译速度 |
| CSDN《C++ 模板实例化优化实战：提升编译效率 70%》 | `extern template`、集中实例化、Concepts、`if constexpr` | 编译速度 |
| 腾讯云《【C++ 函数模板】模板参数推导、实例化策略与编译优化》 | 隐式/显式实例化、AST、重复实例化、类型擦除 | 编译速度 + 原理 |
| LabEx《如何管理 STL 头文件编译问题》 | 最小化包含、前置声明、IWYU、头文件保护、拆大头 | 编译速度 |
| OI Wiki《编译优化》 | as-if、常量折叠、DCE、LICM、PGO、SIMD、UB、sanitizer | **生成代码质量** |

先分清这一层：OI Wiki 讲的「编译优化」是**编译器对产出代码做的变换**，不是「让编译变快」。
把它和前四篇混着读会得出错误的行动项。下面按文档逐条给本项目的实测结论。

### 7.1 Code::Blocks 六大诱因

> 该文可见部分列了 5 项（1.1~1.4 + Linking 卡顿），第 6 项在付费墙后，**未纳入复核**。

| 文中诱因 | 本项目实证 | 判定 |
|---|---|---|
| 1.1 组织不合理 → `g++ -M main.cpp` 验证依赖，改一头全项目重编 | 已有 `-MMD -MP` + `tools/trace_report.py` 反向依赖（比单次 `-M` 更强）；上一轮 `touch include/vapor/r14_ext.hpp` 实测**只重编 4 个 TU**（依赖数 9/17/23/12），38 TU 里没有「改一头全炸」 | 已具备且健康 |
| 1.2 PCH 配置不当（Boost.Asio 案例 4m12s→1m38s） | 上一轮严谨确认命中（`-H` 输出 `! ...gch`），但净账：默认 121s / PCH 冷 309s / PCH 热缓存 **137s** | **已做且实测净负收益**，默认关 |
| 1.3 杀软实时扫描 .o/.exe（占 30%） | 本沙盒 Linux 无 Defender。找到**同构物**：缓存脚本 `all` 模式每次 `cat` 全部 41 个头（2.97 MiB，含 1.6M exprtk / 931K json）算 key。实测 38× 全量读+hash **1.765s**、单次 `sha256sum` 1.4s；且 `all` 只在 clean 后首轮出现（`.d` 复制回来即走 `exact`），3 核下上限约 2s | 加 digest 缓存层收益 < 2s，复杂度不值，**不做** |
| 1.4 Debug 用 -O3 致编译时间指数增长 | `-O3`/`-march=native` 实测编译变慢 5~8%；`-O0` 对普通 TU 省 10~15%、对 `numeric.cpp` 省 54%（57→26s）。`FAST=1` 开发档已落地 | 已落地 |
| Linking 阶段一动不动 | 上一轮 `ld.gold` + `--threads` + `--gc-sections` + `-Wl,-s`：全量构建 **225→121s** | 已解决，本系列最大一刀 |

该文的「六大方案」里有四条在本项目**已经是完成态**，剩下两条（杀软、第 6 项付费墙）不适用。
这正是它自己第 1 节说的「先系统性排查再动手」，而不是照单抓药。

### 7.2 CSDN 模板实例化 70% + 腾讯云函数模板原理

两篇指向同一现象：**隐式实例化让每个 TU 各生成一份模板代码**。先量化本项目是否落在同一个象限：

```
weak/template 符号总数 33943，不同符号 24676（重复约 27%）
重复最多：
  81 TU  std::_Sp_counted_ptr_inplace<std::map<std::string, vapor::Value>, ...>::~...()
  72 TU  std::_Sp_counted_ptr_inplace<std::vector<vapor::Value>, ...>::~...()
  68 TU  vapor::Value::~Value()
  56 TU  std::vector<std::string>::~vector()
GCC -ftime-report：template instantiation 占 user 51%、wall 5%
```

现象确实存在。于是按腾讯云文给的 `extern template` 声明 + 集中显式实例化做**隔离实验**：

| 样本 | 无 extern | 加 extern | 收益 | weak 变化 |
|---|---|---|---|---|
| 最小 TU（只用 `value.hpp`） | 4843ms | **3601ms** | **26%** | 8→6 |
| 真实 TU `util.cpp` | 8969ms | 7984ms | 11% | 206→**204** |

最小 TU 的 26% 很漂亮，但真实 TU 只少 2 个 weak 符号——因为重复的大头是
`std::_Sp_counted_ptr_inplace<...>` 这类 **libstdc++ 内部模板**，`extern template class
std::vector<...>` 覆盖不到它们；而 `wall 5%` 说明模板实例化不是墙钟瓶颈
（预处理 IO 占 wall 88%）。按 38 TU × ~1s / 3 核算，收益上限约 **13s**。

代价却是：改 `value.hpp`（所有 38 个 TU 命令行不变但内容变 → 缓存全 miss）、
新增集中实例化 TU、`-fvisibility=hidden` 下显式实例化的符号解析要重新验证 .so/.a/ctypes 三条路径。

**判定：不做。** CSDN 文的 70% 来自「数十万行、上百文件重复实例化同一核心模板类」
（它自己的 `matrix_inst.cpp` 案例）；本项目 37 个 cpp、约 2 万行，且最重的模板
`exprtk` / `json.hpp` / `stb_image.h` **各只在 1 个 TU 展开**（上一轮已裁掉 exprtk 的字符串/循环能力）。
全仓 `enable_if` / `std::is_same` / 手写函数模板 **0 处**，C++20 Concepts、
`if constexpr`、CRTP、标签分发这些编译期分支技术没有作用对象——R13 的
`vapor_parser_provider_t` 是函数表，不是模板元编程。腾讯云文列的
「显式实例化 / 类型擦除 / 前置声明」在本项目分别对应：无集中实例化 TU、
`std::function` 已在用、前一轮评估过拆头收益 5s 不值。

### 7.3 LabEx STL 头文件管理

| 建议 | 本项目 | 判定 |
|---|---|---|
| 头文件保护 | 35 个 `.hpp` 全 `#pragma once`；`expr_abi.h` 用 `#ifndef VAPOR_EXPR_ABI_H`（纯 C 头更合适） | 已符合 |
| 只包含必要头 / IWYU / 前置声明 | 粗扫出 **31 个可疑未使用 include**（`<algorithm>`/`<sstream>`/`<cstring>` 居多）。正则不可靠（可能漏掉不带 `std::` 的用法与传递依赖），实测收益上限 2~4s，却要改 31 处 + 全量重编验证 | **不做**，记录为候选 |
| 拆分大头文件 | 前一轮已评估 `expr_abi.h` 拆 45K 类型头 + 50K 主头，净收益约 5s，破坏「C ABI 单文件稳定契约」 | 不做 |
| 显式模板实例化解决链接错误 | 本项目无模板未定义引用错误；872 项断言 + 268 导出符号全通 | 不适用 |
| `-O3 -march=native -flto` | `-O3`/`-march` 编译变慢；`-flto` 与刚拿到的 gold 100s 收益直接冲突 | 不做 |
| 循环依赖 / 多重定义 | 无（`-MMD` 依赖图 + 268 个符号单一定义） | 已具备 |

### 7.4 OI Wiki：生成代码质量侧

| 文中机制 | 本项目 | 判定 |
|---|---|---|
| 常量折叠 / DCE / LICM / 强度削减 / SCEV / 自动向量化 | `-O2` 已启用；该文明确「开 O2 后 `inline` 完全多余、`register` 被忽略、手写移位不必优于 `x*2`」 | 不做手写优化，符合该文建议 |
| 冷热分离 / `[[likely]]` / `__builtin_expect` / PGO | C++17 无 `[[likely]]`；PGO 要两轮编译 + 训练运行，与 121s 链接侧收益冲突；872 项断言未显示运行时热点 | 不做 |
| `__restrict` 辅助向量化 | 需先有热点剖析与指针别名论证，无证据 | 不做 |
| 内联代价模型 / 强制 inline | 全仓无 `always_inline` | 已符合 |
| Clang 向量化更激进 | 本沙盒无 Clang（上一轮已记硬限制） | 待有 Clang 的机器 |
| **UB 假设与 Sanitizer** | 该文建议本地用 ASan/UBSan 排查 UB；872 项断言全过不等于无 UB | **唯一落地项**，见下 |

### 7.5 本轮实际落地：`SANITIZE=1`

```bash
make SANITIZE=1 clean && make SANITIZE=1 && make SANITIZE=1 test
```

- 全量给编译与链接加 `-O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined`；
  `STRIP` 自动置 0（保留诊断符号）；`FLAGS_STAMP` / `LINK_STAMP` 纳入 `SANFLAGS`，切换档位正确触发重编重链。
- `test` 的 14 条命令统一加 `RUNNER`，用 `LD_PRELOAD=$(gcc -print-file-name=libasan.so)`
  解决「ASan runtime does not come first in initial library list」（静态对象与 dlopen 插件混链时的已知坑，
  隔离实验先复现再用 LD_PRELOAD 修掉）；`ASAN_OPTIONS=detect_leaks=0`、
  `UBSAN_OPTIONS=print_stacktrace=1` 由 make 导出。
- 默认路径**完全不变**：`SANITIZE=0` 时 `SANFLAGS`/`RUNNER` 为空，不产生任何额外命令行参数。

**实测**（3 核 / 4.3Gi）：

| 项 | 结果 |
|---|---|
| 首次尝试 `-j3` 全量插桩 | 309s 后 `cc1plus` 被 **OOM kill**（`numeric.cpp` 的 exprtk 15M 模板对象 + ASan 插桩） |
| 降为 `-j1` 重试 | 195s 后**仍被 OOM kill**（单进程峰值已超可用内存） |
| 最终方案：`numeric.cpp` 不插桩、其余 37 TU 全量插桩 | 构建 **303s** 成功，`.so` 带 41 个 `__asan` 相关符号 |
| `make SANITIZE=1 test` | **872 项全过，13s**，ASan / UBSan **0 条报告** |
| 产物 | `.so` 197M、`.a` 349M（插桩 + `-g`，仅开发档，不进交付包）；`.so` 仍只有 268 个 C ABI 导出 |

因此 `SANITIZE=1` 时并行度自动降为 1，`numeric.cpp` 用不插桩的普通对象混链
（ASan 允许未插桩对象），其余 37 个 TU 仍全覆盖。切档会改变全部命令行，
内容哈希缓存首次全 miss 属预期一次性成本；缓存上限 512MB 可容纳这一档的 178M。

这是「生成代码质量侧」唯一能不碰 ABI、不碰七调用点红线就新增的能力，
而且它买的是**正确性**，不是编译速度——这点要在读 OI Wiki 时保持清醒。

> 边界：`make SANITIZE=1 test_ctypes` 会把插桩 `.so` 加载进未插桩的 Python，
> 同样需要外部 `LD_PRELOAD`；ctypes 跨语言档与 sanitizer 档不组合使用。

### 7.6 五篇复核后的结论

**一句话**：前四篇（编译速度侧）的所有方法在本项目都**已落地或实测不适用**；
第五篇（OI Wiki）讲的是另一件事，从中只取了 sanitizer 这一条正确性工具。

| 类别 | 数量 | 代表 |
|---|---|---|
| 已经是完成态 | 5 | 依赖图、PCH 评估、`FAST=1`、gold 链接、头文件保护 |
| 实测收益不足而明确不做 | 8 | `extern template`（真实 TU 11%）、IWYU 31 处、拆 `expr_abi.h`、digest 缓存、`-O3`/`-march`/`-flto`、PGO、`__restrict`、合并 C 测试 |
| 环境不适用 | 3 | Clang/ftime-trace 实跑、lld/mold、杀软扫描 |
| **本轮新增** | 1 | `SANITIZE=1` 开发档（37/38 TU 插桩，872 项断言下 ASan/UBSan 零报告） |

默认路径仍是 `-O2` + `ld.gold` + 双模式内容哈希缓存 + 268 个 C ABI 导出，
`make test` 872 项 / `make test_ctypes` 303 项。连续三轮优化拿到数量级收益的始终是
**链接器与构建图**，不是编译器 flags 或模板技巧——这跟第二批五篇里「先量化再动手」
「优化适可而止」的方法论是一致的，只是量化结果指向了不同的刀。
