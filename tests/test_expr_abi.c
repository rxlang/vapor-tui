/* -*- coding: utf-8 -*-
 * Vapor 模板表达式扩展 ABI — 纯 C 一致性测试
 * 用 C99 编译，验证 expr_abi.h 的 C 兼容性、函数表完整性与全部核心语义。
 *   gcc -std=c99 -Iinclude tests/test_expr_abi.c libvapor.a -lstdc++ -ldl -lm -o test_expr_abi
 * 可选参数：插件 .so 路径（启用插件加载测试）。
 */
#include "vapor/expr_abi.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails = 0;
static void ck(int ok, const char* what) {
    if (!ok) { fprintf(stderr, "FAIL: %s\n", what); ++fails; }
    else printf("ok: %s\n", what);
}
static const vapor_abi_t* A = NULL;

/* C 侧扩展函数：把第一个参数加 10 */
static vapor_status_t VAPOR_CALL c_add10(void* user, const vapor_value_t* const* args,
                                         size_t argc, vapor_value_t** out) {
    (void)user;
    if (argc < 1) return VAPOR_ERR_ARITY;
    *out = A->value_int(A->value_get_int(args[0]) + 10);
    return VAPOR_OK;
}
/* C 侧属性钩子：给 str 加 c_shout 属性 */
static vapor_status_t VAPOR_CALL c_shout(void* user, const vapor_value_t* self,
                                         const char* name, vapor_value_t** out) {
    (void)user; (void)name;
    char buf[128];
    size_t n = A->value_str_copy(self, buf, sizeof(buf));
    if (!n || n > sizeof(buf)) return VAPOR_ERR_NOT_FOUND;
    char msg[160];
    int len = snprintf(msg, sizeof(msg), "%s!!", buf);
    *out = A->value_strn(msg, (size_t)len);
    return VAPOR_OK;
}

static char* stringify(const vapor_value_t* v) {
    size_t need = A->value_stringify(v, 0, NULL, 0);
    char* buf = (char*)malloc(need ? need : 1);
    A->value_stringify(v, 0, buf, need);
    return buf;
}
static vapor_value_t* eval_str(const char* expr, vapor_ctx_t* c) {
    vapor_value_t* out = NULL;
    vapor_status_t st = A->expr_eval(expr, c, &out);
    return st == VAPOR_OK ? out : NULL;
}

int main(int argc, char** argv) {
    /* ---- 版本与函数表 ---- */
    ck(vapor_abi_version() == VAPOR_ABI_VERSION, "abi version");
    ck((vapor_abi_capabilities() & VAPOR_ABI_CAP_FUNCTION) != 0, "cap function");
    A = vapor_abi_table();
    ck(A && A->struct_size == sizeof(vapor_abi_t) && A->abi_version == VAPOR_ABI_VERSION &&
       A->magic == VAPOR_ABI_MAGIC, "abi table header");
    ck(A->version && A->capabilities && A->build_id && A->status_message && A->last_error &&
       A->value_none && A->value_bool && A->value_int && A->value_real && A->value_str &&
       A->value_strn && A->value_list && A->value_dict && A->value_clone &&
       A->value_release && A->value_type && A->value_get_bool && A->value_get_int &&
       A->value_get_real && A->value_str_size && A->value_str_copy && A->value_len &&
       A->value_at && A->value_dict_get && A->value_list_append && A->value_dict_set &&
       A->value_call && A->value_stringify && A->ctx_new && A->ctx_new_default &&
       A->ctx_free && A->ctx_set && A->ctx_get && A->ctx_has && A->ctx_del &&
       A->ctx_count && A->expr_eval && A->expr_deps && A->ext_register_function &&
       A->ext_register_constant && A->ext_register_attr && A->ext_unregister &&
       A->ext_clear && A->ext_count && A->ext_name_at && A->ext_doc &&
       A->plugin_load && A->plugin_unload && A->plugin_path, "abi table complete");
    ck(A->version() == vapor_abi_version() &&
       strcmp(A->build_id(), vapor_abi_build_id()) == 0, "abi table matches exports");

    /* ---- 值构造 / 存取 / 容器 ---- */
    vapor_value_t* i = A->value_int(42);
    ck(A->value_type(i) == VAPOR_TYPE_INT && A->value_get_int(i) == 42, "value_int round-trip");
    vapor_value_t* s = A->value_strn("a\0b", 3);
    ck(A->value_type(s) == VAPOR_TYPE_STR && A->value_str_size(s) == 3, "value_strn binary-safe");
    char sbuf[16];
    ck(A->value_str_copy(s, sbuf, sizeof(sbuf)) == 4 && memcmp(sbuf, "a\0b", 3) == 0,
       "value_str_copy");
    vapor_value_t* list = A->value_list();
    vapor_value_t* seven = A->value_int(7);
    A->value_list_append(list, seven);
    A->value_list_append(list, i);
    ck(A->value_len(list) == 2 && A->value_get_int(A->value_at(list, 0)) == 7,
       "value_list / append / at");
    vapor_value_t* dict = A->value_dict();
    A->value_dict_set(dict, "k", seven);
    vapor_value_t* dv = A->value_dict_get(dict, "k");
    ck(dv && A->value_get_int(dv) == 7, "value_dict / set / get");
    char* rep = stringify(list);
    ck(strstr(rep, "42") != NULL, "value_stringify repr-ish");
    free(rep);
    vapor_value_t* cl = A->value_clone(i);
    ck(A->value_get_int(cl) == 42 && cl != i, "value_clone");
    A->value_release(dv); A->value_release(cl); A->value_release(seven);
    A->value_release(list); A->value_release(dict); A->value_release(i); A->value_release(s);

    /* ---- 上下文 ---- */
    vapor_ctx_t* c = A->ctx_new();
    vapor_value_t* n = A->value_int(5);
    ck(A->ctx_set(c, "n", n) == VAPOR_OK && A->ctx_has(c, "n") && A->ctx_count(c) == 1,
       "ctx_set / has / count");
    vapor_value_t* got = A->ctx_get(c, "n");
    ck(got && A->value_get_int(got) == 5, "ctx_get");
    ck(A->ctx_del(c, "n") == VAPOR_OK && A->ctx_del(c, "n") == VAPOR_ERR_NOT_FOUND,
       "ctx_del");
    A->value_release(got); A->value_release(n); A->ctx_free(c);

    /* ---- 直接求值（内建仍在） ---- */
    vapor_ctx_t* dc = A->ctx_new_default();
    vapor_value_t* r = eval_str("1 + 2 * 3", dc);
    ck(r && A->value_get_int(r) == 7, "expr_eval built-in arithmetic");
    A->value_release(r);
    r = eval_str("len([1,2,3])", dc);
    ck(r && A->value_get_int(r) == 3, "expr_eval built-in len");
    A->value_release(r);

    /* ---- 注册扩展函数 / 常量 ---- */
    vapor_fn_desc_t d;
    memset(&d, 0, sizeof(d));
    d.struct_size = sizeof(vapor_fn_desc_t);
    d.abi_version = VAPOR_ABI_VERSION;
    d.name = "c_add10"; d.fn = &c_add10; d.min_args = 1; d.max_args = 1;
    d.doc = "c_add10(x) -> x+10";
    ck(A->ext_register_function(&d) == VAPOR_OK, "ext_register_function");
    vapor_value_t* pi = A->value_real(2.5);
    ck(A->ext_register_constant("C_PI", pi) == VAPOR_OK, "ext_register_constant");
    A->value_release(pi);
    ck(A->ext_count() == 2, "ext_count");
    ck(strcmp(A->ext_doc("c_add10"), "c_add10(x) -> x+10") == 0, "ext_doc");
    char nb[64];
    A->ext_name_at(0, nb, sizeof(nb));
    ck(strcmp(nb, "C_PI") == 0 || strcmp(nb, "c_add10") == 0, "ext_name_at");
    /* 新建 default ctx 才会带上扩展 */
    vapor_ctx_t* ec = A->ctx_new_default();
    r = eval_str("c_add10(32)", ec);
    ck(r && A->value_get_int(r) == 42, "extension callable in {{ }}");
    A->value_release(r);
    r = eval_str("C_PI * 2", ec);
    ck(r && A->value_get_real(r) == 5.0, "extension constant in {{ }}");
    A->value_release(r);
    r = eval_str("c_add10()", ec);
    char* er = stringify(r);
    ck(er && strstr(er, "ExtError") != NULL, "arity error rendered, frame not broken");
    free(er); A->value_release(r);
    /* 扩展名不进入 state 依赖集合 */
    size_t need = 0;
    A->expr_deps("n + c_add10(1) + obj.attr", NULL, 0, &need);
    char* db = (char*)malloc(need ? need : 1);
    A->expr_deps("n + c_add10(1) + obj.attr", db, need, &need);
    ck(strstr(db, "n") != NULL && strstr(db, "c_add10") == NULL && strstr(db, "attr") == NULL,
       "expr_deps excludes extension & attribute names");
    free(db);

    /* ---- 属性钩子 ---- */
    vapor_attr_desc_t ad;
    memset(&ad, 0, sizeof(ad));
    ad.struct_size = sizeof(vapor_attr_desc_t);
    ad.abi_version = VAPOR_ABI_VERSION;
    ad.type = VAPOR_TYPE_STR; ad.name = "c_shout"; ad.fn = &c_shout;
    ck(A->ext_register_attr(&ad) == VAPOR_OK, "ext_register_attr");
    r = eval_str("'hey'.c_shout", ec);
    char* ar = stringify(r);
    ck(ar && strcmp(ar, "hey!!") == 0, "extension attr hook in {{ }}");
    free(ar); A->value_release(r);

    /* ---- 错误与诊断 ---- */
    ck(A->ext_register_function(NULL) == VAPOR_ERR_INVALID_ARG, "invalid arg status");
    d.abi_version = 999;
    ck(A->ext_register_function(&d) == VAPOR_ERR_BAD_VERSION, "bad version status");
    d.abi_version = VAPOR_ABI_VERSION;
    ck(strcmp(vapor_status_message(VAPOR_ERR_ARITY), "argument count out of range") == 0,
       "status_message");
    char eb[256];
    vapor_last_error(eb, sizeof(eb));   /* 不应崩溃 */
    ck(1, "last_error readable");

    /* ---- 注销 / 清理 ---- */
    ck(A->ext_unregister("c_add10") == VAPOR_OK &&
       A->ext_unregister("c_add10") == VAPOR_ERR_NOT_FOUND, "ext_unregister");
    r = eval_str("c_add10(1)", ec);   /* 旧 ctx 仍持有注册时的 callable */
    A->value_release(r);
    A->ext_clear();
    ck(A->ext_count() == 0, "ext_clear");
    vapor_ctx_t* fc = A->ctx_new_default();
    r = eval_str("C_PI", fc);
    ck(r && A->value_type(r) == VAPOR_TYPE_NONE, "cleared constant absent from new ctx");
    A->value_release(r);
    r = eval_str("c_add10(1)", fc);
    ck(r && A->value_type(r) == VAPOR_TYPE_STR, "cleared function no longer callable");
    A->value_release(r);
    A->ctx_free(fc); A->ctx_free(ec); A->ctx_free(dc);

    /* ---- dlopen 插件（可选） ---- */
    if (argc > 1) {
        vapor_plugin_t* p = NULL;
        vapor_status_t st = A->plugin_load(argv[1], &p);
        ck(st == VAPOR_OK && p != NULL, "plugin_load");
        if (st == VAPOR_OK) {
            ck(strcmp(A->plugin_path(p), argv[1]) == 0, "plugin_path");
            vapor_ctx_t* pc = A->ctx_new_default();
            vapor_value_t* v = eval_str("double_it(21)", pc);
            ck(v && A->value_get_int(v) == 42, "plugin function double_it");
            A->value_release(v);
            v = eval_str("greet('vapor')", pc);
            char* gs = stringify(v);
            ck(gs && strcmp(gs, "Hello, vapor!") == 0, "plugin function greet");
            free(gs); A->value_release(v);
            v = eval_str("sum_all(1,2,3,4)", pc);
            ck(v && A->value_get_real(v) == 10.0, "plugin varargs function");
            A->value_release(v);
            v = eval_str("make_pair('a', 1)", pc);
            ck(v && A->value_type(v) == VAPOR_TYPE_LIST && A->value_len(v) == 2,
               "plugin list-returning function");
            A->value_release(v);
            v = eval_str("'hi'.plugin_mark", pc);
            char* ms = stringify(v);
            ck(ms && strcmp(ms, "hi!") == 0, "plugin attr hook");
            free(ms); A->value_release(v);
            v = eval_str("plugin_bad()", pc);
            char* bs = stringify(v);
            ck(bs && strstr(bs, "ExtError") != NULL, "plugin error propagation");
            free(bs); A->value_release(v);
            vapor_value_t* pv = eval_str("PLUGIN_PI", pc);
            ck(pv && A->value_get_real(pv) > 3.14, "plugin constant");
            A->value_release(pv);
            A->ctx_free(pc);
            A->plugin_unload(p);
            vapor_ctx_t* after = A->ctx_new_default();
            vapor_value_t* av = eval_str("double_it(1)", after);
            ck(av && A->value_type(av) == VAPOR_TYPE_STR, "plugin_unload rolls back registrations");
            A->value_release(av);
            A->ctx_free(after);
        }
    }

    printf(fails ? "ABI TESTS FAILED: %d\n" : "ABI ALL PASS (%d)\n", fails);
    return fails ? 1 : 0;
}
