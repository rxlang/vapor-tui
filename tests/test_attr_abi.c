/* -*- coding: utf-8 -*-
 * R5（命名属性 / 属性选择器 / 列级脏区 diff）纯 C99 一致性测试。
 *   gcc -std=c99 -Iinclude tests/test_attr_abi.c libvapor.a \
 *       -lstdc++ -ldl -lm -pthread -o test_attr_abi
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
static void io_reset(void) { memset(&IO, 0, sizeof(IO)); }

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
static char* col_diff_s(const char* p, const char* n) {
    size_t need = A->col_diff(p, n, NULL, 0);
    char* b = (char*)malloc(need ? need : 1);
    A->col_diff(p, n, b, need);
    return b;
}
static vapor_attr_span_t mkspan(int row, int col, int w, vapor_attr_bits_t bits,
                                 const char* tag) {
    vapor_attr_span_t s;
    memset(&s, 0, sizeof(s));
    s.struct_size = sizeof(s); s.abi_version = VAPOR_ABI_VERSION;
    s.row = row; s.col = col; s.w = w; s.bits = bits;
    if (tag) snprintf(s.tag, sizeof(s.tag), "%s", tag);
    return s;
}
static const char* vnode_json(const char* tag) {
    static char buf[512];
    snprintf(buf, sizeof(buf),
        "{\"__vnode__\":true,\"tag\":\"%s\",\"props\":{},"
        "\"children\":[],\"text\":\"\",\"on\":{},\"key\":null}", tag);
    return buf;
}

/* ---- 组件 ctx：声明属性 span + 只读 bits ---- */
static vapor_attr_bits_t g_ctx_bits = 0;
static vapor_status_t VAPOR_CALL comp_render(void* u, vapor_component_ctx_t* c,
                                              vapor_value_t** out) {
    (void)u;
    vapor_attr_span_t s = mkspan(1, 1, 20, VAPOR_ATTR_BOLD | VAPOR_ATTR_DIM, "");
    A->ctx_attr_place(c, &s);
    g_ctx_bits = A->ctx_attr_bits(c);
    *out = A->value_str("r5-line");
    return VAPOR_OK;
}

int main(void) {
    /* ---- 修订契约 ---- */
    ck(vapor_abi_version() == VAPOR_ABI_VERSION, "abi version still 1 (R5)");
    A = vapor_abi_table();
    ck(A->struct_size >= VAPOR_ABI_SIZE_R5_HYBRID && VAPOR_ABI_SIZE_R4 < VAPOR_ABI_SIZE_R5,
       "abi table R5(+hybrid) size / R4 < R5");
    ck((vapor_abi_capabilities() & VAPOR_ABI_CAP_ATTRS) &&
       (vapor_abi_capabilities() & VAPOR_ABI_CAP_SELECTOR) &&
       (vapor_abi_capabilities() & VAPOR_ABI_CAP_COL_DIFF),
       "capabilities ATTRS/SELECTOR/COL_DIFF");
    ck((vapor_abi_capabilities() & VAPOR_ABI_CAP_ATTRS) &&
       (vapor_abi_capabilities() & VAPOR_ABI_CAP_SELECTOR) &&
       (vapor_abi_capabilities() & VAPOR_ABI_CAP_COL_DIFF),
       "R5 ATTRS/SELECTOR/COL_DIFF bits present");
    ck(A->attr_register && A->attr_select && A->attr_selector_compile &&
       A->diff_mode_set && A->col_diff && A->col_diff_stats &&
       A->ctx_attr_place && A->ctx_attr_bits && A->attr_apply,
       "R5 function table complete");
    ck(A->attr_register == vapor_attr_register && A->col_diff == vapor_col_diff &&
       A->ctx_attr_bits == vapor_ctx_attr_bits, "R5 table matches exports");
    ck(A->struct_size >= VAPOR_ABI_SIZE_R1 && A->io_install == vapor_io_install &&
       A->app_create == vapor_app_create && A->caps_install == vapor_caps_install &&
       A->frame_commit == vapor_frame_commit,
       "R1/R2/R3/R4 plugin views still valid on R5");
    ck(sizeof(vapor_io_t) == 72, "vapor_io_t still 72B (R5 does not touch it)");
    ck(A->diff_mode() == VAPOR_DIFF_LINE, "default diff_mode = LINE (old path unchanged)");

    /* ---- 内建属性位与 SGR 编译 ---- */
    size_t na = A->attr_apply(VAPOR_ATTR_BOLD | VAPOR_ATTR_DIM, NULL, 0);
    char* ab = (char*)malloc(na); A->attr_apply(VAPOR_ATTR_BOLD | VAPOR_ATTR_DIM, ab, na);
    ck(strcmp(ab, "\033[1;2m") == 0, "attr_apply bold+dim -> CSI 1;2m");
    free(ab);
    na = A->attr_apply(VAPOR_ATTR_DIM, NULL, 0);
    ab = (char*)malloc(na); A->attr_apply(VAPOR_ATTR_DIM, ab, na);
    ck(strcmp(ab, "\033[2m") == 0, "attr_apply dim no duplicate from faint alias");
    free(ab);
    na = A->attr_apply(VAPOR_ATTR_HIGHLIGHT, NULL, 0);
    ab = (char*)malloc(na); A->attr_apply(VAPOR_ATTR_HIGHLIGHT, ab, na);
    ck(strcmp(ab, "\033[1;7m") == 0, "attr_apply highlight -> CSI 1;7m (粗体+反显)");
    free(ab);
    na = A->attr_apply(0, NULL, 0);
    ab = (char*)malloc(na); A->attr_apply(0, ab, na);
    ck(ab[0] == 0, "attr_apply 0 -> empty");
    free(ab);
    ck(A->attr_count() >= 12, "attr_count >= 12 builtins/aliases");
    na = A->attr_info("bold", NULL, 0);
    ab = (char*)malloc(na); A->attr_info("bold", ab, na);
    ck(strstr(ab, "\"bold\"") && strstr(ab, "\"1\""), "attr_info bold");
    free(ab);
    na = A->attr_name_at(0, NULL, 0);
    ab = (char*)malloc(na); A->attr_name_at(0, ab, na);
    ck(ab[0] != 0, "attr_name_at(0) non-empty");
    free(ab);

    /* ---- 自定义属性注册 / 卸载 ---- */
    vapor_attr_def_t d;
    memset(&d, 0, sizeof(d));
    d.struct_size = sizeof(d); d.abi_version = VAPOR_ABI_VERSION;
    d.name = "glow"; d.on_params = "4"; d.off_params = "24"; d.doc = "custom underline-ish";
    vapor_attr_bits_t bit = 0;
    ck(A->attr_register(&d, &bit) == VAPOR_OK && bit != 0, "attr_register custom glow");
    ck((bit & (VAPOR_ATTR_BOLD | VAPOR_ATTR_DIM | VAPOR_ATTR_HIGHLIGHT)) == 0,
       "custom bit does not collide with builtins");
    na = A->attr_apply(bit, NULL, 0);
    ab = (char*)malloc(na); A->attr_apply(bit, ab, na);
    ck(strcmp(ab, "\033[4m") == 0, "custom attr compiles to its SGR params");
    free(ab);
    ck(A->attr_register(&d, &bit) == VAPOR_ERR_ALREADY_EXISTS, "duplicate attr_register");
    ck(A->attr_unregister("bold") == VAPOR_ERR_UNSUPPORTED, "builtin attr not unregisterable");
    vapor_attr_def_t bad; memset(&bad, 0, sizeof(bad));
    bad.struct_size = 1; bad.abi_version = VAPOR_ABI_VERSION; bad.name = "x";
    ck(A->attr_register(&bad, &bit) == VAPOR_ERR_BAD_VERSION, "attr_register bad struct_size");

    /* ---- 属性选择器编译与匹配 ---- */
    vapor_attr_selector_t sel;
    ck(A->attr_selector_compile("[bold][!dim] #hl @2:5", &sel) == VAPOR_OK,
       "selector_compile CSS-style");
    ck(sel.require == VAPOR_ATTR_BOLD && sel.forbid == VAPOR_ATTR_DIM &&
       sel.row_min == 2 && sel.row_max == 2 && sel.col_min == 5 && sel.col_max == 5 &&
       strcmp(sel.tag, "hl") == 0, "selector fields (require/forbid/row/col/tag)");
    ck(A->attr_selector_compile("@1-3:10-20", &sel) == VAPOR_OK, "selector_compile ranges");
    ck(sel.row_min == 1 && sel.row_max == 3 && sel.col_min == 10 && sel.col_max == 20,
       "selector range fields");
    ck(A->attr_selector_compile("*", &sel) == VAPOR_OK &&
       sel.require == 0 && sel.row_min == -1, "selector '*' = unlimited");

    vapor_attr_span_t hit = mkspan(2, 5, 3, VAPOR_ATTR_BOLD | VAPOR_ATTR_UNDERLINE, "hl");
    vapor_attr_span_t miss = mkspan(9, 5, 3, VAPOR_ATTR_DIM, "hl");
    ck(A->attr_place(&hit) == VAPOR_OK && A->attr_place(&miss) == VAPOR_OK, "attr_place x2");
    A->attr_clear();   /* 清掉，下面重新按选择器布置 */
    ck(A->attr_selector_compile("[bold][!dim] #hl @2:5", &sel) == VAPOR_OK,
       "recompile selector");
    ck(A->attr_place(&hit) == VAPOR_OK && A->attr_place(&miss) == VAPOR_OK, "attr_place again");
    size_t sn = A->attr_select(&sel, NULL, 0);
    char* sj = (char*)malloc(sn); A->attr_select(&sel, sj, sn);
    ck(strstr(sj, "\"tag\"") != NULL && strstr(sj, "hl") != NULL,
       "attr_select JSON contains matched span");
    ck(strstr(sj, "\"bits\"") != NULL, "attr_select JSON has bits");
    free(sj);
    size_t all = A->attr_spans_json(NULL, 0);
    char* aj = (char*)malloc(all); A->attr_spans_json(aj, all);
    ck(strstr(aj, "\"row\"") != NULL && strstr(aj, "9") != NULL,
       "attr_spans_json shows all spans (including non-matching)");
    free(aj);
    A->attr_clear();

    /* ---- 核心：三行各改一个字符 → 行级三行，列级只有一列簇 ---- */
    const char* P = "abc\ndef\nghi";
    const char* N = "aXc\ndXf\ngXi";
    char* cd = col_diff_s(P, N);
    vapor_col_stats_t st;
    ck(A->col_diff_stats(&st) == VAPOR_OK, "col_diff_stats");
    ck(st.struct_size == sizeof(vapor_col_stats_t) && st.abi_version == VAPOR_ABI_VERSION,
       "col_diff_stats descriptor fields");
    ck(st.changed_lines == 3, "three changed rows from line-level view");
    ck(st.changed_cells == 3 && st.runs == 3, "three changed cells merged into three runs");
    ck(st.columns == 1, "cross-row same-column merge -> ONE column cluster");
    /* 行级产物（merge_window）与列级产物对比 */
    /* 行级 vs 列级成本在 AUTO 模式下由 frame_diff 填 stats，此处先自证列产物紧凑 */
    ck(st.column_bytes > 0 && st.column_bytes < 40, "column diff payload compact");
    ck(strstr(cd, "\033[1;2H") && strstr(cd, "\033[2;2H") && strstr(cd, "\033[3;2H"),
       "column diff emits CSI row;2H for each changed cell");
    ck(strstr(cd, "\033[2K") == NULL, "column diff never redraws whole rows (no CSI 2K)");
    ck(strstr(cd, "abc") == NULL && strstr(cd, "def") == NULL,
       "column diff never re-sends unchanged line text");
    free(cd);

    /* ---- 混合 diff：逐行各取所长，比「整帧二选一」更省 ---- */
    /* 第 1 行隔列改 5 个字符（5 个定位 > 整行重画），第 2/3 行各改 1 字符（列级更省） */
    const char* HP = "abcdefghij\nabc\ndef";
    const char* HN = "aXcXeXgXiX\naXc\ndXf";
    size_t hn = A->hybrid_diff(HP, HN, NULL, 0);
    char* hd = (char*)malloc(hn); A->hybrid_diff(HP, HN, hd, hn);
    ck(A->col_diff_stats(&st) == VAPOR_OK, "hybrid stats available");
    ck(st.line_rows == 1 && st.column_rows == 2,
       "HYBRID picks line redraw for dense row, column for sparse rows");
    ck(st.hybrid_bytes < st.line_bytes && st.hybrid_bytes < st.column_bytes,
       "HYBRID cheaper than BOTH pure line and pure column (AUTO cannot do this)");
    ck(st.hybrid_saved > 0, "hybrid_saved = bytes saved vs full line redraw");
    ck(strstr(hd, "\033[1;1H") && strstr(hd, "aXcXeXgXiX") && strstr(hd, "\033[K"),
       "dense row emitted as full-line redraw");
    ck(strstr(hd, "\033[2;2H") && strstr(hd, "\033[3;2H"),
       "sparse rows emitted as column placements, merged into ONE diff payload");
    ck(strstr(hd, "abc") == NULL && strstr(hd, "def") == NULL,
       "hybrid does not re-send unchanged sparse-row text");
    free(hd);
    /* 同一份数据：AUTO 只能二选一，混合逐行决策 */
    size_t ln2 = A->col_diff(HP, HN, NULL, 0);
    char* ld = (char*)malloc(ln2); A->col_diff(HP, HN, ld, ln2);
    vapor_col_stats_t cs2; A->col_diff_stats(&cs2);
    ck(cs2.column_bytes >= st.hybrid_bytes, "pure column cost >= hybrid cost");
    free(ld);
    ck(A->diff_mode_set(VAPOR_DIFF_HYBRID) == VAPOR_OK &&
       A->diff_mode() == VAPOR_DIFF_HYBRID, "diff_mode_set HYBRID");
    ck(A->diff_mode_set(4) == VAPOR_ERR_INVALID_ARG, "diff_mode_set rejects out of range");

    /* ---- 行变短擦尾 / CJK 宽字符列对齐 ---- */
    cd = col_diff_s("abcdef", "ab");
    ck(strstr(cd, "\033[K") != NULL, "shorter new line gets CSI K tail erase");
    free(cd);
    cd = col_diff_s("甲A", "甲B");
    ck(strstr(cd, "\033[1;3H") != NULL, "CJK wide char advances two display columns");
    ck(strstr(cd, "B") != NULL, "changed cell after CJK emits only the glyph");
    free(cd);

    /* ---- 属性 span 参与列 diff：bold 开/关序列 ---- */
    vapor_attr_span_t bold_span = mkspan(1, 2, 1, VAPOR_ATTR_BOLD, "hl");
    A->attr_place(&bold_span);
    cd = col_diff_s("abc", "aXc");
    ck(strstr(cd, "\033[1m") && strstr(cd, "\033[22m"),
       "matched attr span injects on/off SGR around changed cell");
    free(cd);
    A->attr_clear();

    /* ---- diff_mode 切换 ---- */
    ck(A->diff_mode_set(VAPOR_DIFF_COLUMN) == VAPOR_OK && A->diff_mode() == VAPOR_DIFF_COLUMN,
       "diff_mode_set COLUMN");
    ck(A->diff_mode_set(VAPOR_DIFF_AUTO) == VAPOR_OK && A->diff_mode() == VAPOR_DIFF_AUTO,
       "diff_mode_set AUTO");
    ck(A->diff_mode_set(99) == VAPOR_ERR_INVALID_ARG, "diff_mode_set rejects invalid");
    ck(A->diff_mode_set(VAPOR_DIFF_LINE) == VAPOR_OK, "diff_mode_set back to LINE");

    /* ---- IO 后端 + caps：走 App 渲染路径验证 AUTO 选列级 ---- */
    io_reset();
    vapor_io_t io;
    memset(&io, 0, sizeof(io));
    io.struct_size = sizeof(io); io.abi_version = VAPOR_ABI_VERSION;
    io.write = &io_write; io.flush = &io_flush; io.dimensions = &io_dims;
    io.is_tty = &io_tty; io.now = &io_now; io.user = &IO;
    ck(A->io_install(&io) == VAPOR_OK, "io_install (R2 table unchanged)");
    vapor_caps_t caps;
    memset(&caps, 0, sizeof(caps));
    caps.struct_size = sizeof(caps); caps.abi_version = VAPOR_ABI_VERSION;
    caps.backend = VAPOR_GB_HALFBLOCK; caps.probe_epoch = 31;
    ck(A->caps_install(&caps) == VAPOR_OK, "caps_install (R4 table unchanged)");
    ck(A->diff_mode_set(VAPOR_DIFF_AUTO) == VAPOR_OK, "set AUTO before app render");
    vapor_app_t* app = NULL;
    ck(A->app_create("line {{ n }}", "{\"n\":1}", 40, &app) == VAPOR_OK, "app_create");
    char* t = app_render_s(app); free(t);
    /* 触发一次状态变化 → frame_diff 在 AUTO 下比较两种产物 */
    vapor_value_t* nine = A->value_int(9);
    size_t rn = A->app_set(app, "n", nine, NULL, 0);
    char* rb = (char*)malloc(rn); A->app_set(app, "n", nine, rb, rn); free(rb);
    A->value_release(nine);
    ck(A->col_diff_stats(&st) == VAPOR_OK, "col_diff_stats after frame");
    ck(st.line_bytes > 0 && st.column_bytes > 0, "both line and column costs estimated");
    ck(st.mode == VAPOR_DIFF_COLUMN, "AUTO picked COLUMN when it was cheaper");
    ck(IO.n > 0, "commit emitted bytes through io.write");

    /* ---- 组件 ctx 属性访问器 + debug_trace 扩列 ---- */
    vapor_component_desc_t cd4;
    memset(&cd4, 0, sizeof(cd4));
    cd4.struct_size = VAPOR_COMPONENT_DESC_SIZE_R4; cd4.abi_version = VAPOR_ABI_VERSION;
    cd4.name = "r5_tag"; cd4.render = &comp_render;
    ck(A->component_register(&cd4) == VAPOR_OK, "R4-size component registers on R5");
    vapor_app_t* ca = NULL;
    ck(A->app_create_json(vnode_json("r5_tag"), "{}", 40, &ca) == VAPOR_OK,
       "app_create_json r5_tag");
    t = app_render_s(ca);
    ck(strcmp(t, "r5-line") == 0, "component frame text unchanged (attrs stay side channel)");
    free(t);
    ck(g_ctx_bits == (VAPOR_ATTR_BOLD | VAPOR_ATTR_DIM),
       "ctx_attr_bits read back declared span bits");
    char* dbg = app_json_s(ca, "debug_trace");
    ck(strstr(dbg, "\"attrs\"") && strstr(dbg, "\"diff_mode\"") &&
       strstr(dbg, "\"col_diff_stats\"") && strstr(dbg, "\"caps\""),
       "debug_trace shows attrs/diff_mode/col_diff_stats/caps, not in frame text");
    free(dbg);
    A->app_free(ca);
    A->component_unregister("r5_tag");
    A->app_free(app);

    /* ---- 清理挂钩 ---- */
    A->attr_clear();
    size_t z = A->attr_spans_json(NULL, 0);
    char* zj = (char*)malloc(z); A->attr_spans_json(zj, z);
    ck(strcmp(zj, "[]") == 0, "attr_clear empties span table");
    free(zj);
    ck(A->attr_unregister("glow") == VAPOR_OK, "attr_unregister custom glow");
    A->caps_clear();
    A->io_clear();
    ck(A->io_installed() == 0, "io_clear disposes registry and syncs TTY");

    printf(fails ? "R5 TESTS FAILED: %d\n" : "R5 ALL PASS (%d)\n", fails);
    return fails ? 1 : 0;
}
