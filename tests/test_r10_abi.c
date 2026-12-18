/* -*- coding: utf-8 -*-
 * R10（A5 响应式只读诊断 / B1 滚动契约 / B2 终端杂项 / D4 trace 总线）纯 C99 测试。
 *   gcc -std=c99 -Iinclude tests/test_r10_abi.c libvapor.a \
 *       -lstdc++ -ldl -lm -pthread -o test_r10_abi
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
static double VAPOR_CALL io_now(void* u) { (void)u; return 3.5; }
static size_t VAPOR_CALL io_key(void* u, char* b, size_t c, double t) {
    (void)u; (void)b; (void)c; (void)t; return 0;
}
static void install_io(void) {
    vapor_io_t io;
    memset(&io, 0, sizeof(io));
    io.struct_size = sizeof(io); io.abi_version = VAPOR_ABI_VERSION;
    io.write = &io_write; io.flush = &io_flush; io.dimensions = &io_dims;
    io.is_tty = &io_tty; io.now = &io_now; io.read_key = &io_key;
    io.user = &IO;
    A->io_install(&io);
}
static void io_reset(void) { IO.n = 0; IO.out[0] = '\0'; IO.flushes = 0; }
static char* need(size_t (*fn)(char*, size_t)) {
    size_t n = fn(NULL, 0);
    char* b = (char*)malloc(n ? n : 1);
    fn(b, n); return b;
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
static char* need2(size_t (*fn)(vapor_app_t*, char*, size_t), vapor_app_t* a) {
    size_t n = fn(a, NULL, 0);
    char* b = (char*)malloc(n ? n : 1);
    fn(a, b, n); return b;
}

/* ---- B1 滚动宿主 ---- */
typedef struct { int sets, scrolls, attaches, views; int32_t top, bottom, n; } scroll_state_t;
static scroll_state_t SC;
static vapor_status_t VAPOR_CALL sc_region(void* u, int32_t top, int32_t bottom) {
    scroll_state_t* s = (scroll_state_t*)u;
    s->sets++; s->top = top; s->bottom = bottom; return VAPOR_OK;
}
static vapor_status_t VAPOR_CALL sc_move(void* u, int32_t n, int32_t down) {
    scroll_state_t* s = (scroll_state_t*)u;
    (void)down; s->scrolls++; s->n = n; return VAPOR_OK;
}
static vapor_status_t VAPOR_CALL sc_attach(void* u, int64_t ring) {
    scroll_state_t* s = (scroll_state_t*)u;
    (void)ring; s->attaches++; return VAPOR_OK;
}
static size_t VAPOR_CALL sc_view(void* u, int32_t top, char* buf, size_t cap) {
    scroll_state_t* s = (scroll_state_t*)u;
    (void)top; s->views++;
    const char* t = "HOST-SCROLLBACK-VIEW";
    size_t n = strlen(t) + 1;
    if (buf && cap >= n) memcpy(buf, t, n);
    return n;
}
static void install_scroll(void) {
    vapor_scroll_t t;
    memset(&t, 0, sizeof(t));
    t.struct_size = sizeof(t); t.abi_version = VAPOR_ABI_VERSION;
    t.set_region = &sc_region; t.scroll = &sc_move;
    t.view = &sc_view; t.attach = &sc_attach; t.user = &SC;
    A->scroll_install(&t);
}

/* ---- B2 终端杂项宿主 ---- */
typedef struct { char ops[256]; int nops; } misc_state_t;
static misc_state_t MS;
static vapor_status_t VAPOR_CALL misc_rec(void* u, const char* b, size_t n) {
    misc_state_t* s = (misc_state_t*)u;
    (void)b; (void)n;
    if (s->nops < 200) s->ops[s->nops++] = 'X';
    return VAPOR_OK;
}
static void install_misc(void) {
    vapor_term_misc_t t;
    memset(&t, 0, sizeof(t));
    t.struct_size = sizeof(t); t.abi_version = VAPOR_ABI_VERSION;
    t.clipboard = &misc_rec; t.title = &misc_rec; t.bell = &misc_rec;
    t.cursor = &misc_rec; t.raw_mode = &misc_rec; t.user = &MS;
    A->term_misc_install(&t);
}

/* ---- D4 trace sink 宿主 ---- */
typedef struct { int calls; char last_source[64]; double last_now; } sink_state_t;
static sink_state_t SK;
static vapor_status_t VAPOR_CALL sink_emit(void* u, const char* src, const char* msg, double now) {
    sink_state_t* s = (sink_state_t*)u;
    (void)msg; s->calls++; s->last_now = now;
    snprintf(s->last_source, sizeof(s->last_source), "%s", src);
    return VAPOR_OK;
}
static void install_sink(void) {
    vapor_trace_sink_t t;
    memset(&t, 0, sizeof(t));
    t.struct_size = sizeof(t); t.abi_version = VAPOR_ABI_VERSION;
    t.emit = &sink_emit; t.user = &SK;
    A->trace_sink_install(&t);
}

int main(void) {
    /* ---- 1. 冻结面与修订契约 ---- */
    ck(vapor_abi_version() == VAPOR_ABI_VERSION, "abi version still 1 (R10)");
    A = vapor_abi_table();
    ck(A->struct_size >= VAPOR_ABI_SIZE_R10 && VAPOR_ABI_SIZE_R10 == 1456u &&
       VAPOR_ABI_SIZE_R9 == 1320u, "R10 table = 1456, R9 = 1320");
    ck((vapor_abi_capabilities() & 0x1FFFFFFFu) == 0x1FFFFFFFu,
       "R10 low 29 capability bits all present (3 bits left)");
    ck((vapor_abi_capabilities() & VAPOR_ABI_CAP_SCROLL) &&
       (vapor_abi_capabilities() & VAPOR_ABI_CAP_TERM_MISC) &&
       (vapor_abi_capabilities() & VAPOR_ABI_CAP_REACTIVE_DIAG) &&
       (vapor_abi_capabilities() & VAPOR_ABI_CAP_TRACE_SINK),
       "R10 four capability bits present");
    ck(A->scroll_install == vapor_scroll_install &&
       A->term_misc_emit == vapor_term_misc_emit &&
       A->reactive_diag == vapor_reactive_diag &&
       A->trace_history == vapor_trace_history &&
       A->frame_history == vapor_frame_history, "R10 table matches exports");
    ck(A->parallel_replay_drain == vapor_parallel_replay_drain &&
       A->parallel_epoch_bump == vapor_parallel_epoch_bump &&
       A->task_trace == vapor_task_trace &&
       A->hybrid_diff == vapor_hybrid_diff &&
       A->component_register == vapor_component_register &&
       A->caps_install == vapor_caps_install,
       "R1~R9 plugin views still valid on R10");
    ck(sizeof(vapor_io_t) == 72 && sizeof(vapor_task_stats_t) == 96 &&
       sizeof(vapor_task_desc_t) == 104 && sizeof(vapor_task_result_t) == 192 &&
       sizeof(vapor_parallel_t) == 48 && sizeof(vapor_attention_stats_t) == 112 &&
       VAPOR_COMPONENT_DESC_SIZE_R7 == 64 && VAPOR_COMPONENT_DESC_SIZE_R4 == 56 &&
       sizeof(vapor_caps_t) == 72 && sizeof(vapor_graphic_intent_t) == 104,
       "R10 changes NO existing descriptor sizes (new tables + pointer append only)");
    ck(sizeof(vapor_scroll_t) == 56 && sizeof(vapor_term_misc_t) == 64 &&
       sizeof(vapor_trace_sink_t) == 32 && sizeof(vapor_scroll_stats_t) == 56,
       "R10 new descriptors: scroll=56 misc=64 sink=32 stats=56");

    install_io();

    /* ---- 2. B1 滚动契约：把两个悬空工具函数接上 ---- */
    ck(A->scroll_installed() == 0, "scroll plane off by default");
    install_scroll();
    ck(A->scroll_installed() == 1 && SC.attaches == 1,
       "scroll_install calls attach with ring size");
    vapor_scroll_stats_t ss;
    memset(&ss, 0, sizeof(ss));
    ck(A->scroll_stats(&ss) == VAPOR_OK &&
       ss.struct_size == sizeof(ss) && ss.abi_version == VAPOR_ABI_VERSION &&
       ss.attached == 1 && ss.ring_size == 200 && ss.region_top == 1 &&
       ss.region_bottom == 24 && ss.host_scrolls == 0,
       "scroll_stats fills complete descriptor without caller init");
    io_reset();
    char sbuf[4096];
    ck(A->scroll_apply("aaa\nbbb", "aaa\nccc", 0, sbuf, sizeof(sbuf)) == VAPOR_OK,
       "scroll_apply with changed row");
    ck(strstr(sbuf, "\033[1;24r") != NULL, "decstbm has a real call site (CSI 1;24r)");
    ck(strstr(sbuf, "\033[1S") != NULL, "scroll_shift produced CSI 1S");
    ck(strstr(IO.out, "\033[1;24r") != NULL, "scroll bytes reached io.write (no new tty_out call site)");
    ck(SC.sets >= 1 && SC.scrolls >= 1 && SC.top == 1 && SC.bottom == 24,
       "set_region / scroll host callbacks invoked");
    memset(&ss, 0, sizeof(ss));
    A->scroll_stats(&ss);
    ck(ss.scroll_ops >= 1 && ss.host_scrolls >= 1,
       "io_stats.scroll_ops and host_scrolls have real call sites now");
    char* sv = need(A->scroll_view);
    ck(strcmp(sv, "HOST-SCROLLBACK-VIEW") == 0 && SC.views >= 1,
       "scroll_view delegates to host scrollback viewport");
    free(sv);
    /* 相同内容不产生 scroll 操作 */
    io_reset();
    int ops_before = SC.scrolls;
    A->scroll_apply("aaa\nbbb", "aaa\nbbb", 0, sbuf, sizeof(sbuf));
    ck(SC.scrolls == ops_before, "identical frames do not emit scroll ops");
    /* 清表后回落引擎 ring buffer 视口 */
    A->scroll_clear();
    ck(A->scroll_installed() == 0, "scroll_clear removes table");
    sv = need(A->scroll_view);
    ck(sv != NULL, "engine ring buffer viewport still readable after clear");
    free(sv);

    /* ---- 3. B2 终端杂项能力表 ---- */
    ck(A->term_misc_installed() == 0, "term misc off by default");
    install_misc();
    ck(A->term_misc_installed() == 1 && MS.nops >= 1,
       "term_misc_install sends raw-mode ownership notification");
    io_reset();
    int before = MS.nops;
    ck(A->term_misc_emit(0, "clip") == VAPOR_OK, "OSC52 clipboard emit");
    ck(strstr(IO.out, "\033]52;c;") != NULL && strstr(IO.out, "Y2xpcA==") != NULL,
       "OSC52 payload is base64 encoded");
    ck(A->term_misc_emit(1, "my title") == VAPOR_OK, "OSC0 title emit");
    ck(strstr(IO.out, "\033]0;my title") != NULL, "title bytes shape");
    ck(A->term_misc_emit(2, "") == VAPOR_OK, "bell emit");
    ck(A->term_misc_emit(3, "3") == VAPOR_OK, "cursor shape emit");
    ck(strstr(IO.out, "\033[3 q") != NULL, "DECSCUSR shape bytes");
    ck(A->term_misc_emit(4, "") == VAPOR_OK, "raw mode emit");
    ck(A->term_misc_emit(5, "") == VAPOR_OK, "mouse_caps exposure emit");
    ck(MS.nops - before >= 5, "five misc callbacks reached host");
    ck(A->term_misc_emit(99, "") == VAPOR_ERR_UNSUPPORTED,
       "unknown misc op -> UNSUPPORTED");

    /* ---- 4. A5 响应式只读诊断 ---- */
    vapor_app_t* app = NULL;
    ck(A->app_create("line {{ n }}", "{\"n\":1}", 40, &app) == VAPOR_OK,
       "app_create for reactive diag");
    char* rd = need2(A->reactive_diag, app);
    ck(strstr(rd, "\"readonly\":1") != NULL, "reactive_diag declares readonly");
    ck(strstr(rd, "\"refs\"") && strstr(rd, "\"computed\"") &&
       strstr(rd, "\"effects\"") && strstr(rd, "\"render_seq\"") &&
       strstr(rd, "\"frame_seq\"") && strstr(rd, "\"defer_reason\"") &&
       strstr(rd, "\"diff_mode\"") && strstr(rd, "\"key_handlers\""),
       "reactive_diag exposes refs/computed/effects/render_seq/defer reason");
    free(rd);
    char* rj = app_json_s(app, "reactive_diag");
    ck(strstr(rj, "\"readonly\":1") != NULL, "app_json reactive_diag view matches");
    free(rj);
    char* t = app_render_s(app);
    ck(strcmp(t, "line 1") == 0, "frame text unchanged by diag plane");
    free(t);

    /* ---- 5. D4 trace 总线与帧历史 ---- */
    ck(A->trace_sink_installed() == 0, "trace sink off by default");
    install_sink();
    ck(A->trace_sink_installed() == 1 && SK.calls >= 1,
       "trace_sink_install delivers at least one message");
    ck(SK.last_now == 3.5, "sink receives io.now clock value");
    ck(A->trace_emit("host", "custom message") == VAPOR_OK, "manual trace_emit");
    ck(A->trace_emit(NULL, "x") == VAPOR_ERR_INVALID_ARG, "trace_emit validates args");
    char* th = need(A->trace_history);
    ck(strstr(th, "\"source\":\"host\"") && strstr(th, "custom message"),
       "trace_history contains manual emit");
    ck(strstr(th, "\"source\":\"scroll\"") && strstr(th, "\"source\":\"term_misc\""),
       "trace bus unifies scroll + term_misc sources");
    ck(strstr(th, "\"source\":\"task_trace\"") || strstr(th, "\"source\":\"attention\""),
       "trace bus ingests existing side channels (task_trace/attention)");
    ck(strstr(th, "\"source\":\"io_stats\"") && strstr(th, "\"source\":\"caps\""),
       "trace bus ingests io_stats + caps debug view");
    free(th);
    char* tj = app_json_s(app, "trace_history");
    ck(strstr(tj, "\"seq\"") != NULL, "app_json trace_history view matches bus");
    free(tj);
    /* debug_trace 视图触发一次汇流 */
    char* dbg = app_json_s(app, "debug_trace");
    ck(dbg != NULL, "debug_trace view still works with bus ingest hook");
    free(dbg);
    /* 帧历史三模式 */
    size_t fh0 = A->frame_history(app, 0, 0, NULL, 0);
    char* fb0 = (char*)malloc(fh0 ? fh0 : 1);
    A->frame_history(app, 0, 0, fb0, fh0);
    ck(strstr(fb0, "[") != NULL, "frame_history mode 0 = JSON frame list");
    free(fb0);
    size_t fh1 = A->frame_history(app, 0, 1, NULL, 0);
    char* fb1 = (char*)malloc(fh1 ? fh1 : 1);
    A->frame_history(app, 0, 1, fb1, fh1);
    ck(strstr(fb1, "line 1") != NULL, "frame_history mode 1 = screen recording export");
    free(fb1);
    size_t fh2 = A->frame_history(app, 1, 2, NULL, 0);
    char* fb2 = (char*)malloc(fh2 ? fh2 : 1);
    A->frame_history(app, 1, 2, fb2, fh2);
    ck(strstr(fb2, "\"readonly\":1") && strstr(fb2, "\"total\""),
       "frame_history mode 2 = readonly trim stats (never mutates frames)");
    free(fb2);
    /* 红线：总线字节不进帧文本 */
    t = app_render_s(app);
    ck(strcmp(t, "line 1") == 0 &&
       strstr(t, "trace") == NULL && strstr(t, "scroll") == NULL,
       "R10 machinery stays in side channels, never in frame text");
    free(t);
    A->app_free(app);

    /* ---- 6. 清理顺序 ---- */
    A->trace_sink_clear();
    A->term_misc_clear();
    A->scroll_clear();
    A->io_clear();
    ck(A->trace_sink_installed() == 0 && A->term_misc_installed() == 0 &&
       A->scroll_installed() == 0 && A->io_installed() == 0,
       "cleanup disposes all R10 tables");

    printf(fails ? "R10 TESTS FAILED: %d\n" : "R10 ALL PASS (%d)\n", fails);
    return fails ? 1 : 0;
}
