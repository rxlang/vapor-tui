# @rxlang/vapor 原生包 - x-lang 自定义 Makefile（EXTENSION.md §8）
#
# x-lang 的 `xen pack` 对每个目标架构调用 `make -C <本目录> -f Makefile`，传入：
#   CXX       目标平台编译器（g++ / i686-linux-gnu-g++ / NDK clang++ ...）
#   CXXFLAGS  -shared -fPIC -O2 -std=c++17 [+ 架构参数]
#   OUT       输出 .so 路径
#   ABI_DIR   临时目录，含 abi.h / abi2.h（由 xen 注入）
#   SRC       xen 生成的合并源（#include 全部 .c++/*.cpp + 自动导出桩）
#
# 本包**忽略 SRC**：桥接层 .c++/vapor.cpp 自带手写 lax_extension_register +
# XEN_EXPORT_FN（导出名干净、可控），不需要 xen 的自动扫描桩。直接把整个
# vapor 引擎源码 + utf8proc.c + 桥接层编进单个 .so。
#
# 注意：不能加 -fvisibility=hidden，否则 abi.h 里 inline 的 lax_set_api
# 会被藏掉，VM dlsym 注入函数表时失败。ABI_VERSION=2 由 abi.h 定义。

ROOT      := ..
ABI_DIR   ?= abi
CXX       ?= g++
CXXFLAGS  ?= -shared -fPIC -O2 -std=c++17

ENGINE_SRCS := $(wildcard $(ROOT)/src/*.cpp)
UTF8PROC    := $(ROOT)/third_party/utf8proc.c
BRIDGE      := .c++/vapor.cpp
INC         := -I$(ABI_DIR) -I$(ROOT)/include -I$(ROOT)/third_party

.PHONY: all clean
all: $(OUT)

$(OUT):
	@mkdir -p $(dir $(OUT))
	$(CXX) $(CXXFLAGS) $(INC) -DVAPOR_ABI_BUILD \
	    $(ENGINE_SRCS) $(UTF8PROC) $(BRIDGE) -ldl -pthread -o $@

clean:
	rm -rf .c++/x86_64 .c++/x86 .c++/aarch64 .c++/armv7 \
	       .c++/aarch64-bionic .c++/armv7-bionic
