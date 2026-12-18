CXX ?= g++
CC ?= gcc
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

.PHONY: all clean distclean test shared static test_ctypes check_shared install dirs
all: $(SO) $(STATIC) $(BINS)

shared: $(SO)
static: $(STATIC)
dirs:
	@mkdir -p $(PICD) $(CACHE)

$(PICD) $(CACHE): | dirs

# ---- 静态库（可选，复用同一套 PIC 对象） ----------------------------------
$(STATIC): $(PIC_OBJ)
	ar rcs $@ $^

# ---- 共享库（R12 主产物）：soname=libvapor.so.1，只导出 VAPOR_API 符号 -----
$(SO): $(PIC_OBJ)
	$(CXX) -shared -Wl,-soname,libvapor.so.$(SOVER) -o $@ $^ -ldl -pthread
	ln -sf libvapor.so $(BUILD)/libvapor.so.$(SOVER)

$(PICD)/%.o: src/%.cpp | $(PICD)
	$(LAUNCHER) $(CXX) $(CXXFLAGS) $(ABIFLAGS) $(PICFLAGS) $(DEPGEN) -c $< -o $@

$(PICD)/utf8proc.o: third_party/utf8proc.c third_party/utf8proc.h third_party/utf8proc_data.c | $(PICD)
	$(LAUNCHER) $(CC) -std=c99 -O2 -fPIC -Ithird_party $(DEPGEN) -c $< -o $@

# ---- C++ 示例/测试（用 C++ 内部 API，链接静态库；.so 只导出 C ABI） -------
# 所有产物都在 build/ 内，rpath=$ORIGIN 让可执行文件就地找到 libvapor.so
LINKARGS := -L$(BUILD) -lvapor -Wl,-rpath,'$$ORIGIN'
define CPP_RULE
$(BUILD)/$(1): $(2) $$(STATIC)
	$$(CXX) $$(CXXFLAGS) $$< $$(STATIC) -o $$@
endef
$(eval $(call CPP_RULE,hello,examples/hello.cpp))
$(eval $(call CPP_RULE,demo,examples/demo.cpp))
$(eval $(call CPP_RULE,test_core,tests/test_core.cpp))

# ---- 纯 C 示例/测试（只 include expr_abi.h，链接共享库主产物） -------------
define C_RULE
$(BUILD)/$(1): $(2) include/vapor/expr_abi.h $$(LIB)
	$$(CC) $$(CFLAGS) $$< $$(LINKARGS) -o $$@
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
$(BUILD)/vapor_demo_plugin.so: examples/plugin/vapor_demo_plugin.c include/vapor/expr_abi.h | dirs
	$(CC) -std=c99 -O2 -Wall -shared -fPIC -Iinclude $< -o $@
$(BUILD)/vapor_component_plugin.so: examples/plugin/vapor_component_plugin.c include/vapor/expr_abi.h | dirs
	$(CC) -std=c99 -O2 -Wall -shared -fPIC -Iinclude $< -o $@

# ---- 只链接 .so 的纯 C 宿主（证明共享库是完整可用的交付物） ----------------
$(BUILD)/vapor_check_shared: examples/app_host.c include/vapor/expr_abi.h $(SO)
	$(CC) $(CFLAGS) $< $(LINKARGS) -o $@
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

test: $(addprefix $(BUILD)/,$(C_TESTS) $(CPP_TESTS) $(PLUGINS))
	$(BUILD)/test_core
	$(BUILD)/test_expr_abi $(BUILD)/vapor_demo_plugin.so
	$(BUILD)/test_host_abi
	$(BUILD)/test_app_abi $(BUILD)/vapor_component_plugin.so
	$(BUILD)/test_graphic_abi
	$(BUILD)/test_attr_abi
	$(BUILD)/test_attention_abi
	$(BUILD)/test_parallel_abi
	$(BUILD)/test_boundary_abi
	$(BUILD)/test_replay_abi
	$(BUILD)/test_r10_abi
	$(BUILD)/test_r11_abi
	$(BUILD)/test_r13_abi
	$(BUILD)/test_r14_abi

# 头文件改动也必须触发重编（ABI 头是稳定契约，漏依赖会拿到旧 struct_size）
-include $(PIC_OBJ:.o=.d)

# clean 保留 build/.cache（内容哈希缓存，clean 后重建仍能命中）；distclean 全删
clean:
	rm -rf $(PICD)
	rm -f $(BINS) $(LIB) $(STATIC) $(BUILD)/libvapor.so.$(SOVER) \
	      $(BUILD)/vapor.pc $(BUILD)/vapor_check_shared
	@echo 'note: build/.cache kept (use make distclean to remove)'

distclean: clean
	rm -rf $(BUILD)
