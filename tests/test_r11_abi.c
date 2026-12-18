/* -*- coding: utf-8 -*-
 * R11（C1 Cell 网格 / C2 指令总线 / C3 图形句柄 / D3 探测可配）纯 C99 测试。
 *   gcc -std=c99 -Iinclude tests/test_r11_abi.c libvapor.a \
 *       -lstdc++ -ldl -lm -pthread -o test_r11_abi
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
static double VAPOR_CALL io_now(void* u) { (void)u; return 4.0; }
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

/* ---- C2 指令总线宿主 ---- */
typedef struct {
    int cells, rects, layers, composes, raws;
    int32_t last_layer, last_z, last_row, last_col, last_width;
    uint32_t last_cp;
    char compose_desc[16384];
    char raw_bytes[4096];
} draw_state_t;
static draw_state_t DR;
static vapor_status_t VAPOR_CALL dr_cell(void* u, int32_t l, int32_t r, int32_t c,
        uint32_t cp, int32_t w, int32_t fg, int32_t bg, uint32_t attrs) {
    draw_state_t* s = (draw_state_t*)u;
    (void)fg; (void)bg; (void)attrs;
    s->cells++; s->last_layer = l; s->last_row = r; s->last_col = c;
    s->last_cp = cp; s->last_width = w;
    return VAPOR_OK;
}
static vapor_status_t VAPOR_CALL dr_rect(void* u, int32_t l, int32_t r0, int32_t c0,
        int32_t r1, int32_t c1) {
    draw_state_t* s = (draw_state_t*)u;
    (void)l; (void)r0; (void)c0; (void)r1; (void)c1; s->rects++; return VAPOR_OK;
}
static vapor_status_t VAPOR_CALL dr_layer(void* u, int32_t l, int32_t z) {
    draw_state_t* s = (draw_state_t*)u;
    s->layers++; s->last_layer = l; s->last_z = z; return VAPOR_OK;
}
static vapor_status_t VAPOR_CALL dr_compose(void* u, const char* desc, size_t n) {
    draw_state_t* s = (draw_state_t*)u;
    s->composes++;
    size_t k = n < sizeof(s->compose_desc) - 1 ? n : sizeof(s->compose_desc) - 1;
    memcpy(s->compose_desc, desc, k); s->compose_desc[k] = '\0';
    return VAPOR_OK;
}
static vapor_status_t VAPOR_CALL dr_raw(void* u, const char* b, size_t n) {
    draw_state_t* s = (draw_state_t*)u;
    s->raws++;
    size_t k = n < sizeof(s->raw_bytes) - 1 ? n : sizeof(s->raw_bytes) - 1;
    memcpy(s->raw_bytes, b, k); s->raw_bytes[k] = '\0';
    return VAPOR_OK;
}
static void install_draw(void) {
    vapor_draw_t t;
    memset(&t, 0, sizeof(t));
    t.struct_size = sizeof(t); t.abi_version = VAPOR_ABI_VERSION;
    t.draw_cell = &dr_cell; t.dirty_rect = &dr_rect; t.layer_begin = &dr_layer;
    t.compose = &dr_compose; t.raw = &dr_raw; t.user = &DR;
    A->draw_install(&t);
}
static int GRAPHIC_DELETES = 0;
static void VAPOR_CALL g_delete(void* u) { (void)u; ++GRAPHIC_DELETES; }

int main(void) {
    /* ---- 1. 修订契约：caps 用满 32 位，既有描述符仍不动 ---- */
    ck(vapor_abi_version() == VAPOR_ABI_VERSION, "abi version still 1 (R11)");
    A = vapor_abi_table();
    ck(A->struct_size >= VAPOR_ABI_SIZE_R11 && VAPOR_ABI_SIZE_R11 == 1600u &&
       VAPOR_ABI_SIZE_R10 == 1456u, "R11 table = 1600, R10 = 1456");
    ck(vapor_abi_capabilities() == 0xFFFFFFFFu,
       "caps = 0xFFFFFFFF (32 bits exhausted)");
    ck((vapor_abi_capabilities() & VAPOR_ABI_CAP_CELL_GRID) &&
       (vapor_abi_capabilities() & VAPOR_ABI_CAP_DRAW_BUS) &&
       (vapor_abi_capabilities() & VAPOR_ABI_CAP_GRAPHIC_HANDLE),
       "CELL_GRID / DRAW_BUS / GRAPHIC_HANDLE bits present");
    ck(A->draw_install == vapor_draw_install && A->draw_compose == vapor_draw_compose &&
       A->graphic_create == vapor_graphic_create &&
       A->probe_config_install == vapor_probe_config_install,
       "R11 table matches exports");
    ck(A->scroll_install == vapor_scroll_install &&
       A->parallel_replay_drain == vapor_parallel_replay_drain &&
       A->task_trace == vapor_task_trace && A->hybrid_diff == vapor_hybrid_diff &&
       A->component_register == vapor_component_register,
       "R1~R10 plugin views still valid on R11");
    ck(sizeof(vapor_io_t) == 72 && sizeof(vapor_task_stats_t) == 96 &&
       sizeof(vapor_task_desc_t) == 104 && sizeof(vapor_task_result_t) == 192 &&
       sizeof(vapor_parallel_t) == 48 && sizeof(vapor_attention_stats_t) == 112 &&
       sizeof(vapor_scroll_t) == 56 && sizeof(vapor_term_misc_t) == 64 &&
       VAPOR_COMPONENT_DESC_SIZE_R7 == 64,
       "R11 keeps all existing descriptor sizes (new plane is a side bus)");
    ck(sizeof(vapor_draw_t) == 64 && sizeof(vapor_graphic_t) == 80 &&
       sizeof(vapor_probe_config_t) == 32,
       "R11 new descriptors: draw=64 graphic=80 probe=32");

    install_io();

    /* ---- 2. C1：Layer + z-index + Unicode 占位符 + 脏区 ---- */
    ck(A->draw_installed() == 0, "draw bus off by default");
    install_draw();
    ck(A->draw_installed() == 1, "draw_install installs structured bus");
    int32_t l1 = 0, l2 = 0;
    ck(A->draw_layer(10, 1, &l1) == VAPOR_OK && A->draw_layer(2, 1, &l2) == VAPOR_OK &&
       l1 != l2, "draw_layer creates layers with z order");
    ck(DR.layers == 2, "layer_begin delivered to backend");
    /* 宽字符：width=2 自动写占位符 */
    ck(A->draw_cell(l1, 3, 5, 0x4E2D, 2, 1, 0, 0) == VAPOR_OK,
       "draw_cell wide char width=2");
    ck(A->draw_cell(l1, 3, 7, 'A', 1, -1, -1, 0) == VAPOR_OK,
       "draw_cell normal char");
    ck(A->draw_cell(l2, 1, 1, 'x', 1, 2, 0, 4) == VAPOR_OK,
       "draw_cell on second layer");
    ck(DR.cells == 3, "three draw_cell callbacks delivered");
    char* fr = need(A->draw_frame);
    ck(strstr(fr, "\"model\":\"cell_grid\"") != NULL, "draw_frame reports cell_grid model");
    ck(strstr(fr, "\"width\":0") != NULL,
       "UTF-8 wide char emits width=0 continuation placeholder");
    ck(strstr(fr, "\"cp\":20013") != NULL, "codepoint preserved as scalar, not UTF-8 bytes");
    /* z-index 合成顺序：z=2 的 layer 排在 z=10 之前 */
    const char* p2 = strstr(fr, "\"z\":2");
    const char* p10 = strstr(fr, "\"z\":10");
    ck(p2 && p10 && p2 < p10, "layers composed in ascending z order");
    ck(strstr(fr, "\"dirty_rects\"") && strstr(fr, "\"c0\""),
       "dirty rects are rectangle-scoped, not full rows");
    free(fr);
    ck(A->draw_dirty_rect(l2, 0, 0, 2, 9) == VAPOR_OK,
       "draw_dirty_rect declares column-level dirty region");
    ck(DR.rects >= 1, "dirty_rect delivered to backend");
    ck(A->draw_cell(999, 0, 0, 'x', 1, 0, 0, 0) == VAPOR_ERR_NOT_FOUND,
       "unknown layer id -> NOT_FOUND");
    ck(A->draw_cell(l1, 0, 0, 'x', 3, 0, 0, 0) == VAPOR_ERR_INVALID_ARG,
       "invalid cell width -> INVALID_ARG");

    /* ---- 3. C2：compose 拿结构化描述，不发 ANSI 字节 ---- */
    io_reset();
    int cells_before = DR.cells, rects_before = DR.rects, layers_before = DR.layers;
    ck(A->draw_compose() == VAPOR_OK, "draw_compose");
    ck(DR.composes == 1, "backend compose callback fired once");
    ck(DR.cells > cells_before && DR.rects > rects_before && DR.layers > layers_before,
       "compose replays layer/dirty_rect/draw_cell to backend");
    ck(strstr(DR.compose_desc, "\"model\":\"cell_grid\"") &&
       strstr(DR.compose_desc, "\"layers\"") && strstr(DR.compose_desc, "\"graphics\""),
       "compose delivers structured JSON description (not CSI/OSC bytes)");
    ck(IO.n == 0, "compose emits NO ANSI byte stream (write downgraded to raw passthrough)");
    ck(strstr(IO.out, "\033[?2026h") == NULL, "commit sync output not triggered by compose");

    /* raw 逃生舱 */
    io_reset();
    ck(A->draw_raw("\033[31mRAW-ESCAPE\033[0m") == VAPOR_OK, "draw_raw passthrough");
    ck(DR.raws == 1 && strcmp(DR.raw_bytes, "\033[31mRAW-ESCAPE\033[0m") == 0,
       "raw bytes delivered to backend raw callback");
    ck(IO.n == 0, "raw does NOT fall back to io.write while bus installed");
    A->draw_clear();
    io_reset();
    A->draw_raw("FALLBACK");
    ck(strcmp(IO.out, "FALLBACK") == 0,
       "without bus, raw falls back to R2 io_write");
    ck(A->draw_installed() == 0, "draw_clear removes bus");

    /* ---- 4. C3 图形句柄化 + 帧 diff 联动 ---- */
    install_draw();
    ck(A->graphic_count() == 0, "graphic handle registry empty");
    vapor_graphic_t g;
    memset(&g, 0, sizeof(g));
    g.struct_size = sizeof(g); g.abi_version = VAPOR_ABI_VERSION;
    g.id = 77001; g.row = 3; g.col = 5; g.w = 4; g.h = 2; g.z = 7;
    g.source = "rgba-payload"; g.source_kind = 1; g.format = 3; g.epoch = 9;
    g.user = NULL; g.delete_cb = &g_delete;
    ck(A->graphic_create(&g) == VAPOR_OK, "graphic_create");
    ck(A->graphic_count() == 1, "graphic_count = 1");
    vapor_graphic_t q;
    memset(&q, 0, sizeof(q));
    ck(A->graphic_query(77001, &q) == 1 &&
       q.struct_size == sizeof(q) && q.abi_version == VAPOR_ABI_VERSION &&
       q.z == 7 && q.row == 3 && q.epoch == 9 &&
       strcmp(q.source, "rgba-payload") == 0,
       "graphic_query fills complete descriptor with deep-copied source");
    ck(A->graphic_query(99999, &q) == 0, "unknown graphic id -> 0");
    char* gl = need(A->graphic_list);
    ck(strstr(gl, "77001") != NULL, "graphic_list exposes id");
    free(gl);
    /* compose 描述带 graphics（与帧 diff 联动） */
    A->draw_layer(1, 1, &l1);
    A->draw_cell(l1, 0, 0, 'a', 1, 0, 0, 0);
    A->draw_compose();
    ck(strstr(DR.compose_desc, "\"id\":77001") &&
       strstr(DR.compose_desc, "\"z\":7") &&
       strstr(DR.compose_desc, "\"graphics\""),
       "compose description carries live graphic handles (frame diff linkage)");
    ck(A->graphic_destroy(77001) == VAPOR_OK, "graphic_destroy");
    ck(GRAPHIC_DELETES == 1, "delete_cb fired once");
    ck(A->graphic_count() == 0, "handle removed");
    A->draw_compose();
    ck(strstr(DR.compose_desc, "\"removed\":[77001]") != NULL,
       "compose reports removed ids (frame diff delta)");
    A->draw_compose();
    ck(strstr(DR.compose_desc, "\"removed\":[]") != NULL,
       "removed delta cleared after compose");
    ck(A->graphic_destroy(77001) == VAPOR_ERR_NOT_FOUND, "double destroy -> NOT_FOUND");
    vapor_graphic_t bad = g; bad.id = 0;
    ck(A->graphic_create(&bad) == VAPOR_ERR_INVALID_ARG, "zero id rejected");

    /* ---- 5. D3 能力探测可配 ---- */
    ck(A->probe_config_installed() == 0, "probe config off by default");
    vapor_probe_config_t pc;
    memset(&pc, 0, sizeof(pc));
    pc.struct_size = sizeof(pc); pc.abi_version = VAPOR_ABI_VERSION;
    pc.queries = "\033[>0q\n\033[c\n";       /* 自定义查询序列 */
    pc.xtversion_whitelist = "myterm\nkitty\n";
    pc.timeout_ms = 120;
    ck(A->probe_config_install(&pc) == VAPOR_OK, "probe_config_install");
    ck(A->probe_config_installed() == 1, "probe_config_installed");
    char* pv = need(A->probe_config_view);
    ck(strstr(pv, "\"installed\":1") && strstr(pv, "\"timeout_ms\":120") &&
       strstr(pv, "myterm") && strstr(pv, "\"queries\""),
       "probe_config_view exposes queries/whitelist/timeout");
    free(pv);
    /* 自定义查询序列真的被 run_probe 消费 */
    io_reset();
    vapor_caps_t co;
    memset(&co, 0, sizeof(co));
    ck(A->caps_detect(&co) == VAPOR_OK, "caps_detect with custom probe config");
    ck(strstr(IO.out, "\033[>0q") && strstr(IO.out, "\033[c"),
       "custom query sequence reached io backend");
    ck(strstr(IO.out, "\033_G a=q") == NULL,
       "built-in kitty query NOT emitted when custom queries configured");
    A->probe_config_clear();
    ck(A->probe_config_installed() == 0, "probe_config_clear");
    io_reset();
    A->caps_detect(&co);
    ck(strstr(IO.out, "\033_G a=q") != NULL,
       "clearing config restores built-in query sequence");

    /* ---- 6. 视图与红线裁决 ---- */
    vapor_app_t* app = NULL;
    ck(A->app_create("line {{ n }}", "{\"n\":1}", 40, &app) == VAPOR_OK,
       "app_create on R11");
    char* cg = app_json_s(app, "cell_grid");
    ck(strstr(cg, "\"model\":\"cell_grid\"") != NULL,
       "app_json cell_grid view exposes structured model");
    free(cg);
    char* gj = app_json_s(app, "graphics");
    ck(gj != NULL, "app_json graphics view available");
    free(gj);
    char* t = app_render_s(app);
    ck(strcmp(t, "line 1") == 0 && strstr(t, "cell_grid") == NULL &&
       strstr(t, "compose") == NULL && strstr(t, "graphic") == NULL,
       "R11 structured plane never enters legacy frame text");
    free(t);
    A->app_free(app);
    A->probe_config_clear();
    A->draw_clear();
    A->io_clear();
    ck(A->draw_installed() == 0 && A->probe_config_installed() == 0 &&
       A->io_installed() == 0, "cleanup disposes R11 plane");

    printf(fails ? "R11 TESTS FAILED: %d\n" : "R11 ALL PASS (%d)\n", fails);
    return fails ? 1 : 0;
}
