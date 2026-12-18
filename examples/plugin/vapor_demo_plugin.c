/* -*- coding: utf-8 -*-
 * Vapor 模板表达式扩展 ABI — 纯 C 插件示例
 *
 * 编译（Linux）：
 *   gcc -std=c99 -shared -fPIC -I../../include -o vapor_demo_plugin.so vapor_demo_plugin.c
 * 加载：
 *   vapor_plugin_t* p; vapor_plugin_load("./vapor_demo_plugin.so", &p);
 * 之后任意 {{ }} 表达式均可使用本插件注册的名字：
 *   {{ double_it(21) }}            -> 42
 *   {{ greet('vapor') }}           -> "Hello, vapor!"
 *   {{ sum_all(1,2,3,4) }}         -> 10
 *   {{ make_pair('a', 1) }}        -> ['a', 1]
 *   {{ PLUGIN_PI }}                 -> 3.14159
 *   {{ 'hi'.plugin_mark }}         -> "hi!"
 *
 * 插件只 #include "vapor/expr_abi.h"，不链接 C++ 运行时、不引用任何 C++ 类型；
 * 所有引擎能力都通过传入的 vapor_abi_t 函数表访问。
 */
#include "vapor/expr_abi.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const vapor_abi_t* ABI = NULL;

typedef struct plugin_state { unsigned calls; } plugin_state_t;

/* ---------- 自定义函数 ---------------------------------------------------- */
static vapor_status_t VAPOR_CALL fn_double(void* user, const vapor_value_t* const* args,
                                           size_t argc, vapor_value_t** out) {
    plugin_state_t* st = (plugin_state_t*)user;
    if (st) st->calls++;
    if (argc < 1) { *out = ABI->value_none(); return VAPOR_OK; }
    *out = ABI->value_int(ABI->value_get_int(args[0]) * 2);
    return VAPOR_OK;
}

static vapor_status_t VAPOR_CALL fn_greet(void* user, const vapor_value_t* const* args,
                                          size_t argc, vapor_value_t** out) {
    (void)user;
    char buf[256];
    size_t need = ABI->value_str_copy(argc ? args[0] : NULL, buf, sizeof(buf));
    const char* name = "world";
    if (need && need <= sizeof(buf)) name = buf;
    char msg[512];
    int n = snprintf(msg, sizeof(msg), "Hello, %s!", name);
    if (n < 0) return VAPOR_ERR_INTERNAL;
    *out = ABI->value_strn(msg, (size_t)n);
    return VAPOR_OK;
}

static vapor_status_t VAPOR_CALL fn_sum_all(void* user, const vapor_value_t* const* args,
                                            size_t argc, vapor_value_t** out) {
    (void)user;
    double s = 0;
    for (size_t i = 0; i < argc; ++i) s += ABI->value_get_real(args[i]);
    *out = ABI->value_real(s);
    return VAPOR_OK;
}

static vapor_status_t VAPOR_CALL fn_make_pair(void* user, const vapor_value_t* const* args,
                                              size_t argc, vapor_value_t** out) {
    (void)user; (void)argc;
    vapor_value_t* list = ABI->value_list();
    if (!list) return VAPOR_ERR_INTERNAL;
    ABI->value_list_append(list, args[0]);
    ABI->value_list_append(list, args[1]);
    *out = list;              /* 所有权交回引擎 */
    return VAPOR_OK;
}

/* 演示错误传播：渲染成 "<ExtError: ...>"，不会中断整帧 */
static vapor_status_t VAPOR_CALL fn_bad(void* user, const vapor_value_t* const* args,
                                        size_t argc, vapor_value_t** out) {
    (void)user; (void)args; (void)argc; (void)out;
    return VAPOR_ERR_TYPE_MISMATCH;
}

/* ---------- 自定义常量 ---------------------------------------------------- */
static int register_constants(void) {
    vapor_value_t* pi = ABI->value_real(3.14159);
    vapor_value_t* tag = ABI->value_str("from-c-plugin");
    vapor_status_t st = ABI->ext_register_constant("PLUGIN_PI", pi);
    if (st == VAPOR_OK) st = ABI->ext_register_constant("PLUGIN_TAG", tag);
    ABI->value_release(pi);
    ABI->value_release(tag);
    return st == VAPOR_OK;
}

/* ---------- 自定义属性钩子 ------------------------------------------------ */
static vapor_status_t VAPOR_CALL attr_mark(void* user, const vapor_value_t* self,
                                           const char* name, vapor_value_t** out) {
    (void)user; (void)name;
    char buf[256];
    size_t need = ABI->value_str_copy(self, buf, sizeof(buf));
    if (!need || need > sizeof(buf)) return VAPOR_ERR_NOT_FOUND;
    char msg[512];
    int n = snprintf(msg, sizeof(msg), "%s!", buf);
    if (n < 0) return VAPOR_ERR_INTERNAL;
    *out = ABI->value_strn(msg, (size_t)n);
    return VAPOR_OK;
}

/* ---------- 插件入口 ------------------------------------------------------ */
VAPOR_API vapor_status_t VAPOR_CALL vapor_plugin_init(const vapor_abi_t* abi,
                                                      uint32_t abi_version,
                                                      void** out_user) {
    if (!abi || abi->abi_version != VAPOR_ABI_VERSION || abi->magic != VAPOR_ABI_MAGIC)
        return VAPOR_ERR_BAD_VERSION;
    if (abi->struct_size < sizeof(vapor_abi_t)) return VAPOR_ERR_BAD_VERSION;
    if (abi_version != VAPOR_ABI_VERSION) return VAPOR_ERR_BAD_VERSION;
    ABI = abi;

    plugin_state_t* st = (plugin_state_t*)calloc(1, sizeof(plugin_state_t));
    if (!st) return VAPOR_ERR_INTERNAL;

    vapor_fn_desc_t d;
    memset(&d, 0, sizeof(d));
    d.struct_size = sizeof(vapor_fn_desc_t);
    d.abi_version = VAPOR_ABI_VERSION;
    d.user = st;

    d.name = "double_it"; d.fn = &fn_double; d.min_args = 1; d.max_args = 1;
    d.doc = "double_it(x) -> 2*x";
    vapor_status_t r = abi->ext_register_function(&d);
    if (r != VAPOR_OK) goto fail;

    d.name = "greet"; d.fn = &fn_greet; d.min_args = 0; d.max_args = 1;
    d.doc = "greet(name) -> 'Hello, name!'";
    r = abi->ext_register_function(&d);
    if (r != VAPOR_OK) goto fail;

    d.name = "sum_all"; d.fn = &fn_sum_all; d.min_args = 0; d.max_args = -1;
    d.doc = "sum_all(...) -> numeric sum";
    r = abi->ext_register_function(&d);
    if (r != VAPOR_OK) goto fail;

    d.name = "make_pair"; d.fn = &fn_make_pair; d.min_args = 2; d.max_args = 2;
    d.doc = "make_pair(a,b) -> [a,b]";
    r = abi->ext_register_function(&d);
    if (r != VAPOR_OK) goto fail;

    d.name = "plugin_bad"; d.fn = &fn_bad; d.min_args = 0; d.max_args = 0;
    d.doc = "always fails (error propagation demo)";
    r = abi->ext_register_function(&d);
    if (r != VAPOR_OK) goto fail;

    if (!register_constants()) goto fail;

    vapor_attr_desc_t a;
    memset(&a, 0, sizeof(a));
    a.struct_size = sizeof(vapor_attr_desc_t);
    a.abi_version = VAPOR_ABI_VERSION;
    a.type = VAPOR_TYPE_STR;
    a.name = "plugin_mark";
    a.fn = &attr_mark;
    a.user = NULL;
    a.destroy = NULL;
    r = abi->ext_register_attr(&a);
    if (r != VAPOR_OK) goto fail;

    if (out_user) *out_user = st;
    return VAPOR_OK;

fail:
    free(st);
    return r == VAPOR_OK ? VAPOR_ERR_INTERNAL : r;
}

VAPOR_API void VAPOR_CALL vapor_plugin_fini(void* user) {
    plugin_state_t* st = (plugin_state_t*)user;
    free(st);
}
