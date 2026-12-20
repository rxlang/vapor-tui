CXX ?= g++
CC ?= gcc
# 编译器可覆盖：make CXX=clang++ CC=clang
# 本沙盒无 clang（apt 无权限），但下列开关在有 Clang 的环境直接可用。
IS_CLANG := $(findstring clang,$(notdir $(CXX)))

# ---- Clang 编译耗时剖析（-ftime-trace 火焰图，对应知乎文的量化方法）------
# make CXX=clang++ TRACE=1  → build/pic/*.json，用 tools/trace_report.py 聚合
TRACE ?= 0
ifeq ($(TRACE),1)
  ifneq ($(IS_CLANG),)
    TRACEFLAGS := -ftime-trace
  else
    $(warning TRACE=1 需要 Clang；当前 $(CXX) 非 Clang，忽略)
    TRACEFLAGS :=
  endif
else
  TRACEFLAGS :=
endif

# ---- 可选预编译头（默认关：实测 GCC PCH 命中只省 15%，生成 22s/56M）------
# make PCH=1 启用；PCH 改变所有 TU 命令行，首次会让内容哈希缓存全部 miss。
PCH ?= 0
ifeq ($(PCH),1)
  PCHD = $(BUILD)/pch
  PCHSRC = $(PCHD)/vapor_pch.hpp
  ifeq ($(IS_CLANG),)
    PCHOBJ = $(PCHSRC).gch
    PCHFLAGS = -include $(PCHSRC)
  else
    PCHOBJ = $(PCHSRC).pch
    PCHFLAGS = -include-pch $(PCHOBJ)
  endif
else
  PCHFLAGS =
endif

# ---- Sanitizer 开发档（OI Wiki：ASan/UBSan 本地排查 UB），默认关 -----------
# make SANITIZE=1 clean && make SANITIZE=1 && make SANITIZE=1 test
# 全量插桩编译较慢且缓存 key 全变（一次性）；RUNNER 用 LD_PRELOAD 让 libasan
# 处于初始库列表首位（否则静态库未插桩时报 "ASan runtime does not come first"）。
SANITIZE ?= 0
ifeq ($(SANITIZE),1)
  SANFLAGS := -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined
  CXXFLAGS := -std=c++17 $(SANFLAGS) -Wall -Wno-unused-parameter -Iinclude
  CFLAGS   := -std=c99 $(SANFLAGS) -Wall -Iinclude
  STRIP := 0
  export ASAN_OPTIONS := detect_leaks=0
  export UBSAN_OPTIONS := print_stacktrace=1
  RUNNER = LD_PRELOAD=$(shell $(CC) -print-file-name=libasan.so)
else
  SANFLAGS =
  RUNNER =
endif
# ---- 编译缓存：优先 ccache，无 ccache 时退回仓库自带的内容哈希缓存 ----------
# 手动指定：make USE_CCACHE=/path/to/ccache   或   make USE_CCACHE=none
USE_CCACHE ?= $(shell command -v ccache 2>/dev/null)
ifeq ($(USE_CCACHE),none)
  LAUNCHER :=
else ifneq ($(USE_CCACHE),)
  LAUNCHER := $(USE_CCACHE)
else
  LAUNCHER := bash tools/vapor-cache.sh
endif
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wno-unused-parameter -Iinclude
CFLAGS   ?= -std=c99 -O2 -Wall -Iinclude
# VAPOR_ABI_BUILD 让 VAPOR_API 展开为 visibility("default")，配合 .so 的
# -fvisibility=hidden 只导出 C ABI 符号（内部 C++ 符号不进动态符号表）
ABIFLAGS := -DVAPOR_ABI_BUILD
PICFLAGS := -fPIC -fvisibility=hidden
DEPGEN := -MMD -MP
# ---- 目录布局：源码/文档/工具之外的一切都在 build/ --------------------------
BUILD  := build
PICD   := $(BUILD)/pic
CACHE  := $(BUILD)/.cache
export VAPOR_BUILD_CACHE := $(CACHE)

# ---- 默认并行度跟随 CPU（命令行 -jN 优先；3 核机器别默认开 4） ------------
ifeq ($(filter -j% j%,$(MAKEFLAGS)),)
  # ASan 插桩让 cc1plus 峰值内存翻倍；4.3G 沙盒上 3 并发会 OOM kill numeric.cpp
  ifeq ($(SANITIZE),1)
    NPROC := 1
  else
    NPROC := $(shell nproc 2>/dev/null || echo 2)
  endif
  MAKEFLAGS += -j$(NPROC)
endif

# ---- 开发档 FAST=1：-O0 + 跳过静态库/C++ 示例（冷构建最快） ----------------
# 产物与发布档不同名同构，只影响编译优化级别与构建范围，不动 ABI。
FAST ?= 0
ifeq ($(FAST),1)
  CXXFLAGS := -std=c++17 -O0 -g0 -Wall -Wno-unused-parameter -Iinclude
  CFLAGS   := -std=c99 -O0 -g0 -Wall -Iinclude
endif

# R12：只编译一套 PIC 对象，同时供 .so 与可选 .a 使用（冷构建编译量减半）
SRC := $(wildcard src/*.cpp)
PIC_OBJ := $(patsubst src/%.cpp,$(PICD)/%.o,$(SRC)) $(PICD)/utf8proc.o
LIB := $(BUILD)/libvapor.so        # 默认主产物：所有示例/测试链接共享库
STATIC := $(BUILD)/libvapor.a
SO := $(LIB)
SOVER := 1

# 可执行产物（全部带 build/ 前缀）
CPP_EXAMPLES := hello demo
C_EXAMPLES   := app_host image_host attr_host attention_host parallel_host host_backend
CPP_TESTS    := test_core
C_TESTS      := test_expr_abi test_host_abi test_app_abi test_graphic_abi test_attr_abi \
                test_attention_abi test_parallel_abi test_boundary_abi test_replay_abi \
                test_r10_abi test_r11_abi test_r13_abi test_r14_abi
PLUGINS      := vapor_demo_plugin.so vapor_component_plugin.so
BINS := $(addprefix $(BUILD)/,$(CPP_EXAMPLES) $(C_EXAMPLES) $(CPP_TESTS) $(C_TESTS) $(PLUGINS))
ifeq ($(FAST),1)
  # 开发档：只构建 .so + 纯 C 产物（跳过 26M 归档与 3 个 C++ 静态链接）
  ALL := $(SO) $(addprefix $(BUILD)/,$(C_EXAMPLES) $(C_TESTS) $(PLUGINS))
  TEST_BINS := $(addprefix $(BUILD)/,$(C_TESTS) $(PLUGINS))
else
  ALL := $(SO) $(STATIC) $(BINS)
  TEST_BINS := $(addprefix $(BUILD)/,$(C_TESTS) $(CPP_TESTS) $(PLUGINS))
endif

# exprtk.hpp 1.6M 单头，全量模板实例化让 numeric.o 达 17M、编译近 60s。
# Vapor 的 math_eval 只用数值表达式：裁掉字符串/循环/return/comment/大小写等
# 能力，并单独分节，链接时由 --gc-sections 回收残余模板段。
NUMERIC_TRIM := -Dexprtk_disable_string_capabilities \
                -Dexprtk_disable_superscalar_unroll \
                -Dexprtk_disable_return_statement \
                -Dexprtk_disable_break_continue \
                -Dexprtk_disable_comments \
                -Dexprtk_disable_caseinsensitivity
NUMERIC_SECT := -ffunction-sections -fdata-sections
GC := -Wl,--gc-sections

# ---- 链接器：gold 对 25M 归档 / 11M .so 实测远快于 bfd ---------------------
# 同进程对比（3 核）：.so 31.2→3.7s（8.4×）、C++ .a 36.2→11.2s（3.2×）、
# C 链接 .so 3.15→1.70s（1.85×）。无 gold 时自动回落 bfd；make LD=bfd 可覆盖。
# 注意：make 内置 LD=ld，故用 := 显式覆盖（命令行 LD=bfd 仍优先）
LD := $(shell ld.gold --version >/dev/null 2>&1 && echo gold || echo bfd)
LDFLAGS := -fuse-ld=$(LD)
ifeq ($(LD),gold)
  # gold 默认 --no-threads；大归档符号预读多线程再省 ~20% C++ 链接
  LDFLAGS += -Wl,--threads
endif
# 可执行文件剥调试符号：产物约减半，链接耗时基本持平（.so 不剥，保留诊断价值）
STRIP ?= 1
ifeq ($(STRIP),1)
  STRIPFLAGS := -Wl,-s
else
  STRIPFLAGS :=
endif

.PHONY: all clean distclean test shared static test_ctypes check_shared install dirs trace_report sanitize_test test_mouse_echo
all: $(ALL)

shared: $(SO)
static: $(STATIC)
dirs:
	@mkdir -p $(PICD) $(CACHE)

$(PICD) $(CACHE): | dirs

ifeq ($(PCH),1)
# 常用头一次性预编译；clang 用 --precompile，gcc 用 -x c++-header
$(PCHD):
	@mkdir -p $@
$(PCHSRC): | $(PCHD)
	@printf '%s\n' \
	  '#include "vapor/expr_abi.h"' '#include "vapor/value.hpp"' \
	  '#include <algorithm>' '#include <cmath>' '#include <cstdint>' '#include <cstring>' \
	  '#include <fstream>' '#include <functional>' '#include <map>' '#include <memory>' \
	  '#include <mutex>' '#include <set>' '#include <sstream>' '#include <string>' '#include <vector>' > $@
ifeq ($(IS_CLANG),)
$(PCHOBJ): $(PCHSRC) $(FLAGS_STAMP)
	$(CXX) $(CXXFLAGS) $(ABIFLAGS) $(PICFLAGS) -x c++-header $< -o $@
else
$(PCHOBJ): $(PCHSRC) $(FLAGS_STAMP)
	$(CXX) $(CXXFLAGS) $(ABIFLAGS) $(PICFLAGS) -x c++-header --precompile $< -o $@
endif
endif

# 编译选项变化也要触发重编：make 不追踪命令行，只追踪文件时间戳。
# stamp 内容不变时不更新时间戳，因此不会造成无谓重编。
FLAGS_STAMP := $(PICD)/.flags
$(FLAGS_STAMP): | $(PICD)
	@printf '%s\n' '$(CXXFLAGS)|$(CFLAGS)|$(ABIFLAGS)|$(PICFLAGS)|$(NUMERIC_TRIM)|$(NUMERIC_SECT)|$(FAST)|$(TRACEFLAGS)|$(PCHFLAGS)|$(SANFLAGS)' > $@.tmp
	@if cmp -s $@.tmp $@; then rm -f $@.tmp; else mv $@.tmp $@; fi

# 链接选项独立 stamp：切换链接器/strip 时触发重链，但不牵连 38 个 .o
LINK_STAMP := $(PICD)/.linkflags
$(LINK_STAMP): | $(PICD)
	@printf '%s\n' '$(LDFLAGS)|$(STRIPFLAGS)|$(GC)|$(FAST)|$(SANFLAGS)' > $@.tmp
	@if cmp -s $@.tmp $@; then rm -f $@.tmp; else mv $@.tmp $@; fi

# ---- 静态库（可选，复用同一套 PIC 对象） ----------------------------------
$(STATIC): $(PIC_OBJ) $(LINK_STAMP)
	ar rcs $@ $(PIC_OBJ)

# ---- 共享库（R12 主产物）：soname=libvapor.so.1，只导出 VAPOR_API 符号 -----
$(SO): $(PIC_OBJ) $(LINK_STAMP)
	$(CXX) $(SANFLAGS) -shared $(LDFLAGS) -Wl,-soname,libvapor.so.$(SOVER) $(GC) -o $@ $(PIC_OBJ) -ldl -pthread
	ln -sf libvapor.so $(BUILD)/libvapor.so.$(SOVER)

# numeric.cpp 独立规则（必须放在通用 %.o 规则之前，更具体者优先）
# numeric.cpp 的 exprtk 15M 模板对象在 ASan 插桩下单进程也超过 4.3G 可用内存
# （实测 -j3 与 -j1 均被 OOM kill）；该档让它用不插桩的普通对象混链，
# 其余 37 个 TU 仍全量插桩，覆盖绝大多数引擎代码。
ifeq ($(SANITIZE),1)
  NUMERIC_CXXFLAGS := -std=c++17 -O1 -Wall -Wno-unused-parameter -Iinclude
else
  NUMERIC_CXXFLAGS := $(CXXFLAGS)
endif
$(PICD)/numeric.o: src/numeric.cpp $(FLAGS_STAMP) $(PCHOBJ) | $(PICD)
	$(LAUNCHER) $(CXX) $(NUMERIC_CXXFLAGS) $(PCHFLAGS) $(TRACEFLAGS) $(NUMERIC_TRIM) $(NUMERIC_SECT) $(ABIFLAGS) $(PICFLAGS) $(DEPGEN) -c $< -o $@

$(PICD)/%.o: src/%.cpp $(FLAGS_STAMP) $(PCHOBJ) | $(PICD)
	$(LAUNCHER) $(CXX) $(CXXFLAGS) $(PCHFLAGS) $(TRACEFLAGS) $(ABIFLAGS) $(PICFLAGS) $(DEPGEN) -c $< -o $@

$(PICD)/utf8proc.o: third_party/utf8proc.c third_party/utf8proc.h third_party/utf8proc_data.c $(FLAGS_STAMP) | $(PICD)
	$(LAUNCHER) $(CC) -std=c99 -O2 -fPIC -Ithird_party $(DEPGEN) -c $< -o $@

# ---- C++ 示例/测试（用 C++ 内部 API，链接静态库；.so 只导出 C ABI） -------
# 所有产物都在 build/ 内，rpath=$ORIGIN 让可执行文件就地找到 libvapor.so
LINKARGS := -L$(BUILD) -lvapor -Wl,-rpath,'$$ORIGIN'
define CPP_RULE
$(BUILD)/$(1): $(2) $$(STATIC) $$(LINK_STAMP)
	$$(CXX) $$(CXXFLAGS) $(SANFLAGS) $(LDFLAGS) $(GC) $(STRIPFLAGS) $$< $$(STATIC) -o $$@
endef
$(eval $(call CPP_RULE,hello,examples/hello.cpp))
$(eval $(call CPP_RULE,demo,examples/demo.cpp))
$(eval $(call CPP_RULE,test_core,tests/test_core.cpp))

# ---- 纯 C 示例/测试（只 include expr_abi.h，链接共享库主产物） -------------
define C_RULE
$(BUILD)/$(1): $(2) include/vapor/expr_abi.h $$(LIB) $$(LINK_STAMP)
	$$(CC) $$(CFLAGS) $(SANFLAGS) $(LDFLAGS) $(STRIPFLAGS) $$< $$(LINKARGS) -o $$@
endef
$(eval $(call C_RULE,app_host,examples/app_host.c))
$(eval $(call C_RULE,image_host,examples/image_host.c))
$(eval $(call C_RULE,attr_host,examples/attr_host.c))
$(eval $(call C_RULE,attention_host,examples/attention_host.c))
$(eval $(call C_RULE,parallel_host,examples/parallel_host.c))
$(eval $(call C_RULE,host_backend,examples/host_backend.c))
$(eval $(call C_RULE,test_expr_abi,tests/test_expr_abi.c))
$(eval $(call C_RULE,test_host_abi,tests/test_host_abi.c))
$(eval $(call C_RULE,test_app_abi,tests/test_app_abi.c))
$(eval $(call C_RULE,test_graphic_abi,tests/test_graphic_abi.c))
$(eval $(call C_RULE,test_attr_abi,tests/test_attr_abi.c))
$(eval $(call C_RULE,test_attention_abi,tests/test_attention_abi.c))
$(eval $(call C_RULE,test_parallel_abi,tests/test_parallel_abi.c))
$(eval $(call C_RULE,test_boundary_abi,tests/test_boundary_abi.c))
$(eval $(call C_RULE,test_replay_abi,tests/test_replay_abi.c))
$(eval $(call C_RULE,test_r10_abi,tests/test_r10_abi.c))
$(eval $(call C_RULE,test_r11_abi,tests/test_r11_abi.c))
$(eval $(call C_RULE,test_r13_abi,tests/test_r13_abi.c))
$(eval $(call C_RULE,test_r14_abi,tests/test_r14_abi.c))

# ---- 纯 C dlopen 插件示例（不链接引擎，只依赖函数表） ----------------------
$(BUILD)/vapor_demo_plugin.so: examples/plugin/vapor_demo_plugin.c include/vapor/expr_abi.h $(LINK_STAMP) | dirs
	$(CC) -std=c99 -O2 -Wall $(SANFLAGS) $(LDFLAGS) -shared -fPIC -Iinclude $< -o $@
$(BUILD)/vapor_component_plugin.so: examples/plugin/vapor_component_plugin.c include/vapor/expr_abi.h $(LINK_STAMP) | dirs
	$(CC) -std=c99 -O2 -Wall $(SANFLAGS) $(LDFLAGS) -shared -fPIC -Iinclude $< -o $@

# ---- 只链接 .so 的纯 C 宿主（证明共享库是完整可用的交付物） ----------------
$(BUILD)/vapor_check_shared: examples/app_host.c include/vapor/expr_abi.h $(SO) $(LINK_STAMP)
	$(CC) $(CFLAGS) $(SANFLAGS) $(LDFLAGS) $< $(LINKARGS) -o $@
check_shared: $(BUILD)/vapor_check_shared
	$(BUILD)/vapor_check_shared > /dev/null
	@echo 'shared-only C host: OK (links -lvapor, rpath=$$ORIGIN)'

# ---- pkg-config + install --------------------------------------------------
PREFIX ?= /usr/local
$(BUILD)/vapor.pc: | dirs
	@printf 'prefix=%s\nexec_prefix=$${prefix}\nlibdir=$${exec_prefix}/lib\nincludedir=$${prefix}/include\n\nName: vapor\nDescription: C++ Vapor TUI engine (pure C ABI)\nVersion: 1.0\nLibs: -L$${libdir} -lvapor\nCflags: -I$${includedir}\n' '$(PREFIX)' > $@
install: $(SO) $(BUILD)/vapor.pc
	install -d $(DESTDIR)$(PREFIX)/lib $(DESTDIR)$(PREFIX)/include/vapor $(DESTDIR)$(PREFIX)/lib/pkgconfig
	install -m 755 $(SO) $(DESTDIR)$(PREFIX)/lib/
	ln -sf libvapor.so $(DESTDIR)$(PREFIX)/lib/libvapor.so.$(SOVER)
	install -m 644 include/vapor/expr_abi.h $(DESTDIR)$(PREFIX)/include/vapor/
	install -m 644 $(BUILD)/vapor.pc $(DESTDIR)$(PREFIX)/lib/pkgconfig/

# ---- 测试 ------------------------------------------------------------------
test_ctypes: $(SO) tests/test_expr_abi_ctypes.py
	python3 tests/test_expr_abi_ctypes.py

# 鼠标协议穿透回归：真实 pty + ctypes，验证 SGR 序列不被 ECHO 回显
test_mouse_echo: $(SO) tests/test_mouse_echo.py
	python3 tests/test_mouse_echo.py

test: $(TEST_BINS) test_mouse_echo
ifeq ($(FAST),0)
	$(RUNNER) $(BUILD)/test_core
endif
	$(RUNNER) $(BUILD)/test_expr_abi $(BUILD)/vapor_demo_plugin.so
	$(RUNNER) $(BUILD)/test_host_abi
	$(RUNNER) $(BUILD)/test_app_abi $(BUILD)/vapor_component_plugin.so
	$(RUNNER) $(BUILD)/test_graphic_abi
	$(RUNNER) $(BUILD)/test_attr_abi
	$(RUNNER) $(BUILD)/test_attention_abi
	$(RUNNER) $(BUILD)/test_parallel_abi
	$(RUNNER) $(BUILD)/test_boundary_abi
	$(RUNNER) $(BUILD)/test_replay_abi
	$(RUNNER) $(BUILD)/test_r10_abi
	$(RUNNER) $(BUILD)/test_r11_abi
	$(RUNNER) $(BUILD)/test_r13_abi
	$(RUNNER) $(BUILD)/test_r14_abi

# ---- -ftime-trace 聚合报告（知乎文式：按 name 聚合总耗时） -----------------
trace_report:
	@python3 tools/trace_report.py $(PICD)

# 头文件改动也必须触发重编（ABI 头是稳定契约，漏依赖会拿到旧 struct_size）
-include $(PIC_OBJ:.o=.d)

# clean 保留 build/.cache（内容哈希缓存，clean 后重建仍能命中）；distclean 全删
clean:
	rm -rf $(PICD)
	rm -f $(BINS) $(LIB) $(STATIC) $(BUILD)/libvapor.so.$(SOVER) \
	      $(BUILD)/vapor.pc $(BUILD)/vapor_check_shared $(PICD)/*.json
	rm -rf $(BUILD)/pch
	@echo 'note: build/.cache kept (use make distclean to remove)'

distclean: clean
	rm -rf $(BUILD)
