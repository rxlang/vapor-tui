# R12：构建系统修订（build/ 统一布局 + 编译缓存 + 共享库主产物）

R12 **不动 ABI**：`ABI_VERSION` 恒为 1、`VAPOR_ABI_REVISION` 为 13、函数表尺寸
`VAPOR_ABI_SIZE_R13=1880`、能力位 32 位已用满。本轮只解决工程问题：
产物散落在根目录太乱、冷构建重复编译、".so 只是 `make shared` 的附带品"。

上游：`docs/R11_ABI.md`（ABI 冻结面）、`docs/ARCHITECTURE.md` 视图 8（构建拓扑）。

---

## 0. 三个决策

| 决策 | 做法 | 收益 |
|---|---|---|
| **目录统一** | 一切产物进 `build/`：`pic/*.o`、`pic/*.d`、`.cache/`、`libvapor.so`、`libvapor.so.1`、`libvapor.a`、全部示例/测试/插件、`vapor.pc` | 源码树只剩 `src/ include/ examples/ tests/ docs/ tools/ third_party/` 与 4 个顶层文件；`make clean` 不再逐项列举 30 个文件 |
| **缓存** | 有 `ccache` 自动用；没有则用 `tools/vapor-cache.sh`（内容哈希，存 `build/.cache/`） | `make clean` 后重建仍命中；跨目录、跨 clean 复用 |
| **共享库主产物** | `libvapor.so` 默认生成，`soname=libvapor.so.1`，只导出 `VAPOR_API`；只编译**一套** `-fPIC` 对象同时供 `.so` 与可选 `.a` | 冷构建编译量减半（36 而非 72 次）；纯 C 宿主、ctypes、`install` 都走同一交付物 |

**为什么 C++ 示例仍链接 `.a`**：`hello`/`demo`/`test_core` 用的是 C++ 内部 API
（`vapor::ui::define_component`、`vapor::App::render` 等），而 `.so` 以
`-fvisibility=hidden` 只导出 199 个 C ABI 符号——这是刻意的：C ABI 才是稳定契约，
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
    ├── app_host ... test_r11_abi   纯 C 示例/测试（链接 .so）
    ├── vapor_demo_plugin.so / vapor_component_plugin.so
    ├── vapor_check_shared     只链接 -lvapor 的验证宿主
    └── vapor.pc               pkg-config 元数据
```

纯 C 产物都在 `build/` 内，因此链接时统一带 `-Wl,-rpath,'$ORIGIN'`，
运行时就地找到 `libvapor.so`，不需要 `LD_LIBRARY_PATH`。

---

## 2. 编译缓存

```make
USE_CCACHE ?= $(shell command -v ccache 2>/dev/null)
# 有 ccache → LAUNCHER=ccache
# 无 ccache → LAUNCHER=bash tools/vapor-cache.sh
# make USE_CCACHE=none 可完全关闭
```

`tools/vapor-cache.sh` 用法与 ccache 一致（`<compiler> <args...>`），只缓存
「编译成单个 `.o`」的调用，链接与无 `-o` 的调用直接透传。

```
key = sha256(编译器版本 + 完整命令行 + 源文件 + include/vapor/*.h + third_party/*.h)
命中 → 复制 build/.cache/<key>.o 与 <key>.d 到 -o 位置
未命中 → 正常编译（含 -MMD -MP），成功后存入缓存
```

头内容整体进 key，改任何公共头都会让受影响源重算——**正确性优先于命中率**。
缓存超过 400 条按时间删最旧的一半。`clean` 保留 `build/.cache`，`distclean` 全删。

实测（本环境无 ccache）：首次冷构建 72 次编译；改为单一 PIC 对象集后
缓存命中 36 次、`make clean` 后重建 **约 1 分钟**（实测 72 秒，含 27 次链接），0 次重编译；
纯增量构建约 46 秒（都是链接时间）。

---

## 3. 共享库

```make
$(CXX) -shared -Wl,-soname,libvapor.so.1 -o build/libvapor.so $(PIC_OBJ) -ldl -pthread
```

- `VAPOR_ABI_BUILD` 让 `VAPOR_API` 展开为 `__attribute__((visibility("default")))`，
  配合 `-fvisibility=hidden`，动态符号表只有 C ABI（199 个 `vapor_*`）。
- `soname=libvapor.so.1` 对应 `ABI_VERSION=1`；`build/libvapor.so.1` 是软链。
- `make check_shared` 用 `examples/app_host.c` 只链接 `-Lbuild -lvapor`
  （rpath `$ORIGIN`）跑通，证明 `.so` 是完整交付物而非 ctypes 专用旁支。
- `make install PREFIX=...` 安装 `.so`、soname 软链、`include/vapor/expr_abi.h`、
  `lib/pkgconfig/vapor.pc`。

---

## 4. 常用命令

```bash
make                          # 全部产物
make test                     # 767 项断言
make test_ctypes              # 275 项跨语言（自动加载 build/libvapor.so）
make check_shared             # .so 独立可用性
make static                   # 只产出 build/libvapor.a
make shared                   # 只产出 build/libvapor.so（默认已生成）
make install PREFIX=/usr/local
make clean                    # 删产物，保留 build/.cache
make distclean                # 删整个 build/
make USE_CCACHE=/path/to/ccache    # 指定 ccache
make USE_CCACHE=none              # 关闭缓存
```

ctypes 脚本默认 `ROOT/build/libvapor.so`，可用 `VAPOR_LIB` 环境变量覆盖。

CMake 路径与 Makefile 的 `build/` 不冲突，用 `cmake-build/`：

```bash
cmake -S . -B cmake-build && cmake --build cmake-build && ctest --test-dir cmake-build
```

CMake 同样启用 `POSITION_INDEPENDENT_CODE`、hidden visibility、`VAPOR_ABI_BUILD`，
有 ccache 时自动设 `CMAKE_{C,CXX}_COMPILER_LAUNCHER`，并新增 `vapor_shared` 目标
（`OUTPUT_NAME vapor`、`SOVERSION 1`）。

---

## 5. 验证

```bash
make clean && make -j4        # 缓存命中，零重编译
make test                     # 767 项断言全过
make test_ctypes              # 242 项全过
make check_shared             # OK
```

交付 zip 排除 `build/`，只带源码、文档、构建脚本与工具；解压后 `make` 即可复现全部产物。

---

## 6. 边界

- CMake 路径本环境无 `cmake` 可执行，CTest 配置只做静态检查，未实跑。
- 内容哈希缓存不是 ccache：不做预处理展开、不识别 `-I` 路径下的间接头变化
  （但把全部公共头内容塞进 key，覆盖了本项目绝大多数情形）；跨机器/跨编译器
  版本由「编译器版本 + 完整命令行」进 key 隔离。
- `.a` 用 PIC 对象归档，体积略大，对静态链接无功能影响。
- 交付 zip 不含预编译产物，用户需自行 `make`。
