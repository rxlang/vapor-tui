/* -*- coding: utf-8 -*-
 * R3（App 控制面 + 组件渲染器 ABI）纯 C99 一致性测试。
 *   gcc -std=c99 -Iinclude tests/test_app_abi.c libvapor.a -lstdc++ -ldl -lm -pthread -o test_app_abi
 * 只 #include "vapor/expr_abi.h"，不引用任何 C++ 类型。
 * 可选参数：组件插件 .so 路径（启用插件注册/回滚测试）。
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

typedef struct { int renders, destroyed; char last_tag[64]; int last_width; } comp_state_t;
static comp_state_t CS;

/* ---------- 组件渲染器：用 5+ 个 ctx 访问器拼出结果 ---------- */
static vapor_status_t VAPOR_CALL comp_badge(void* user, vapor_component_ctx_t* c,
                                            vapor_value_t** out) {
    comp_state_t* s = (comp_state_t*)user;
    s->renders++;
    char tag[64], text[128], color[64];
    A->ctx_tag(c, tag, sizeof(tag));
    A->ctx_text(c, text, sizeof(text));
    A->ctx_color(c, color, sizeof(color));
    snprintf(s->last_tag, sizeof(s->last_tag), "%s", tag);
    s->last_width = A->ctx_width(c);
    int32_t region[4] = {0,0,0,0};
    A->ctx_region(c, region);

    vapor_value_t* label = NULL;
    vapor_value_t* ev = NULL;
    A->ctx_prop(c, "label", &label);
    A->ctx_eval(c, "n * 2", &ev);
    char lb[128];
    A->value_str_copy(label, lb, sizeof(lb));
    char interp[128];
    A->ctx_interp(c, "hi {{ n }}", interp, sizeof(interp));
    vapor_value_t* child = NULL;
    A->ctx_child(c, 0, &child);

    char msg[512];
    int n = snprintf(msg, sizeof(msg), "badge:%s:%lld:%s:%d:%d:%zu",
                     lb, (long long)A->value_get_int(ev), interp, s->last_width,
                     region[2], A->value_len(child));
    *out = A->value_strn(msg, (size_t)n);
    A->value_release(label); A->value_release(ev); A->value_release(child);
    return VAPOR_OK;
}
/* 返回字符串列表：验证 rc.lines 对 list 的归一化 */
static vapor_status_t VAPOR_CALL comp_rows(void* user, vapor_component_ctx_t* c,
                                           vapor_value_t** out) {
    (void)user; (void)c;
    vapor_value_t* l = A->value_list();
    vapor_value_t* a = A->value_str("row-1");
    vapor_value_t* b = A->value_str("row-2");
    A->value_list_append(l, a); A->value_list_append(l, b);
    A->value_release(a); A->value_release(b);
    *out = l;
    return VAPOR_OK;
}
static vapor_status_t VAPOR_CALL comp_broken(void* user, vapor_component_ctx_t* c,
                                             vapor_value_t** out) {
    (void)user; (void)c; (void)out;
    return VAPOR_ERR_TYPE_MISMATCH;
}
static void VAPOR_CALL comp_destroy(void* user) { ((comp_state_t*)user)->destroyed++; }

/* ---------- 工具 ---------- */
static char* app_render_s(vapor_app_t* a) {
    size_t need = A->app_render(a, NULL, 0);
    char* b = (char*)malloc(need ? need : 1);
    A->app_render(a, b, need);
    return b;
}
static char* app_json_s(vapor_app_t* a, const char* what) {
    size_t need = A->app_json(a, what, NULL, 0);
    char* b = (char*)malloc(need ? need : 1);
    A->app_json(a, what, b, need);
    return b;
}
static char* app_set_s(vapor_app_t* a, const char* k, const vapor_value_t* v) {
    size_t need = A->app_set(a, k, v, NULL, 0);
    char* b = (char*)malloc(need ? need : 1);
    A->app_set(a, k, v, b, need);
    return b;
}
static char* app_dispatch_s(vapor_app_t* a, const char* ev, const char* target,
                            const char* args) {
    size_t need = A->app_dispatch(a, ev, target, args, NULL, 0);
    char* b = (char*)malloc(need ? need : 1);
    A->app_dispatch(a, ev, target, args, b, need);
    return b;
}

/* 构造 VNode dict 的 JSON 文本 */
static const char* badge_vnode(void) {
    return "{\"__vnode__\":true,\"tag\":\"badge\","
           "\"props\":{\"label\":\"C-TAG\"},\"children\":[],\"text\":\"\","
           "\"on\":{},\"key\":null}";
}

int main(int argc, char** argv) {
    /* ---- 修订契约 / R3 函数表 ---- */
    ck(vapor_abi_version() == VAPOR_ABI_VERSION, "abi version still 1 (R3)");
    A = vapor_abi_table();
    ck(A->abi_version == VAPOR_ABI_VERSION && A->magic == VAPOR_ABI_MAGIC, "abi header");
    ck(A->struct_size >= VAPOR_ABI_SIZE_R3 && VAPOR_ABI_SIZE_R2 < VAPOR_ABI_SIZE_R3,
       "abi table R3 size / R2 < R3");
    ck(vapor_abi_capabilities() & VAPOR_ABI_CAP_APP &&
       vapor_abi_capabilities() & VAPOR_ABI_CAP_COMPONENT, "capabilities APP/COMPONENT");
    ck(A->app_create && A->app_create_json && A->app_free && A->app_render &&
       A->app_set && A->app_dispatch && A->app_dispatch_key && A->app_frame_tick &&
       A->app_mount && A->app_unmount && A->app_close && A->app_json &&
       A->app_eval && A->app_inject_json && A->app_provide && A->app_on_key &&
       A->component_register && A->component_unregister && A->component_count &&
       A->component_name_at && A->component_info && A->ctx_eval && A->ctx_interp &&
       A->ctx_prop && A->ctx_child && A->ctx_width && A->ctx_region &&
       A->ctx_tag && A->ctx_text && A->ctx_color, "R3 function table complete");
    ck(A->app_create == vapor_app_create && A->component_register == vapor_component_register &&
       A->app_create_json == vapor_app_create_json &&
       A->app_dispatch_key == vapor_app_dispatch_key, "R3 table matches exports");
    ck(A->struct_size >= VAPOR_ABI_SIZE_R1 && A->value_int == vapor_value_int &&
       A->io_install == vapor_io_install, "R1/R2 plugin views still valid on R3");

    /* ---- App 控制面：创建 → 渲染 → set → 事件 → 帧 → 卸载 ---- */
    vapor_app_t* app = NULL;
    ck(A->app_create("hello {{ n }}", "{\"n\":1}", 40, &app) == VAPOR_OK && app,
       "app_create from template + data JSON");
    vapor_app_t* bad = (vapor_app_t*)0x1;   /* 用独立变量，避免失败调用覆盖 app */
    ck(A->app_create("x", "[]", 0, &bad) == VAPOR_ERR_TYPE_MISMATCH && bad == NULL,
       "app_create rejects non-dict data");
    char* t = app_render_s(app);
    ck(strcmp(t, "hello 1") == 0, "app_render -> hello 1");
    free(t);
    vapor_value_t* seven = A->value_int(7);
    t = app_set_s(app, "n", seven);
    ck(strcmp(t, "hello 7") == 0, "app_set renders new frame");
    free(t);
    A->value_release(seven);
    char* j = app_json_s(app, "snapshot");
    ck(strstr(j, "\"n\":7") != NULL, "app_json snapshot reflects state");
    free(j);
    j = app_json_s(app, "frames");
    ck(strstr(j, "hello 1") && strstr(j, "hello 7"), "app_json frames");
    free(j);
    j = app_json_s(app, "frame_stats");
    ck(strstr(j, "\"seq\"") != NULL, "app_json frame_stats");
    free(j);
    j = app_json_s(app, "no_such_view");
    ck(strstr(j, "unknown view") != NULL, "app_json unknown view is diagnostic");
    free(j);
    vapor_value_t* ev = NULL;
    ck(A->app_eval(app, "n + 1", &ev) == VAPOR_OK && A->value_get_int(ev) == 8,
       "app_eval uses app state ctx");
    A->value_release(ev);
    char* d = app_dispatch_s(app, "click", "", "[]");
    ck(strstr(d, "ui:") != NULL, "app_dispatch with no handler is diagnostic");
    free(d);
    size_t tn = A->app_frame_tick(app, 0, NULL, 0);
    char* fbuf = (char*)malloc(tn);
    A->app_frame_tick(app, 0, fbuf, tn);
    ck(strcmp(fbuf, "hello 7") == 0, "app_frame_tick renders");
    free(fbuf);
    size_t mn = A->app_mount(app, 0, NULL, 0);
    char* mbuf = (char*)malloc(mn);
    A->app_mount(app, 0, mbuf, mn);
    ck(strcmp(mbuf, "hello 7") == 0, "app_mount renders");
    free(mbuf);
    ck(A->app_inject_json(app, "{\"extra\":5}") == VAPOR_OK, "app_inject_json");
    vapor_value_t* pv = A->value_str("provided");
    ck(A->app_provide(app, "P", pv) == VAPOR_OK, "app_provide");
    A->value_release(pv);
    ck(A->app_on_key(app, "ENTER", "n * 2") == VAPOR_OK, "app_on_key");
    size_t kn = A->app_dispatch_key(app, "ENTER", "[]", NULL, 0);
    char* kbuf = (char*)malloc(kn);
    A->app_dispatch_key(app, "ENTER", "[]", kbuf, kn);
    ck(strstr(kbuf, "14") != NULL, "app_dispatch_key runs bound expression");
    free(kbuf);
    ck(A->app_unmount(app) == VAPOR_OK && A->app_close(app) == VAPOR_OK,
       "app_unmount / app_close");
    A->app_free(app);
    ck(1, "app_free");

    /* ---- 组件渲染器注册 ---- */
    memset(&CS, 0, sizeof(CS));
    vapor_component_desc_t cd;
    memset(&cd, 0, sizeof(cd));
    cd.struct_size = sizeof(cd); cd.abi_version = VAPOR_ABI_VERSION;
    cd.name = "badge"; cd.render = &comp_badge; cd.user = &CS;
    cd.destroy = &comp_destroy; cd.doc = "badge(label) demo";
    cd.abi_version = 999;
    ck(A->component_register(&cd) == VAPOR_ERR_BAD_VERSION, "component_register bad version");
    cd.abi_version = VAPOR_ABI_VERSION;
    ck(A->component_register(&cd) == VAPOR_OK, "component_register");
    ck(A->component_register(NULL) == VAPOR_ERR_INVALID_ARG, "component_register null");

    vapor_component_desc_t cd2;
    memset(&cd2, 0, sizeof(cd2));
    cd2.struct_size = sizeof(cd2); cd2.abi_version = VAPOR_ABI_VERSION;
    cd2.name = "rows"; cd2.render = &comp_rows; cd2.user = &CS;
    cd2.destroy = &comp_destroy;
    ck(A->component_register(&cd2) == VAPOR_OK, "component_register rows");
    ck(A->component_count() == 2, "component_count (ABI entries only)");
    char nb[64];
    A->component_name_at(0, nb, sizeof(nb));
    ck(strcmp(nb, "badge") == 0, "component_name_at sorted");
    j = (char*)malloc(A->component_info("badge", NULL, 0));
    size_t ci = A->component_info("badge", NULL, 0);
    A->component_info("badge", j, ci);
    ck(strstr(j, "\"builtin\":false") && strstr(j, "badge(label) demo"),
       "component_info / doc");
    free(j);
    size_t cia = A->component_info(NULL, NULL, 0);
    char* all = (char*)malloc(cia);
    A->component_info(NULL, all, cia);
    ck(strstr(all, "badge") && strstr(all, "rows"), "component_info all");
    free(all);

    /* ---- 用 JSON VNode 挂载自定义 tag，走完整渲染管线 ---- */
    vapor_app_t* ca = NULL;
    ck(A->app_create_json(badge_vnode(), "{\"n\":7}", 40, &ca) == VAPOR_OK && ca,
       "app_create_json with VNode root");
    t = app_render_s(ca);
    ck(strncmp(t, "badge:C-TAG:14:hi 7:40:", 23) == 0,
       "custom tag rendered via ctx_eval/interp/prop/width/region/child");
    ck(CS.renders >= 1 && CS.last_width == 40 && strcmp(CS.last_tag, "badge") == 0,
       "component ctx tag/width observed");
    free(t);
    A->app_free(ca);

    vapor_app_t* ra = NULL;
    cd2.name = "rows";
    char rows_vnode[256];
    snprintf(rows_vnode, sizeof(rows_vnode),
             "{\"__vnode__\":true,\"tag\":\"rows\",\"props\":{},"
             "\"children\":[],\"text\":\"\",\"on\":{},\"key\":null}");
    ck(A->app_create_json(rows_vnode, "{}", 40, &ra) == VAPOR_OK, "app_create_json rows");
    t = app_render_s(ra);
    ck(strcmp(t, "row-1\nrow-2") == 0, "component returning list -> multiple lines");
    free(t);
    A->app_free(ra);

    /* 组件错误渲染成 <ComponentError: ...>，不中断帧 */
    vapor_component_desc_t cb;
    memset(&cb, 0, sizeof(cb));
    cb.struct_size = sizeof(cb); cb.abi_version = VAPOR_ABI_VERSION;
    cb.name = "broken"; cb.render = &comp_broken; cb.user = &CS;
    cb.destroy = &comp_destroy;
    ck(A->component_register(&cb) == VAPOR_OK, "component_register broken");
    vapor_app_t* ba = NULL;
    char bv[256];
    snprintf(bv, sizeof(bv), "{\"__vnode__\":true,\"tag\":\"broken\",\"props\":{},"
             "\"children\":[],\"text\":\"\",\"on\":{},\"key\":null}");
    A->app_create_json(bv, "{}", 40, &ba);
    t = app_render_s(ba);
    ck(strstr(t, "ComponentError") != NULL, "component error rendered, frame not broken");
    free(t);
    A->app_free(ba);

    /* ---- 注销与 destroy ---- */
    ck(A->component_unregister("badge") == VAPOR_OK &&
       A->component_unregister("badge") == VAPOR_ERR_NOT_FOUND, "component_unregister");
    ck(CS.destroyed == 1, "component_unregister calls destroy");
    ck(A->component_count() == 2, "component_count after unregister");
    A->component_unregister("rows");
    A->component_unregister("broken");
    ck(A->component_count() == 0, "component registry cleared");
    ck(CS.destroyed == 3, "all destroy callbacks fired");

    /* ---- 可选：插件注册组件 + 卸载回滚 ---- */
    if (argc > 1) {
        vapor_plugin_t* p = NULL;
        ck(A->plugin_load(argv[1], &p) == VAPOR_OK && p != NULL, "component plugin load");
        if (p) {
            ck(A->component_count() == 1, "plugin registered component");
            vapor_app_t* pa = NULL;
            char pv2[256];
            snprintf(pv2, sizeof(pv2),
                     "{\"__vnode__\":true,\"tag\":\"plugtag\",\"props\":{},"
                     "\"children\":[],\"text\":\"\",\"on\":{},\"key\":null}");
            A->app_create_json(pv2, "{}", 40, &pa);
            t = app_render_s(pa);
            ck(strcmp(t, "from-plugin") == 0, "plugin component renders");
            free(t);
            A->app_free(pa);
            A->plugin_unload(p);
            ck(A->component_count() == 0, "plugin_unload rolls back component registration");
        }
    }

    printf(fails ? "R3 TESTS FAILED: %d\n" : "R3 ALL PASS (%d)\n", fails);
    return fails ? 1 : 0;
}
