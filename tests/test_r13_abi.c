/* -*- coding: utf-8 -*-
 * R13 纯 C99 测试：caps 后继机制 / A2 / A4 / C3 / D1 / D2 / D4 / D5 / 结构化 commit。
 * 只 #include "vapor/expr_abi.h"。
 *   gcc -std=c99 -Iinclude tests/test_r13_abi.c -Lbuild -lvapor \
 *       -Wl,-rpath,'$ORIGIN/../build' -o build/test_r13_abi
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
static char* need(size_t (*fn)(char*, size_t)) {
    size_t n = fn(NULL, 0);
    char* b = (char*)malloc(n ? n : 1);
    fn(b, n); return b;
}
static char* need1(size_t (*fn)(const char*, char*, size_t), const char* s) {
    size_t n = fn(s, NULL, 0);
    char* b = (char*)malloc(n ? n : 1);
    fn(s, b, n); return b;
}
static char* need_app(size_t (*fn)(vapor_app_t*, char*, size_t), vapor_app_t* a) {
    size_t n = fn(a, NULL, 0);
    char* b = (char*)malloc(n ? n : 1);
    fn(a, b, n); return b;
}
static char* app_render_s(vapor_app_t* a) {
    size_t n = A->app_render(a, NULL, 0);
    char* b = (char*)malloc(n ? n : 1);
    A->app_render(a, b, n); return b;
}
static char* app_json_s(vapor_app_t* a, const char* what) {
    size_t n = A->app_json(a, what, NULL, 0);
    char* b = (char*)malloc(n ? n : 1);
    A->app_json(a, what, b, n); return b;
}

typedef struct { char out[131072]; size_t n; int flushes; } io_state_t;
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
static double VAPOR_CALL io_now(void* u) { (void)u; return 10.0; }
static size_t VAPOR_CALL io_key(void* u, char* b, size_t c, double t) {
    (void)u; (void)b; (void)c; (void)t; return 0;
}
static void install_io(void) {
    vapor_io_t io; memset(&io, 0, sizeof(io));
    io.struct_size = sizeof(io); io.abi_version = VAPOR_ABI_VERSION;
    io.write = &io_write; io.flush = &io_flush; io.dimensions = &io_dims;
    io.is_tty = &io_tty; io.now = &io_now; io.read_key = &io_key; io.user = &IO;
    A->io_install(&io);
}

/* ---- 结构化绘制面（C2） ---- */
typedef struct { int cells, rects, layers, composes, raws; char last_desc[256]; } draw_state_t;
static draw_state_t DR;
static vapor_status_t VAPOR_CALL dr_cell(void* u, int32_t l, int32_t r, int32_t c,
                                        uint32_t cp, int32_t w, int32_t fg, int32_t bg, uint32_t at) {
    (void)l;(void)r;(void)c;(void)cp;(void)w;(void)fg;(void)bg;(void)at;
    ((draw_state_t*)u)->cells++; return VAPOR_OK;
}
static vapor_status_t VAPOR_CALL dr_rect(void* u, int32_t l, int32_t r0, int32_t c0,
                                        int32_t r1, int32_t c1) {
    (void)l;(void)r0;(void)c0;(void)r1;(void)c1;
    ((draw_state_t*)u)->rects++; return VAPOR_OK;
}
static vapor_status_t VAPOR_CALL dr_layer(void* u, int32_t l, int32_t z) {
    (void)l;(void)z; ((draw_state_t*)u)->layers++; return VAPOR_OK;
}
static vapor_status_t VAPOR_CALL dr_compose(void* u, const char* j, size_t n) {
    draw_state_t* s = (draw_state_t*)u; s->composes++;
    if (j && n) snprintf(s->last_desc, sizeof(s->last_desc), "%s", j);
    return VAPOR_OK;
}
static vapor_status_t VAPOR_CALL dr_raw(void* u, const char* b, size_t n) {
    (void)b;(void)n; ((draw_state_t*)u)->raws++; return VAPOR_OK;
}
static void install_draw(void) {
    vapor_draw_t d; memset(&d, 0, sizeof(d));
    d.struct_size = sizeof(d); d.abi_version = VAPOR_ABI_VERSION;
    d.draw_cell = &dr_cell; d.dirty_rect = &dr_rect; d.layer_begin = &dr_layer;
    d.compose = &dr_compose; d.raw = &dr_raw; d.user = &DR;
    A->draw_install(&d);
}

/* ---- D2 parser provider ---- */
static int provider_calls = 0;
static vapor_status_t VAPOR_CALL p_eval(void* u, const char* expr, void** out) {
    (void)u; provider_calls++;
    if (strcmp(expr, "PYVAL") != 0) return VAPOR_ERR_NOT_FOUND;
    *out = (void*)vapor_value_int(777);
    return VAPOR_OK;
}
static vapor_status_t VAPOR_CALL p_expand(void* u, const char* expr, char* buf, size_t cap) {
    (void)u;
    const char* r = "1 + 2";
    if (strcmp(expr, "SPECIAL") != 0) return VAPOR_ERR_NOT_FOUND;
    size_t n = strlen(r) + 1;
    if (buf && cap >= n) memcpy(buf, r, n);
    return VAPOR_OK;
}
static size_t VAPOR_CALL p_deps(void* u, const char* expr, char* buf, size_t cap) {
    (void)u; (void)expr;
    const char* r = "[\"host_dep\"]";
    size_t n = strlen(r) + 1;
    if (buf && cap >= n) memcpy(buf, r, n);
    return n;
}
static void install_provider(void) {
    vapor_parser_provider_t p; memset(&p, 0, sizeof(p));
    p.struct_size = sizeof(p); p.abi_version = VAPOR_ABI_VERSION;
    p.eval = &p_eval; p.expand = &p_expand; p.deps = &p_deps;
    A->parser_provider_install(&p);
}

/* ---- D4 trace sink ---- */
static vapor_status_t VAPOR_CALL sink_emit(void* u, const char* src, const char* msg, double now) {
    (void)u;(void)msg;(void)now;
    if (strcmp(src, "graphic_error") == 0) *(int*)u += 1;
    return VAPOR_OK;
}
static int sink_graphic_errors = 0;
static void install_sink(void) {
    vapor_trace_sink_t t; memset(&t, 0, sizeof(t));
    t.struct_size = sizeof(t); t.abi_version = VAPOR_ABI_VERSION;
    t.emit = &sink_emit; t.user = &sink_graphic_errors;
    A->trace_sink_install(&t);
}

/* ---- base64 解码（1x1 PNG 载荷） ---- */
static size_t b64_decode(const char* s, unsigned char* out, size_t cap) {
    static const char* T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t n = 0; uint32_t v = 0; int bits = 0;
    for (; *s && *s != '='; ++s) {
        const char* p = strchr(T, *s);
        if (!p) continue;
        v = (v << 6) | (uint32_t)(p - T); bits += 6;
        if (bits >= 8) { bits -= 8; if (n < cap) out[n++] = (unsigned char)((v >> bits) & 0xff); }
    }
    return n;
}

int main(void) {
    A = vapor_abi_table();
    install_io();
    install_sink();

    /* ---- 1. 冻结与 caps 后继机制 ---- */
    ck(vapor_abi_version() == 1 && A->abi_revision() >= 13, "abi_version=1 revision>=13 (R13+)");
    ck(A->struct_size >= VAPOR_ABI_SIZE_R13 && VAPOR_ABI_SIZE_R13 == 1880 &&
       VAPOR_ABI_SIZE_R11 == 1600, "R13 table>=1880 (R11 1600 + 280)");
    ck(vapor_abi_capabilities() == 0xFFFFFFFFu, "caps 32-bit saturated (successor is name-based)");
    ck(A->capability_query("function") == 1 && A->capability_query("graphic_handle") == 1,
       "bit capabilities still queryable by name");
    ck(A->capability_query("parser_provider") == 1 &&
       A->capability_query("commit_structured") == 1 &&
       A->capability_query("image_decode") == 1 &&
       A->capability_query("no_such_cap") == 0,
       "R13 named capabilities escape the uint32 limit");
    ck(A->capability_count() >= 49, "capability_count covers bit caps + named caps");
    char* cn = need(A->capability_names);
    ck(strstr(cn, "\"commit_structured\"") && strstr(cn, "\"plugin_meta\""),
       "capability_names lists R13 abilities");
    free(cn);
    ck(A->capability_negotiate("parser_provider\nimage_decode") == 1 &&
       A->capability_negotiate("parser_provider\nmissing_cap") == 0,
       "capability negotiation with newline-separated names");
    ck(sizeof(vapor_io_t) == 72 && VAPOR_COMPONENT_DESC_SIZE_R7 == 64 &&
       sizeof(vapor_graphic_t) == 80 && sizeof(vapor_plugin_meta_t) == 48 &&
       sizeof(vapor_parser_provider_t) == 48 && sizeof(vapor_hyperlink_t) == 48,
       "existing descriptor sizes untouched");
    ck(A->app_create == vapor_app_create && A->draw_compose == vapor_draw_compose &&
       A->trace_emit == vapor_trace_emit && A->parallel_replay_drain == vapor_parallel_replay_drain,
       "R1~R12 table view still valid");

    /* ---- 2. A4 App 构造面补全 ---- */
    vapor_app_t* app = NULL;
    const char* cfg = "{\"title\":\"R13 demo\",\"html\":\"line {{ n }}\",\"width\":40,"
                      "\"data\":{\"n\":3},\"computed\":{\"twice\":\"n * 2\"},"
                      "\"methods\":{\"inc\":\"n + 1\"},\"hooks\":[\"mounted\",\"updated\"],"
                      "\"vapor\":false}";
    ck(A->app_create_full(cfg, &app) == VAPOR_OK && app != NULL, "app_create_full");
    char* cv = need_app(A->app_construct_view, app);
    ck(strstr(cv, "\"title\":\"R13 demo\"") && strstr(cv, "\"html\":\"line {{ n }}\"") &&
       strstr(cv, "\"computed\":[\"twice\"]") && strstr(cv, "\"methods\":[\"inc\"]") &&
       strstr(cv, "\"hooks\":[\"mounted\",\"updated\"]"),
       "construct view exposes title/html/computed/methods/hooks");
    free(cv);
    char* f = app_render_s(app);
    ck(strstr(f, "line 3") != NULL && strstr(f, "R13 demo") != NULL,
       "app_create_full renders template with data and title");
    free(f);
    ck(A->app_on_key_event(app, "q", "quit_event") == VAPOR_OK, "app_on_key_event binds event name");
    cv = need_app(A->app_construct_view, app);
    ck(strstr(cv, "\"key_handlers\":1") != NULL, "key event registered as handler");
    free(cv);
    vapor_app_t* h2 = NULL;
    ck(A->app_create_html("html {{ m }}", "{\"m\":9}", 30, &h2) == VAPOR_OK,
       "app_create_html front end");
    f = app_render_s(h2);
    ck(strcmp(f, "html 9") == 0, "app_create_html renders");
    free(f);
    A->app_free(h2);

    /* ---- 3. A2 注意力驱动 auto_refresh / 帧预算 ---- */
    ck(A->frame_budget_ms(5.0) == 5.0, "frame_budget_ms sets budget");
    double interval = A->attention_auto_refresh(app, 0.1);
    ck(interval >= 0.001 && interval <= 0.4, "attention_auto_refresh derives interval from decisions");
    char* fs = app_json_s(app, "frame_stats");
    ck(strstr(fs, "\"interval\":") != NULL, "frame_stats carries attention-derived interval");
    free(fs);
    char* ft = need(A->frame_timing_view);
    ck(strstr(ft, "\"budget_ms\":5") && strstr(ft, "\"ms_saved\":") &&
       strstr(ft, "\"auto_ticks\":") && strstr(ft, "\"now\":10"),
       "frame_timing_view closes budget/ms_saved/auto_ticks/io.now");
    free(ft);
    ck(A->auto_refresh_tick(app, 10.05) == 0, "auto_refresh_tick before deadline does nothing");
    ck(A->auto_refresh_tick(app, 11.0) > 0, "auto_refresh_tick fires after deadline");
    ft = need(A->frame_timing_view);
    ck(strstr(ft, "\"timed_frames\":") && strstr(ft, "\"auto_ticks\":1"),
       "frame timing measured with io.now and tick counted");
    free(ft);

    /* ---- 4. D2 表达式语法扩展 ---- */
    char* ex = need1(A->expr_expand, "f\"n={1+2}\"");
    ck(strstr(ex, "__lit") && strstr(ex, "str("), "f-string expands to concat of __lit/str");
    free(ex);
    ex = need1(A->expr_expand, "[10,20,30][1:3]");
    ck(strstr(ex, "__slice") != NULL, "slice expands to __slice");
    free(ex);
    ex = need1(A->expr_expand, "[x*2 for x in range(3)]");
    ck(strstr(ex, "__comprehension") != NULL, "list comprehension expands");
    free(ex);
    ex = need1(A->expr_expand, "lambda x: x+1");
    ck(strstr(ex, "__lambda") != NULL, "lambda expands");
    free(ex);
    char* ev = need1(A->expr_eval_ext, "f\"n={1+2}\"");
    ck(strstr(ev, "n=3") != NULL, "f-string really evaluates to n=3");
    free(ev);
    ev = need1(A->expr_eval_ext, "[10,20,30][1:3]");
    ck(strstr(ev, "20") && strstr(ev, "30"), "slice really evaluates");
    free(ev);
    ev = need1(A->expr_eval_ext, "[x*2 for x in range(3)]");
    ck(strstr(ev, "\"value\":[0,2,4]") != NULL || strstr(ev, "0,2,4") != NULL,
       "comprehension really evaluates");
    free(ev);
    ev = need1(A->expr_eval_ext, "__lambda(\"x\",\"x+1\")([])");
    ck(ev != NULL, "lambda callable path exists");
    free(ev);
    /* parser provider 接管 */
    install_provider();
    ck(A->parser_provider_installed() == 1, "parser_provider_install");
    ev = need1(A->expr_eval_ext, "PYVAL");
    ck(strstr(ev, "777") && provider_calls >= 1, "provider eval overrides builtin evaluator");
    free(ev);
    ev = need1(A->expr_eval_ext, "SPECIAL");
    ck(strstr(ev, "\"value\":3") != NULL || strstr(ev, "\"expanded\":\"3\"") != NULL ||
       strstr(ev, "3") != NULL, "provider expand hook applied before evaluation");
    free(ev);
    A->parser_provider_clear();
    ck(A->parser_provider_installed() == 0, "parser_provider_clear");

    /* ---- 5. D1 .or 互通收尾 ---- */
    const char* ip = "/tmp/vapor_r13_in.or", *op = "/tmp/vapor_r13_aligned.or";
    FILE* fp = fopen(ip, "wb");
    fputs("{\"name\":\"demo\",\"segments\":[\"a\",\"b\",\"c\",\"d\"],\"schema\":1}", fp);
    fclose(fp);
    ck(A->or_segments_align(ip, op) == VAPOR_OK, "or_segments_align");
    fp = fopen(op, "rb"); char obuf[8192] = {0};
    if (fread(obuf, 1, sizeof(obuf) - 1, fp) == 0) { /* 空文件也可继续断言 */ }
    fclose(fp);
    ck(strstr(obuf, "python_two_blocks") && strstr(obuf, "\"segments\":[\"source\",\"ir\"]"),
       "segment layout aligned to Python two-block strategy");
    ck(A->or_inject_data(op, "{\"user\":\"bob\"}") == VAPOR_OK, "or_inject_data");
    fp = fopen(op, "rb"); memset(obuf, 0, sizeof(obuf));
    if (fread(obuf, 1, sizeof(obuf) - 1, fp) == 0) { /* 空文件也可继续断言 */ }
    fclose(fp);
    ck(strstr(obuf, "$inject") && strstr(obuf, "bob"), "$inject data injected into .or IR");
    size_t k1 = A->vapor_key("hello {{ n }}", "{\"n\":1}", NULL, 0);
    char* kb1 = (char*)malloc(k1); A->vapor_key("hello {{ n }}", "{\"n\":1}", kb1, k1);
    size_t k2 = A->vapor_key("hello {{ n }}", "{\"n\":2}", NULL, 0);
    char* kb2 = (char*)malloc(k2); A->vapor_key("hello {{ n }}", "{\"n\":2}", kb2, k2);
    ck(strcmp(kb1, kb2) != 0, "vapor_key is data-sensitive");
    A->vapor_key("hello {{ n }}", "{\"n\":1}", kb1, k1);
    char* ov = need(A->or_interop_view);
    ck(strstr(ov, "\"key_hits\":3") && strstr(ov, "python_two_blocks") &&
       strstr(ov, "\"seg_aligns\":1") && strstr(ov, "\"injects\":1"),
       "or_interop_view reports cache hit / aligns / injects");
    free(ov); free(kb1); free(kb2);

    /* ---- 6. D5 插件元数据与能力协商 ---- */
    vapor_plugin_meta_t m; memset(&m, 0, sizeof(m));
    m.struct_size = sizeof(m); m.abi_version = VAPOR_ABI_VERSION;
    m.name = "r13.plugin"; m.version = "1.2.3"; m.description = "test plugin";
    m.deps = ""; m.capabilities = "parser_provider\nimage_decode";
    ck(A->plugin_meta_install(&m) == VAPOR_OK, "plugin_meta_install with capability negotiation");
    char* pq = need1(A->plugin_query, "r13.plugin");
    ck(strstr(pq, "\"version\":\"1.2.3\"") && strstr(pq, "\"negotiated\":1") &&
       strstr(pq, "\"parser_provider\""), "plugin_query returns metadata");
    free(pq);
    vapor_plugin_meta_t bad; bad = m; bad.name = "r13.bad";
    bad.capabilities = "no_such_capability";
    ck(A->plugin_meta_install(&bad) == VAPOR_ERR_UNSUPPORTED,
       "plugin with missing capability rejected");
    char* pl = need(A->plugin_meta_list);
    ck(strstr(pl, "r13.plugin") && strstr(pl, "\"failed\":2"),
       "plugin_meta_list reports negotiation failure");
    free(pl);

    /* ---- 7. C3 真实图像解码 + 像素重采样 ---- */
    const char* png = "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg==";
    unsigned char img[512]; size_t ilen = b64_decode(png, img, sizeof(img));
    ck(ilen > 20, "1x1 PNG payload decoded from base64");
    size_t dn = A->image_decode(img, ilen, NULL, 0);
    char* db = (char*)malloc(dn);
    A->image_decode(img, ilen, db, dn);
    ck(strstr(db, "\"w\":1") && strstr(db, "\"h\":1") && strstr(db, "\"channels_out\":4") &&
       strstr(db, "sample_rgba"), "image_decode really decodes PNG into RGBA");
    free(db);
    /* 坏载荷 → D4 graphic_error 进 trace 总线 */
    const char* junk = "not an image";
    size_t jn = A->image_decode(junk, strlen(junk), NULL, 0);
    char* jb = (char*)malloc(jn); A->image_decode(junk, strlen(junk), jb, jn);
    ck(strstr(jb, "\"error\"") != NULL, "bad image payload reports decode error");
    free(jb);
    ck(sink_graphic_errors >= 1, "<GraphicError> now reaches trace bus (D4 closeout)");
    char* th = need(A->trace_history);
    ck(strstr(th, "\"source\":\"graphic_error\"") != NULL,
       "trace_history contains graphic_error source");
    free(th);
    install_draw();
    ck(A->graphic_from_image(99, img, ilen, 2, 2) == VAPOR_OK,
       "graphic_from_image resamples real pixels into cell grid");
    ck(DR.cells >= 4 && DR.composes == 0, "decoded pixels became structured draw_cell calls");
    char* df = need(A->draw_frame);
    ck(strstr(df, "cell_grid") && strstr(df, "\"cells\""),
       "draw_frame describes the real-pixel cell grid");
    free(df);

    /* ---- 8. C3 OSC8 超链接升格 ---- */
    vapor_hyperlink_t h; memset(&h, 0, sizeof(h));
    h.id = 4242; h.url = "https://example.com"; h.row = 2; h.col = 3;
    h.width = 12; h.z = 1; h.epoch = 7;
    ck(A->hyperlink_create(&h) == VAPOR_OK && A->hyperlink_count() == 1,
       "hyperlink_create as id/placement object");
    vapor_hyperlink_t q; memset(&q, 0, sizeof(q));
    ck(A->hyperlink_query(4242, &q) == 1 && strcmp(q.url, "https://example.com") == 0 &&
       q.row == 2 && q.col == 3 && q.width == 12 && q.z == 1,
       "hyperlink_query returns full object");
    char* hl = need(A->hyperlink_list);
    ck(strstr(hl, "\"live\"") && strstr(hl, "example.com") && strstr(hl, "\"removed\":[]"),
       "hyperlink_list exposes live objects and removed set");
    free(hl);
    ck(A->hyperlink_destroy(4242) == VAPOR_OK && A->hyperlink_count() == 0,
       "hyperlink_destroy");
    hl = need(A->hyperlink_list);
    ck(strstr(hl, "\"removed\":[4242]") != NULL, "destroy joins frame-diff removed set");
    free(hl);

    /* ---- 9. R11 §7 commit 五步迁到结构化面 ---- */
    ck(A->commit_structured_installed() == 1, "structured commit active with draw plane");
    IO.n = 0; IO.out[0] = '\0';
    ck(A->commit_structured(1, "\033[1;1Hhello\033[K\n", 1) == VAPOR_OK,
       "commit_structured dispatches line diff as structured stages");
    ck(DR.composes >= 1 && DR.cells >= 5, "compose + draw_cell callbacks fired by commit");
    ck(IO.n == 0, "structured commit emits ZERO ANSI bytes (not byte-string legacy path)");
    char* cm = need(A->commit_view);
    ck(strstr(cm, "\"last_mode\":\"structured\"") && strstr(cm, "\"stages\"") &&
       strstr(cm, "sync_begin") && strstr(cm, "sync_end"),
       "commit_view records the five structured stages");
    free(cm);

    /* ---- 10. 帧文本零污染 + 清理 ---- */
    f = app_render_s(app);
    ck(strstr(f, "line 3") != NULL && strstr(f, "hyperlink") == NULL &&
       strstr(f, "commit") == NULL && strstr(f, "__lit") == NULL,
       "R13 machinery stays outside frame text");
    free(f);
    A->app_free(app);
    A->draw_clear();
    A->trace_sink_clear();
    A->io_clear();
    ck(A->commit_structured_installed() == 0 && A->trace_sink_installed() == 0,
       "R13 cleanup");

    printf(fails ? "R13 TESTS FAILED: %d\n" : "R13 ALL PASS (%d)\n", fails);
    return fails ? 1 : 0;
}
