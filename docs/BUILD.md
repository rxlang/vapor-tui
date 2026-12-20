# 构建系统：R12 布局 + 本轮优化（缓存正确性 / exprtk 裁剪 / 开发档）

**不动 ABI**：`ABI_VERSION` 恒为 1、`VAPOR_ABI_REVISION=14`、函数表尺寸
`VAPOR_ABI_SIZE_R14=2152`、能力位 32 位已用满（269 个导出符号）。
本文件只描述工程侧：目录布局、编译缓存、共享库主产物，以及 R14 之后的一轮构建优化。

上游：`docs/REVISION_HISTORY.md`（R4→R14 主线）、`docs/ARCHITECTURE.md` 视图 8（构建拓扑）、
`docs/COMPILE_OPT.md`（Clang / PCH / 前向声明 / -O3 的复核与「为何不做」）。

---

## 0. 决策清单

| 决策 | 做法 | 收益 |
|---|---|---|
| **目录统一**（R12） | 一切产物进 `build/`：`pic/*.o`、`pic/*.d`、`.cache/`、`libvapor.so`、`libvapor.so.1`、`libvapor.a`、全部示例/测试/插件、`vapor.pc` | 源码树只剩 `src/ include/ examples/ tests/ docs/ tools/ third_party/` 与 4 个顶层文件 |
| **共享库主产物**（R12） | `libvapor.so` 默认生成，`soname=libvapor.so.1`，只导出 `VAPOR_API`；只编译**一套** `-fPIC` 对象同时供 `.so` 与可选 `.a` | 冷构建编译量减半 |
| **缓存正确性修复** | key 改为「精确依赖头内容」，并堵住漏掉 36 个 `.hpp` 的洞 | 改内部头不再静默拿到过期 `.o` |
| **exprtk 裁剪** | `numeric.cpp` 独立规则，禁用字符串/循环/return/comment/大小写等能力 + 单独分节 | 编译 57→49s，对象 17→15M |
| **gc-sections** | `.so` 与 C++ 示例链接加 `-Wl,--gc-sections` | 回收残余模板段 |
| **开发档 `FAST=1`** | `-O0` + 跳过 `.a` 与 C++ 示例，只产 `.so` 与纯 C 产物 | 冷构建少 4.5s `ar` + 3×11s 静态链接 |
| **默认并行度** | 未指定 `-j` 时自动 `-j$(nproc)` | 3 核机器不再默认按 4 核调度 |

**为什么 C++ 示例仍链接 `.a`**：`hello`/`demo`/`test_core` 用的是 C++ 内部 API
（`vapor::ui::define_component`、`vapor::App::render` 等），而 `.so` 以
`-fvisibility=hidden` 只导出 269 个 C ABI 符号——这是刻意的：C ABI 才是稳定契约，
C++ 内部符号不承诺导出。所以 `make` 同时产出 `.a` 供它们链接，
`make static` 是单独构建 `.a` 的入口。

---

## 1. 目录布局

```
vapor_c++/
├── Makefile  CMakeLists.txt  README.md
├── src/ include/ examples/ tests/ docs/ tools/ third_party/
└── build/                     ← 唯一产物目录（可整个删掉）
    ├── pic/*.o, *.d           单一 PIC 对象集（.so 与 .a 共用）
    ├── .cache/                内容哈希缓存（clean 保留）
    ├── libvapor.so            ★ 主产物
    ├── libvapor.so.1          soname 软链
    ├── libvapor.a             可选静态库（C++ 内部 API 示例用）
    ├── hello demo test_core   C++ 示例/测试（链接 .a）
    ├── app_host ... test_r14_abi   纯 C 示例/测试（链接 .so）
    ├── examples/modules/*     R14 跨文件资源（源码树，非产物）
    ├── vapor_demo_plugin.so / vapor_component_plugin.so
    ├── vapor_check_shared     只链接 -lvapor 的验证宿主
    └── vapor.pc               pkg-config 元数据
```

纯 C 产物都在 `build/` 内，因此链接时统一带 `-Wl,-rpath,'$ORIGIN'`，
运行时就地找到 `libvapor.so`，不需要 `LD_LIBRARY_PATH`。

---

## 2. 编译缓存（本轮重点）

```make
USE_CCACHE ?= $(shell command -v ccache 2>/dev/null)
# 有 ccache → LAUNCHER=ccache
# 无 ccache → LAUNCHER=bash tools/vapor-cache.sh
# make USE_CCACHE=none 可完全关闭
```

`tools/vapor-cache.sh` 用法与 ccache 一致（`<compiler> <args...>`），只缓存
「编译成单个 `.o`」的调用，链接与无 `-o` 的调用直接透传。

### 2.1 旧版缺陷（已修）

旧 key 只吃 `include/vapor/*.h` + `third_party/*.h`，**共 4 个文件**，
而 `-MMD` 生成的 `.d` 显示平均每个 TU 依赖 9 个头（中位 9、最多 22），
其中绝大多数是 `.hpp`。复现过的后果：

```
touch include/vapor/sgr.hpp   # make 因 .d 判定需重编
→ launcher 输出 cache-hit     # 返回未包含该头改动的旧 .o
```

即**改内部头会静默拿到过期对象**。此前各轮都同时改了 `expr_abi.h`（在旧 key 里），
把这个洞盖住了。

### 2.2 双模式 + 双写别名

```
key = sha256(编译器版本 + 完整命令行 + 源文件 + MODE + 每个依赖头文件内容)
```

- `.d` 存在 → **`exact` 模式**：只把 `-MMD` 实际列出的头文件内容进 key。
  改无关头不会让该 TU 重算（精确依赖，替代旧版「全头整体进 key」的假 miss）。
- `.d` 不存在（首次 / `make clean` 后） → **`all` 模式**：全部公共头
  （`include/vapor/*.h*` + `third_party/*.h*`，含 36 个 `.hpp`）进 key，兜住正确性。
- 编译成功时**两种模式互为别名双写**（硬链接，不复制 15M 级大对象），
  命中会把缓存的 `.d` 一并复制回 `build/pic/`。因此 `clean` 删掉 `.d` 后走 `all`
  模式仍能命中，且下一次又回到 `exact` 模式——闭环，无需额外预处理扫描。

曾评估 `-MM` 预扫描求首次依赖：实测每个 TU 额外 4~5.6s（预处理成本几乎等同编译），
故放弃；双模式用「口径自洽 + 别名」拿到同样效果且零额外开销。

缓存上限改为**按字节总量**（512MB）或 400 条目，超过按时间删最旧 120 条。
旧版按 400 条目计数，2 份 `numeric.o` 级大对象就吃掉 33M。

---

## 3. exprtk 裁剪与 gc-sections

`third_party/exprtk.hpp` 是 1.6M 单头，全量模板实例化让 `numeric.o` 达 17M、
冷编译近 60s（单个占 `build/pic` 24M 里的 17M）。Vapor 的 `math_eval` 只用数值表达式，
因此 `Makefile` 给 `numeric.cpp` 一条**更具体的独立规则**：

```make
NUMERIC_TRIM := -Dexprtk_disable_string_capabilities \
                -Dexprtk_disable_superscalar_unroll \
                -Dexprtk_disable_return_statement \
                -Dexprtk_disable_break_continue \
                -Dexprtk_disable_comments \
                -Dexprtk_disable_caseinsensitivity
NUMERIC_SECT := -ffunction-sections -fdata-sections
$(PICD)/numeric.o: src/numeric.cpp | $(PICD)
	$(LAUNCHER) $(CXX) $(CXXFLAGS) $(NUMERIC_TRIM) $(NUMERIC_SECT) ... -c $< -o $@
```

实测：编译 **57→49s**，对象 **17→15M**。`.so` 与 C++ 示例链接加
`-Wl,--gc-sections` 回收分节后的残余模板段（导出符号数不变，268）。
缓存 key 含完整命令行，裁剪版 `numeric.o` 与其它 TU 自动隔离。

**评估但未采用**：
- 全 TU `-ffunction-sections`：实测 38 个对象编译 260s、`.so` 仅 12→11M 且链接 7→10s，
  收益小于开销；故只对 `numeric.cpp` 单独分节。
- thin archive (`ar rcsT`)：`ar` 4.5→1s、归档 26→3M，但 C++ 链接 **11→13s**
  （按需读盘不如 mmap 整包），故保留普通归档。
- PCH：生成 7s / 56M，`util.cpp` 仅 6.7→6.1s（9%），不值得。
- unity build / 链接缓存：破坏 `-MMD` 粒度与 rpath 一致性，不做。

---

## 4. 开发档与并行度

```bash
make FAST=1          # -O0/-g0，只产 .so + 纯 C 产物，跳过 .a 与 3 个 C++ 示例
make FAST=1 test     # 同上，跳过 test_core（它链接 .a）
```

`FAST` 只改变编译优化级别与构建范围，**不动 ABI、不动产物命名**；
发布档仍是默认 `make`。实测 `-O0` 对普通 TU 约省 10~15% 编译，
对 `numeric.cpp` 省约 54%（57→26s）；跳过 `ar` 与 3 次 11s 静态链接是更大的收益。

```make
ifeq ($(filter -j% j%,$(MAKEFLAGS)),)
  NPROC := $(shell nproc 2>/dev/null || echo 2)
  MAKEFLAGS += -j$(NPROC)
endif
```

命令行 `make -j4` 优先；本机 3 核时默认 `-j3`，避免超订。

---

## 5. 共享库

```make
$(CXX) -shared -Wl,-soname,libvapor.so.1 -Wl,--gc-sections -o build/libvapor.so $(PIC_OBJ) -ldl -pthread
```

- `VAPOR_ABI_BUILD` 让 `VAPOR_API` 展开为 `__attribute__((visibility("default")))`，
  配合 `-fvisibility=hidden`，动态符号表只有 C ABI（269 个 `vapor_*`）。
- `soname=libvapor.so.1` 对应 `ABI_VERSION=1`；`build/libvapor.so.1` 是软链。
- `make check_shared` 用 `examples/app_host.c` 只链接 `-Lbuild -lvapor`
  （rpath `$ORIGIN`）跑通，证明 `.so` 是完整交付物而非 ctypes 专用旁支。
- `make install PREFIX=...` 安装 `.so`、soname 软链、`include/vapor/expr_abi.h`、
  `lib/pkgconfig/vapor.pc`。

---

## 6. 常用命令

```bash
make                          # 全部产物（默认 -j$(nproc)）
make FAST=1                   # 开发档
make test                     # 892 项断言
make FAST=1 test              # 769 项（跳过 test_core 的 103 项）
make test_ctypes              # 303 项跨语言（自动加载 build/libvapor.so）
make check_shared             # .so 独立可用性
make static                   # 只产出 build/libvapor.a
make shared                   # 只产出 build/libvapor.so（默认已生成）
make install PREFIX=/usr/local
make clean                    # 删产物，保留 build/.cache
make distclean                # 删整个 build/
make USE_CCACHE=/path/to/ccache    # 指定 ccache
make USE_CCACHE=none              # 关闭缓存
make CXX=clang++ TRACE=1          # Clang -ftime-trace 火焰图（需有 clang）
make trace_report                 # 聚合 build/pic/*.json
make test_mouse_echo          # 真实 pty 验证鼠标序列不被 ECHO 回显
make PCH=1                        # 可选预编译头（默认关，见 COMPILE_OPT.md §3）
make SANITIZE=1 clean && make SANITIZE=1 && make SANITIZE=1 test   # ASan/UBSan 档（§7.5）
```

ctypes 脚本默认 `ROOT/build/libvapor.so`，可用 `VAPOR_LIB` 环境变量覆盖。

CMake 路径与 Makefile 的 `build/` 不冲突，用 `cmake-build/`：

```bash
cmake -S . -B cmake-build && cmake --build cmake-build && ctest --test-dir cmake-build
```

CMake 同样启用 `POSITION_INDEPENDENT_CODE`、hidden visibility、`VAPOR_ABI_BUILD`，
有 ccache 时自动设 `CMAKE_{C,CXX}_COMPILER_LAUNCHER`，并新增 `vapor_shared` 目标
（`OUTPUT_NAME vapor`、`SOVERSION 1`）；`numeric.cpp` 的裁剪宏与 gc-sections 已同步配置。

---

## 7. 验证

```bash
make clean && make           # 缓存全命中（双写别名闭环），零重编译
make test                    # 892 项断言全过
make test_ctypes             # 303 项全过
make check_shared            # OK
make FAST=1 clean && make FAST=1 && make FAST=1 test
```

交付 zip 排除 `build/`，只带源码、文档、构建脚本与工具；解压后 `make` 即可复现全部产物。

### 7.1 本轮实测（3 核 / 无 ccache / 无 cmake）

| 场景 | 结果 |
|---|---|
| 缓存格式升级后首次全量重编 | 37 miss + 1 hit，236s（一次性成本） |
| `make clean && make` | **38 命中 / 0 miss**，85s（全是链接，38 次均为 `all` 模式；该数字为**链接优化前**的 bfd 基线，优化后见 §8.1） |
| 增量 `make`（无改动） | 0 次 launcher 调用，0 stdout 污染 |
| 改 `include/vapor/r14_ext.hpp` 内容 | 4 个依赖它的 TU 全部 `exact` 模式 **miss 重编**（依赖数 9/17/23/12）；恢复后 4 命中 |
| `make FAST=1 clean && make FAST=1` | `-O0` 档冷构建 231s（37 miss）；**命中循环 38 命中 / 0 miss，71s**（发布档同场景 88s），`make FAST=1 test` **769 项全过** |
| 产物尺寸 | `.so` 12→**11M**，`.a` 26→**25M**，`numeric.o` 17→**15M**，导出仍 268 |
| 缓存体积 | 102M（512MB 上限内），大对象别名用硬链接不占额外空间 |

**关键结论**：双模式 + 别名双写把「clean 后零重编译」与「精确依赖」同时拿回来了；
旧版漏 `.hpp` 的静默过期对象缺陷已用 `.hpp` 内容探针实证修复。

---

## 8. 链接优化（R14 之后第二轮，不动 ABI）

缓存命中后链接是唯一开销：38 个 `.o`（24M）要产出 1 个 `.so`、1 个 `.a`、
27 个可执行文件、2 个插件。改造前用系统默认 `ld.bfd`，单线程、对 25M 归档
反复扫符号表，是全量重建的瓶颈。

### 8.1 同进程实测（3 核，同一时段连续跑）

> 沙盒 IO 负载波动会让绝对耗时出现 2× 以上差异，因此只比较**同一时段连续跑的 A/B**，
> 不与 §7.1 的历史数字直接对比。

| 链接类型 | bfd | gold | 加速 |
|---|---|---|---|
| `.so`（38 个 `.o` → 11M） | 31.2s | **3.7s** | **8.4×** |
| C++ 示例链接 25M `.a` | 36.2s | **11.2s** | 3.2× |
| C 测试链接 `.so` | 3.15s | **1.70s** | 1.85× |
| C++ `.a` 链接再加 `--threads` | 11.6s | **9.3s** | 1.25× |
| **全量 `make clean && make`（A/B 同段）** | **225s / 225s** | **121s / 126s** | **1.80×**（两轮稳定，省约 100s） |

### 8.2 四刀

```make
# 1. 自动探测 gold，无则回落 bfd；make LD=bfd 可覆盖
#    注意 make 内置 LD=ld，必须用 := 显式覆盖
LD := $(shell ld.gold --version >/dev/null 2>&1 && echo gold || echo bfd)
LDFLAGS := -fuse-ld=$(LD)
# 2. gold 默认 --no-threads；大归档符号预读多线程再省 ~20%
ifeq ($(LD),gold)
  LDFLAGS += -Wl,--threads
endif
# 3. 可执行文件剥符号表（产物约减半，链接耗时持平）
STRIP ?= 1   →   $(STRIPFLAGS) = -Wl,-s
# 4. 链接选项独立 stamp：切换 LD/STRIP 触发重链，不牵连 38 个 .o
LINK_STAMP := $(PICD)/.linkflags
```

`LDFLAGS` 应用到 `.so`、C++ 示例、纯 C 示例/测试、插件与 `check_shared` 全部链接点。
因为 stamp 是普通依赖且会进 `$^`，`.so`/`.a` 的链接命令显式用 `$(PIC_OBJ)` 而非 `$^`，
否则 stamp 文件会被当成目标文件传给 ld（已踩过并修掉）。

**产物变化**：`hello`/`demo` 11M → **6.9M**，`test_r14_abi` 等纯 C 测试 → **23K**；
`libvapor.so` 不剥符号（保留 269 个动态导出与诊断价值），`.a` 不变。
`make test` 872、`make test_ctypes` 303、`make check_shared`、8 个示例冒烟全部通过，
证明 gold 产出的 ELF 与 bfd 语义一致（dlopen 插件、ctypes、rpath `$ORIGIN` 均正常）。

### 8.3 评估但未采用

| 方案 | 实测 / 原因 |
|---|---|
| `mold` / `lld` | 环境未提供，不引入外部依赖 |
| `-Wl,--icf=all`（gold） | `.so` 3.75→4.26s（**变慢**），产物 11→9.5M，不划算 |
| `.so` 也加 `-Wl,-s` | 3.75→3.94s，产物 11→7.1M；收益小且丢诊断符号 |
| `libvapor_cxx.so`（让 3 个 C++ 示例链接动态库） | PIC 对象以 `-fvisibility=hidden` 编译，需第二套不 hidden 对象（编译量翻倍）+ 新增交付物，为省 3×11s 工作量不值得 |
| 合并 24 个 C 测试为单一可执行文件 | 破坏测试隔离与 `dlopen` 插件路径 |
| thin archive | 上一轮实测 C++ 链接 11→13s（变慢） |

### 8.4 用法

```bash
make              # 自动 gold + --threads + strip
make LD=bfd       # 强制 bfd 对照
make STRIP=0      # 保留可执行文件调试符号
make FAST=1       # 开发档，链接优化同样生效
```

CMake 侧用 `find_program(ld.gold)` 设 `CMAKE_{EXE,SHARED}_LINKER_FLAGS`，
并提供 `VAPOR_STRIP` 开关（默认 ON），与 Makefile 语义一致。

---

## 9. 边界

- CMake 路径本环境无 `cmake` 可执行，CTest 配置只做静态检查，未实跑。
- 内容哈希缓存不是 ccache：不做预处理展开；`exact` 模式依赖 `-MMD` 的 `.d` 精度，
  `all` 模式用全头集合兜底，两者由别名双写保证口径自洽。跨机器/跨编译器版本由
  「编译器版本 + 完整命令行」进 key 隔离。
- `.a` 用 PIC 对象归档，体积略大，对静态链接无功能影响。
- exprtk 裁剪后 `math_eval` 只支持数值表达式（字符串/循环/return 等 exprtk 扩展能力关闭），
  这是 Vapor 模板求值的既有子集，不影响 `872` 项断言与 `.or` 模板路径。
- 切换编译档（`FAST` / `PCH` / `SANITIZE` / `LD` / `STRIP`）会改变完整命令行，缓存 key 全变；
  且缓存按 512MB / 400 条淘汰最旧条目，大档（SANITIZE 产物 178M）可能把另一档的 `all` 别名挤出，
  切回时实测出现过 37 miss / 239s 的一次性重编。属预期，不是缓存失效。
- `SANITIZE=1` 档与 `test_ctypes` 不组合使用（插桩 `.so` 加载进未插桩 Python 需外部 `LD_PRELOAD`）；
  切换该档会改变全部命令行，内容哈希缓存首次全 miss 属预期一次性成本。
- 交付 zip 不含预编译产物，用户需自行 `make`。
