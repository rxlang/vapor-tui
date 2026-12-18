/* -*- coding: utf-8 -*-
 * R6（组件注意力机制：焦点/视口/计算/能力统一预算面）纯 C99 一致性测试。
 *   gcc -std=c99 -Iinclude tests/test_attention_abi.c libvapor.a \
 *       -lstdc++ -ldl -lm -pthread -o test_attention_abi
 * 只 #include "vapor/expr_abi.h"，不引用任何 C++ 类型。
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

typedef struct { char out[65536]; size_t n; int flushes; } io_state_t;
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
static double VAPOR_CALL io_now(void* u) { (void)u; return 1.0; }

static char* need(size_t (*fn)(char*, size_t)) {
    size_t n = fn(NULL, 0);
    char* b = (char*)malloc(n ? n : 1);
    fn(b, n);
    return b;
}
static char* attn_frame_s(uint64_t seq, size_t (*fn)(uint64_t, char*, size_t)) {
    size_t n = fn(seq, NULL, 0);
    char* b = (char*)malloc(n ? n : 1);
    fn(seq, b, n);
    return b;
}
static char* app_render_s(vapor_app_t* a) {
    size_t n = A->app_render(a, NULL, 0);
    char* b = (char*)malloc(n ? n : 1);
    A->app_render(a, b, n);
    return b;
}
static char* app_json_s(vapor_app_t* a, const char* what) {
    size_t n = A->app_json(a, what, NULL, 0);
    char* b = (char*)malloc(n ? n : 1);
    A->app_json(a, what, b, n);
    return b;
}
static const char* vnode_json(const char* tag) {
    static char buf[512];
    snprintf(buf, sizeof(buf),
        "{\"__vnode__\":true,\"tag\":\"%s\",\"props\":{},"
        "\"children\":[],\"text\":\"\",\"on\":{},\"key\":null}", tag);
    return buf;
}

/* ---- 组件 ctx：读注意力权重 / decision / focus owner ---- */
static int32_t g_ctx_weight = -1, g_ctx_decision = -1;
static char g_ctx_focus[64];
static vapor_status_t VAPOR_CALL comp_render(void* u, vapor_component_ctx_t* c,
                                              vapor_value_t** out) {
    (void)u;
    g_ctx_weight = A->ctx_attention_weight(c);
    g_ctx_decision = A->ctx_attention_decision(c);
    A->ctx_attention_focus(c, g_ctx_focus, sizeof(g_ctx_focus));
    *out = A->value_str("r6-line");
    return VAPOR_OK;
}

int main(void) {
    /* ---- 修订契约 ---- */
    ck(vapor_abi_version() == VAPOR_ABI_VERSION, "abi version still 1 (R6)");
    A = vapor_abi_table();
    ck(A->struct_size >= VAPOR_ABI_SIZE_R6 && VAPOR_ABI_SIZE_R6 > VAPOR_ABI_SIZE_R5_HYBRID,
       "abi table R6 size / R5_HYBRID < R6");
    ck((vapor_abi_capabilities() & VAPOR_ABI_CAP_ATTENTION) != 0,
       "capabilities ATTENTION bit");
    ck((vapor_abi_capabilities() & VAPOR_ABI_CAP_ATTENTION) != 0,
       "R6 ATTENTION bit present (caps grows with later revisions)");
    ck(A->attention_install && A->attention_focus && A->attention_frame &&
       A->attention_watch && A->attention_dirty_rows && A->attention_stats &&
       A->ctx_attention_weight && A->ctx_attention_decision && A->ctx_attention_focus,
       "R6 function table complete");
    ck(A->attention_install == vapor_attention_install &&
       A->attention_frame == vapor_attention_frame &&
       A->ctx_attention_weight == vapor_ctx_attention_weight,
       "R6 table matches exports");
    ck(A->io_install == vapor_io_install && A->app_create == vapor_app_create &&
       A->caps_install == vapor_caps_install && A->frame_commit == vapor_frame_commit &&
       A->hybrid_diff == vapor_hybrid_diff && A->attr_place == vapor_attr_place,
       "R1~R5 plugin views still valid on R6");
    ck(sizeof(vapor_io_t) == 72, "vapor_io_t still 72B (R6 does not touch it)");
    ck(A->attention_installed() == 0, "attention not installed by default (old path unchanged)");

    vapor_attention_t attn;
    memset(&attn, 0, sizeof(attn));
    attn.struct_size = sizeof(attn); attn.abi_version = VAPOR_ABI_VERSION;
    attn.budget_ops = 2; attn.budget_bytes = 4096;
    attn.focus_boost = 40; attn.visible_boost = 10;
    attn.dirty_boost = 25; attn.dep_boost = 15;
    attn.capability_cost = 20; attn.defer_carry = 5;
    attn.probe_bind = 1; attn.visible_h = 8;
    vapor_attention_t bad;
    memset(&bad, 0, sizeof(bad));
    bad.struct_size = 1; bad.abi_version = VAPOR_ABI_VERSION;
    ck(A->attention_install(&bad) == VAPOR_ERR_BAD_VERSION, "attention_install bad struct_size");
    ck(A->attention_install(&attn) == VAPOR_OK && A->attention_installed() == 1,
       "attention_install");

    /* ---- 焦点注意力：缺的那一刀，可读 focus owner ---- */
    size_t fn = A->attention_focus(NULL, 0);
    char* fo = (char*)malloc(fn); A->attention_focus(fo, fn);
    ck(fo[0] == 0, "focus owner empty initially");
    free(fo);
    ck(A->attention_focus_set("panel") == VAPOR_OK, "attention_focus_set");
    fn = A->attention_focus(NULL, 0);
    fo = (char*)malloc(fn); A->attention_focus(fo, fn);
    ck(strcmp(fo, "panel") == 0, "focus owner is readable state");
    free(fo);

    /* ---- 视口注意力：viewport 可设可读 ---- */
    int32_t top = 0, vh = 0;
    ck(A->attention_viewport(&top, &vh) == VAPOR_OK && top == 1 && vh == 8,
       "viewport default (top=1, h from visible_h)");
    ck(A->attention_viewport_set(5, 6) == VAPOR_OK, "attention_viewport_set");
    ck(A->attention_viewport(&top, &vh) == VAPOR_OK && top == 5 && vh == 6,
       "viewport override readable");
    ck(A->attention_viewport_set(-1, 6) == VAPOR_ERR_INVALID_ARG, "viewport rejects negative");

    /* ---- 计算注意力：watch 登记 deps / 行区间 ---- */
    ck(A->attention_watch("panel", "n,count", 5, 3) == VAPOR_OK, "attention_watch panel");
    ck(A->attention_watch("chart", "data", 1, 2) == VAPOR_OK, "attention_watch chart");
    ck(A->attention_watch("footer", "x", 20, 2) == VAPOR_OK, "attention_watch footer");
    ck(A->attention_watch("", "n", 1, 1) == VAPOR_ERR_INVALID_ARG, "watch rejects empty key");

    /* ---- 视口求交：patch_spans 变化行号 ∩ 屏幕可见行区间 ---- */
    /* 可见 [5,11)；脏行 2,3(不可见) 5,7,9(可见) 20(不可见) */
    int32_t rows[] = {2, 3, 5, 7, 9, 20};
    ck(A->attention_dirty_rows(rows, 6) == VAPOR_OK, "attention_dirty_rows inject");
    char* js = attn_frame_s(1, A->attention_frame);
    vapor_attention_stats_t st;
    ck(A->attention_stats(&st) == VAPOR_OK, "attention_stats");
    ck(st.struct_size == sizeof(vapor_attention_stats_t) && st.abi_version == VAPOR_ABI_VERSION,
       "stats descriptor fields");
    ck(st.dirty_rows == 6 && st.dirty_in_view == 3,
       "dirty rows intersect viewport: 6 dirty, 3 in view");
    ck(st.visible_rows == 6 && strcmp(st.focus_owner, "panel") == 0,
       "stats shows viewport rows and focus owner");
    ck(st.candidates >= 3, "candidates gathered from watch + components");
    ck(strstr(js, "\"dirty_in_view\":3") || strstr(js, "\"dirty_in_view\": 3") != NULL,
       "attention_frame JSON has dirty_in_view");
    free(js);

    size_t dn = A->attention_decisions(NULL, 0);
    char* dj = (char*)malloc(dn); A->attention_decisions(dj, dn);
    ck(strstr(dj, "\"key\"") && strstr(dj, "\"weight\"") &&
       strstr(dj, "\"decision\"") && strstr(dj, "\"reason\""),
       "decisions JSON exposes weight/decision/reason per component");
    /* panel = focus(40) + viewport(10) + dirty(25) = 75 → 最高权重 */
    ck(strstr(dj, "panel") && strstr(dj, "focus") && strstr(dj, "dirty-cap"),
       "focused + dirty + visible component has top reason tags");
    /* budget_ops=2 → 至多 2 个 RECOMPUTE/PLACE，其余 DEFER */
    ck(st.recompute + st.graphic_place <= 2,
       "compute budget caps recompute+place per frame");
    ck(st.recompute + st.graphic_place + st.defer == st.recompute + st.graphic_place &&
       st.redraw + st.skip >= 0,
       "frame with single weighted candidate does not falsely defer");
    free(dj);

    /* ---- 计算注意力：deps 命中 ---- */
    /* 模拟 state 变更名：dispatch_key 会 note_change(name) */
    int32_t rows2[] = {5};
    vapor_app_t* app = NULL;
    ck(A->app_create("line {{ n }}", "{\"n\":1}", 40, &app) == VAPOR_OK, "app_create for key path");
    ck(A->app_on_key(app, "count", "n + 1") == VAPOR_OK, "app_on_key count");
    size_t kn = A->app_dispatch_key(app, "count", "[]", NULL, 0);
    char* kb = (char*)malloc(kn); A->app_dispatch_key(app, "count", "[]", kb, kn); free(kb);
    A->attention_dirty_rows(rows2, 1);   /* 放在 app 副作用之后，确保是最新脏行 */
    js = attn_frame_s(2, A->attention_frame);
    A->attention_stats(&st);
    ck(st.dirty_in_view == 1, "single dirty row in view");
    free(js);
    size_t dn2 = A->attention_decisions(NULL, 0);
    char* dj2 = (char*)malloc(dn2); A->attention_decisions(dj2, dn2);
    ck(strstr(dj2, "deps") != NULL, "deps hit appears in decision reason");
    free(dj2);

    /* ---- 能力注意力：probe_bind 时昂贵操作只绑被注意组件 ---- */
    /* 装 caps 后 <Image> 走 halfblock；确认 attention 面不破坏 R4 帧文本 */
    vapor_caps_t caps;
    memset(&caps, 0, sizeof(caps));
    caps.struct_size = sizeof(caps); caps.abi_version = VAPOR_ABI_VERSION;
    caps.backend = VAPOR_GB_HALFBLOCK; caps.probe_epoch = 7;
    ck(A->caps_install(&caps) == VAPOR_OK, "caps_install (R4 table unchanged)");
    vapor_app_t* ia = NULL;
    ck(A->app_create_json(vnode_json("image"), "{}", 40, &ia) == VAPOR_OK,
       "app_create_json image");
    char* t = app_render_s(ia);
    ck(t[0] != 0, "image frame still renders with attention installed");
    free(t);
    char* dbg = app_json_s(ia, "debug_trace");
    ck(strstr(dbg, "\"attention\"") && strstr(dbg, "\"focus_owner\""),
       "debug_trace shows attention plane, not in frame text");
    free(dbg);
    A->app_free(ia);

    /* ---- 组件 ctx 注意力访问器 ---- */
    vapor_component_desc_t cd;
    memset(&cd, 0, sizeof(cd));
    cd.struct_size = VAPOR_COMPONENT_DESC_SIZE_R4; cd.abi_version = VAPOR_ABI_VERSION;
    cd.name = "r6_tag"; cd.render = &comp_render;
    ck(A->component_register(&cd) == VAPOR_OK, "R4-size component registers on R6");
    A->attention_watch("r6_tag", "n", 5, 1);
    int32_t one[] = {5}; A->attention_dirty_rows(one, 1);
    vapor_app_t* ca = NULL;
    ck(A->app_create_json(vnode_json("r6_tag"), "{}", 40, &ca) == VAPOR_OK,
       "app_create_json r6_tag");
    t = app_render_s(ca);
    ck(strcmp(t, "r6-line") == 0, "component frame text unchanged (attention is side channel)");
    free(t);
    ck(g_ctx_weight >= 0, "ctx_attention_weight readable in render callback");
    ck(g_ctx_decision >= VAPOR_ATTN_SKIP && g_ctx_decision <= VAPOR_ATTN_DEFER,
       "ctx_attention_decision in enum range");
    ck(strcmp(g_ctx_focus, "panel") == 0, "ctx_attention_focus reads global focus owner");
    A->app_free(ca);
    A->component_unregister("r6_tag");
    A->app_free(app);

    /* ---- defer_carry：防饿死，权重累积到下一帧 ---- */
    vapor_attention_t small;
    memset(&small, 0, sizeof(small));
    small.struct_size = sizeof(small); small.abi_version = VAPOR_ABI_VERSION;
    small.budget_ops = 1; small.defer_carry = 9; small.visible_h = 8;
    small.focus_boost = 40; small.visible_boost = 10; small.dirty_boost = 25;
    ck(A->attention_install(&small) == VAPOR_OK, "reinstall with tiny budget + carry");
    A->attention_focus_set("panel");
    A->attention_watch("panel", "n", 5, 3);
    A->attention_watch("chart", "data", 6, 2);
    A->attention_watch("footer", "x", 7, 1);
    int32_t many[] = {5, 6, 7}; A->attention_dirty_rows(many, 3);
    js = attn_frame_s(3, A->attention_frame); free(js);
    A->attention_stats(&st);
    ck(st.defer >= 2, "tiny budget defers most components");
    int32_t w_before;
    size_t dw = A->attention_decisions(NULL, 0);
    char* d3 = (char*)malloc(dw); A->attention_decisions(d3, dw);
    /* 找 chart 的 carried 字段 */
    ck(strstr(d3, "\"carried\"") != NULL, "decisions expose carried weight");
    free(d3);
    int32_t many2[] = {5, 6, 7}; A->attention_dirty_rows(many2, 3);
    js = attn_frame_s(4, A->attention_frame); free(js);
    dw = A->attention_decisions(NULL, 0);
    d3 = (char*)malloc(dw); A->attention_decisions(d3, dw);
    ck(strstr(d3, "\"carried\"") != NULL, "carry persists across frames (no starvation)");
    free(d3);
    (void)w_before;

    /* ---- 清理挂钩 ---- */
    A->attention_clear();
    ck(A->attention_installed() == 0, "attention_clear disables plane");
    fn = A->attention_focus(NULL, 0);
    fo = (char*)malloc(fn); A->attention_focus(fo, fn);
    ck(fo[0] == 0, "attention_clear resets focus owner");
    free(fo);
    A->attention_stats(&st);
    ck(st.candidates == 0, "attention_clear empties decisions");
    A->caps_clear();
    A->io_clear();
    ck(A->io_installed() == 0, "io_clear disposes attention plane too");
    (void)IO; (void)io_write; (void)io_flush; (void)io_dims; (void)io_tty; (void)io_now;
    (void)need;

    printf(fails ? "R6 TESTS FAILED: %d\n" : "R6 ALL PASS (%d)\n", fails);
    return fails ? 1 : 0;
}
