/* -*- coding: utf-8 -*-
 * R5 演示：纯 C 宿主用属性选择器 + 列 diff 驱动一帧。
 *
 *   gcc -std=c99 -Iinclude examples/attr_host.c libvapor.a \
 *       -lstdc++ -ldl -lm -pthread -o attr_host && ./attr_host
 *
 * 场景：三行文本各改一个字符（同一列），行级 diff 要重发三行，
 * 列级 diff 只发一列簇的三个 CSI 定位；再用 [bold] 选择器给变更列加粗体。
 */
#include "vapor/expr_abi.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const vapor_abi_t* A = NULL;
typedef struct { char out[32768]; size_t n; } io_state_t;
static io_state_t IO;

static vapor_status_t VAPOR_CALL io_write(void* u, const char* b, size_t n) {
    io_state_t* s = (io_state_t*)u;
    if (s->n + n < sizeof(s->out)) { memcpy(s->out + s->n, b, n); s->n += n; }
    return VAPOR_OK;
}
static vapor_status_t VAPOR_CALL io_flush(void* u) { (void)u; return VAPOR_OK; }
static vapor_status_t VAPOR_CALL io_dims(void* u, int32_t* w, int32_t* h) {
    (void)u; *w = 80; *h = 24; return VAPOR_OK;
}
static int32_t VAPOR_CALL io_tty(void* u) { (void)u; return 0; }
static double VAPOR_CALL io_now(void* u) { (void)u; return 1.0; }

static void install_io(void) {
    memset(&IO, 0, sizeof(IO));
    vapor_io_t io;
    memset(&io, 0, sizeof(io));
    io.struct_size = sizeof(io); io.abi_version = VAPOR_ABI_VERSION;
    io.write = &io_write; io.flush = &io_flush; io.dimensions = &io_dims;
    io.is_tty = &io_tty; io.now = &io_now; io.user = &IO;
    A->io_install(&io);
}
static void install_caps(void) {
    vapor_caps_t caps;
    memset(&caps, 0, sizeof(caps));
    caps.struct_size = sizeof(caps); caps.abi_version = VAPOR_ABI_VERSION;
    caps.backend = VAPOR_GB_HALFBLOCK; caps.probe_epoch = 1;
    A->caps_install(&caps);
}
static char* app_render_s(vapor_app_t* a) {
    size_t n = A->app_render(a, NULL, 0);
    char* b = (char*)malloc(n);
    A->app_render(a, b, n);
    return b;
}

int main(void) {
    A = vapor_abi_table();
    if (A->struct_size < VAPOR_ABI_SIZE_R5) { fprintf(stderr, "R5 required\n"); return 1; }

    /* 1. 自定义属性 + 属性选择器 */
    vapor_attr_def_t def;
    memset(&def, 0, sizeof(def));
    def.struct_size = sizeof(def); def.abi_version = VAPOR_ABI_VERSION;
    def.name = "glow"; def.on_params = "4"; def.off_params = "24";
    vapor_attr_bits_t glow = 0;
    A->attr_register(&def, &glow);
    vapor_attr_selector_t sel;
    A->attr_selector_compile("[bold][!dim] #hl @1-3:2", &sel);
    printf("selector: require=%u forbid=%u row=%d-%d col=%d-%d tag=%s\n",
           sel.require, sel.forbid, sel.row_min, sel.row_max,
           sel.col_min, sel.col_max, sel.tag);
    printf("bold+dim SGR: ");
    size_t an = A->attr_apply(VAPOR_ATTR_BOLD | VAPOR_ATTR_DIM, NULL, 0);
    char* ab = (char*)malloc(an); A->attr_apply(VAPOR_ATTR_BOLD | VAPOR_ATTR_DIM, ab, an);
    for (size_t i = 0; i < strlen(ab); ++i)
        putchar(ab[i] == 0x1b ? '^' : ab[i]);
    printf("\n"); free(ab);

    /* 2. 给变更列（col=2，三行）声明 bold 属性 span */
    vapor_attr_span_t sp;
    memset(&sp, 0, sizeof(sp));
    sp.struct_size = sizeof(sp); sp.abi_version = VAPOR_ABI_VERSION;
    sp.row = 1; sp.col = 2; sp.w = 1; sp.bits = VAPOR_ATTR_BOLD;
    snprintf(sp.tag, sizeof(sp.tag), "hl");
    for (int r = 1; r <= 3; ++r) { sp.row = r; A->attr_place(&sp); }
    size_t sn = A->attr_select(&sel, NULL, 0);
    char* sj = (char*)malloc(sn); A->attr_select(&sel, sj, sn);
    printf("selected spans: %s\n", sj); free(sj);

    /* 3. 列 diff：三行各改一个字符 → 一列簇 */
    const char* prev = "abc\ndef\nghi";
    const char* next = "aXc\ndXf\ngXi";
    size_t cn = A->col_diff(prev, next, NULL, 0);
    char* cd = (char*)malloc(cn); A->col_diff(prev, next, cd, cn);
    vapor_col_stats_t st;
    A->col_diff_stats(&st);
    printf("col_diff: lines=%d cells=%d runs=%d columns=%d\n",
           st.changed_lines, st.changed_cells, st.runs, st.columns);
    printf("          line_cost=%zu column_cost=%zu bytes=%zu\n",
           st.line_bytes, st.column_bytes, strlen(cd));
    printf("          no CSI 2K: %s | has bold on/off: %s\n",
           strstr(cd, "\033[2K") ? "no" : "yes",
           (strstr(cd, "\033[1m") && strstr(cd, "\033[22m")) ? "yes" : "no");
    free(cd);

    /* 4. 混合 diff：逐行各取所长，比「整帧二选一」更省
     * 先清掉上面给 col=2 声明的 bold span，避免属性开/关序列扭曲单行成本对比 */
    A->attr_clear();
    const char* hp = "abcdefghij\nabc\ndef";
    const char* hn = "aXcXeXgXiX\naXc\ndXf";
    size_t hy = A->hybrid_diff(hp, hn, NULL, 0);
    char* hb = (char*)malloc(hy); A->hybrid_diff(hp, hn, hb, hy);
    vapor_col_stats_t hs;
    A->col_diff_stats(&hs);
    printf("hybrid: line_rows=%d column_rows=%d | line=%zu column=%zu hybrid=%zu saved=%d\n",
           hs.line_rows, hs.column_rows, hs.line_bytes, hs.column_bytes,
           hs.hybrid_bytes, hs.hybrid_saved);
    printf("        cheaper than BOTH: %s | dense row full redraw: %s\n",
           (hs.hybrid_bytes < hs.line_bytes && hs.hybrid_bytes < hs.column_bytes) ? "yes" : "no",
           strstr(hb, "\033[1;1H") ? "yes" : "no");
    free(hb);

    /* 5. HYBRID 模式走完整 App 渲染（commit 第 3 步原样接收混合产物） */
    install_io();
    install_caps();
    A->diff_mode_set(VAPOR_DIFF_HYBRID);
    vapor_app_t* app = NULL;
    A->app_create("line {{ n }}", "{\"n\":1}", 40, &app);
    char* t = app_render_s(app);
    int frame_clean = (strstr(t, "\033[") == NULL);
    free(t);
    vapor_value_t* nine = A->value_int(9);
    size_t rn = A->app_set(app, "n", nine, NULL, 0);
    char* rb = (char*)malloc(rn); A->app_set(app, "n", nine, rb, rn); free(rb);
    A->value_release(nine);
    A->col_diff_stats(&st);
    printf("app frame: mode=%s line=%zu col=%zu hybrid=%zu io_bytes=%zu\n",
           st.mode == VAPOR_DIFF_HYBRID ? "HYBRID" :
           (st.mode == VAPOR_DIFF_COLUMN ? "COLUMN" : "LINE"),
           st.line_bytes, st.column_bytes, st.hybrid_bytes, IO.n);
    printf("frame text has no diff bytes: %s\n", frame_clean ? "yes" : "no");
    A->app_free(app);

    /* 6. 清理 */
    A->attr_clear();
    A->attr_unregister("glow");
    A->caps_clear();
    A->io_clear();
    return 0;
}
