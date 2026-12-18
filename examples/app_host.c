/* -*- coding: utf-8 -*-
 * R3 演示：纯 C 宿主驱动一个完整 Vapor 应用。
 *
 *   gcc -std=c99 -Iinclude examples/app_host.c libvapor.a \
 *       -lstdc++ -ldl -lm -pthread -o app_host && ./app_host
 *
 * 串起 R2（IO 后端、宿主服务）与 R3（App 控制面、组件渲染器）：
 * 创建 → 渲染 → set → 事件 → 帧 → mount → 快照 → 卸载，
 * 输出全程由 C 侧 io.write 捕获，不触碰 stdout 终端。
 */
#include "vapor/expr_abi.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const vapor_abi_t* A = NULL;

typedef struct { char out[8192]; size_t n; int flushes; } io_state_t;
static io_state_t IO;

static vapor_status_t VAPOR_CALL io_write(void* u, const char* b, size_t n) {
    io_state_t* s = (io_state_t*)u;
    if (s->n + n < sizeof(s->out)) { memcpy(s->out + s->n, b, n); s->n += n; }
    return VAPOR_OK;
}
static vapor_status_t VAPOR_CALL io_flush(void* u) { ((io_state_t*)u)->flushes++; return VAPOR_OK; }
static vapor_status_t VAPOR_CALL io_dims(void* u, int32_t* w, int32_t* h) {
    (void)u; *w = 80; *h = 24; return VAPOR_OK;
}
static int32_t VAPOR_CALL io_tty(void* u) { (void)u; return 0; }
static double VAPOR_CALL io_now(void* u) { (void)u; return 1.25; }

/* 自定义组件：用 ctx 访问器读状态、插值、属性，返回渲染行 */
static vapor_status_t VAPOR_CALL render_greet(void* user, vapor_component_ctx_t* c,
                                              vapor_value_t** out) {
    (void)user;
    vapor_value_t* n = NULL;
    A->ctx_eval(c, "n", &n);
    char tag[64], inter[128];
    A->ctx_tag(c, tag, sizeof(tag));
    A->ctx_interp(c, "count={{ n }}", inter, sizeof(inter));
    vapor_value_t* label = NULL;
    A->ctx_prop(c, "label", &label);
    char lb[128];
    A->value_str_copy(label, lb, sizeof(lb));
    char msg[256];
    int len = snprintf(msg, sizeof(msg), "%s[%s] %s w=%d",
                       lb, tag, inter, A->ctx_width(c));
    *out = A->value_strn(msg, (size_t)len);
    A->value_release(n); A->value_release(label);
    return VAPOR_OK;
}

static char* app_render_s(vapor_app_t* a) {
    size_t n = A->app_render(a, NULL, 0);
    char* b = (char*)malloc(n);
    A->app_render(a, b, n);
    return b;
}
static char* app_json_s(vapor_app_t* a, const char* what) {
    size_t n = A->app_json(a, what, NULL, 0);
    char* b = (char*)malloc(n);
    A->app_json(a, what, b, n);
    return b;
}

int main(void) {
    A = vapor_abi_table();
    if (A->struct_size < VAPOR_ABI_SIZE_R3) { fprintf(stderr, "R3 required\n"); return 1; }

    memset(&IO, 0, sizeof(IO));
    vapor_io_t io;
    memset(&io, 0, sizeof(io));
    io.struct_size = sizeof(io); io.abi_version = VAPOR_ABI_VERSION;
    io.write = &io_write; io.flush = &io_flush; io.dimensions = &io_dims;
    io.is_tty = &io_tty; io.now = &io_now; io.user = &IO;
    A->io_install(&io);

    vapor_component_desc_t cd;
    memset(&cd, 0, sizeof(cd));
    cd.struct_size = sizeof(cd); cd.abi_version = VAPOR_ABI_VERSION;
    cd.name = "greet_tag"; cd.render = &render_greet; cd.doc = "greet_tag demo";
    vapor_status_t st = A->component_register(&cd);

    vapor_app_t* app = NULL;
    /* JSON VNode 根：一个 vbox，孩子是自定义组件 */
    const char* root =
        "{\"__vnode__\":true,\"tag\":\"vbox\",\"props\":{},\"text\":\"\","
        "\"on\":{},\"key\":null,\"children\":["
        "{\"__vnode__\":true,\"tag\":\"greet_tag\","
        "\"props\":{\"label\":\"APP:\"},\"children\":[],\"text\":\"\","
        "\"on\":{},\"key\":null}]}";
    if (st == VAPOR_OK) st = A->app_create_json(root, "{\"n\":1}", 60, &app);
    if (st != VAPOR_OK || !app) {
        fprintf(stderr, "setup failed: %s\n", vapor_status_message(st));
        return 1;
    }

    char* frame = app_render_s(app);
    printf("frame 1      : %s\n", frame); free(frame);

    vapor_value_t* nine = A->value_int(9);
    size_t sn = A->app_set(app, "n", nine, NULL, 0);
    char* sbuf = (char*)malloc(sn);
    A->app_set(app, "n", nine, sbuf, sn);
    printf("after set    : %s\n", sbuf);
    free(sbuf); A->value_release(nine);

    size_t dn = A->app_dispatch(app, "click", "", "[]", NULL, 0);
    char* dbuf = (char*)malloc(dn);
    A->app_dispatch(app, "click", "", "[]", dbuf, dn);
    printf("dispatch     : %s\n", dbuf); free(dbuf);

    size_t fn = A->app_frame_tick(app, 0, NULL, 0);
    char* fbuf = (char*)malloc(fn);
    A->app_frame_tick(app, 0, fbuf, fn);
    printf("frame_tick   : %s\n", fbuf); free(fbuf);

    size_t mn = A->app_mount(app, 0, NULL, 0);
    char* mbuf = (char*)malloc(mn);
    A->app_mount(app, 0, mbuf, mn);
    printf("mount        : %s\n", mbuf); free(mbuf);

    char* snap = app_json_s(app, "snapshot");
    printf("snapshot     : %s\n", snap); free(snap);
    char* stats = app_json_s(app, "frame_stats");
    printf("frame_stats  : %s\n", stats); free(stats);
    char* frames = app_json_s(app, "frames");
    printf("frames       : %s\n", frames); free(frames);

    vapor_value_t* ev = NULL;
    A->app_eval(app, "n * 3", &ev);
    printf("app_eval     : %lld\n", (long long)A->value_get_int(ev));
    A->value_release(ev);

    A->app_unmount(app);
    A->app_close(app);
    A->app_free(app);
    A->component_unregister("greet_tag");
    A->io_clear();
    printf("io captured  : %zu bytes, %d flushes\n", IO.n, IO.flushes);
    return 0;
}
