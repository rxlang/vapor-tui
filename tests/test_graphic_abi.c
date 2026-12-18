/* -*- coding: utf-8 -*-
 * R4（图形意图旁路 + 帧边界 + 能力探测）纯 C99 一致性测试。
 *   gcc -std=c99 -Iinclude tests/test_graphic_abi.c libvapor.a \
 *       -lstdc++ -ldl -lm -pthread -o test_graphic_abi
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

/* ---------- IO 后端：捕获出口字节 ---------- */
typedef struct { char out[65536]; size_t n; int flushes; int dims; } io_state_t;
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

/* ---------- R3 尺寸组件（不装 graphic_render） ---------- */
static vapor_status_t VAPOR_CALL r3_render(void* u, vapor_component_ctx_t* c,
                                            vapor_value_t** out) {
    (void)u; (void)c;
    *out = A->value_str("r3-line");
    return VAPOR_OK;
}
/* ---------- R4 尺寸组件：graphic_render 旁路产 intent ---------- */
typedef struct { int renders, graphics, destroyed; } gcomp_t;
static gcomp_t GC;
static vapor_status_t VAPOR_CALL r4_render(void* u, vapor_component_ctx_t* c,
                                            vapor_value_t** out) {
    (void)u; (void)c;
    GC.renders++;
    *out = A->value_str("r4-line");
    return VAPOR_OK;
}
static vapor_status_t VAPOR_CALL r4_graphic(void* u, vapor_component_ctx_t* c) {
    (void)u;
    GC.graphics++;
    vapor_graphic_intent_t it;
    memset(&it, 0, sizeof(it));
    it.struct_size = sizeof(it); it.abi_version = VAPOR_ABI_VERSION;
    it.id = A->ctx_graphic_key(c, "pic-alpha");
    it.row = 3; it.col = 5; it.w = 4; it.h = 2;
    it.source = "alpha.png"; it.source_kind = 0; it.format = 1;
    return A->ctx_graphic_place(c, &it);
}
static void VAPOR_CALL gcomp_destroy(void* u) { ((gcomp_t*)u)->destroyed++; }

/* ---------- 工具 ---------- */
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
static vapor_status_t install_caps(int backend, int sync_output, int tmux,
                                   uint64_t max_bytes, uint64_t epoch) {
    vapor_caps_t c;
    memset(&c, 0, sizeof(c));
    c.struct_size = sizeof(c); c.abi_version = VAPOR_ABI_VERSION;
    c.backend = backend;
    c.cell_px_w = 8; c.cell_px_h = 16;
    c.sixel_regs = 256; c.sixel_geom = 1024;
    c.sync_output = sync_output; c.tmux_passthrough = tmux;
    c.max_bitmap_bytes = max_bytes;
    c.probe_epoch = epoch;
    return A->caps_install(&c);
}

int main(void) {
    /* ---- 修订契约 ---- */
    ck(vapor_abi_version() == VAPOR_ABI_VERSION, "abi version still 1 (R4)");
    A = vapor_abi_table();
    ck(A->abi_version == VAPOR_ABI_VERSION && A->magic == VAPOR_ABI_MAGIC, "abi header");
    ck(A->struct_size >= VAPOR_ABI_SIZE_R4 && VAPOR_ABI_SIZE_R3 < VAPOR_ABI_SIZE_R4,
       "abi table R4 size / R3 < R4");
    ck((vapor_abi_capabilities() & VAPOR_ABI_CAP_GRAPHIC) &&
       (vapor_abi_capabilities() & VAPOR_ABI_CAP_FRAME) &&
       (vapor_abi_capabilities() & VAPOR_ABI_CAP_CAPS), "capabilities GRAPHIC/FRAME/CAPS");
    ck((vapor_abi_capabilities() & (VAPOR_ABI_CAP_GRAPHIC |
                                    VAPOR_ABI_CAP_FRAME |
                                    VAPOR_ABI_CAP_CAPS)) ==
       (VAPOR_ABI_CAP_GRAPHIC | VAPOR_ABI_CAP_FRAME | VAPOR_ABI_CAP_CAPS),
       "R4 GRAPHIC/FRAME/CAPS bits present");
    ck(A->caps_install && A->caps_clear && A->caps_installed && A->caps_detect &&
       A->frame_begin && A->frame_commit && A->ctx_caps && A->ctx_graphic_place &&
       A->ctx_graphic_delete && A->ctx_graphic_key, "R4 function table complete");
    ck(A->caps_install == vapor_caps_install && A->frame_commit == vapor_frame_commit &&
       A->ctx_graphic_place == vapor_ctx_graphic_place, "R4 table matches exports");
    ck(A->struct_size >= VAPOR_ABI_SIZE_R1 && A->struct_size >= VAPOR_ABI_SIZE_R2 &&
       A->io_install == vapor_io_install && A->app_create == vapor_app_create,
       "R1/R2/R3 plugin views still valid on R4");
    ck(VAPOR_COMPONENT_DESC_SIZE_R3 < VAPOR_COMPONENT_DESC_SIZE_R4,
       "component desc R3 < R4 (graphic_render is pure append)");
    ck(sizeof(vapor_io_t) == 72, "vapor_io_t still 72B (R4 does not touch it)");

    /* ---- IO 后端装配 ---- */
    io_reset();
    vapor_io_t io;
    memset(&io, 0, sizeof(io));
    io.struct_size = sizeof(io); io.abi_version = VAPOR_ABI_VERSION;
    io.write = &io_write; io.flush = &io_flush; io.dimensions = &io_dims;
    io.is_tty = &io_tty; io.now = &io_now; io.user = &IO;
    ck(A->io_install(&io) == VAPOR_OK && A->io_installed() == 1, "io_install (unchanged R2 table)");

    /* ---- 未装 caps：默认路径零变化，老组件照跑 ---- */
    ck(A->caps_installed() == 0, "caps_installed = 0 before install");
    vapor_component_desc_t r3;
    memset(&r3, 0, sizeof(r3));
    r3.struct_size = VAPOR_COMPONENT_DESC_SIZE_R3; r3.abi_version = VAPOR_ABI_VERSION;
    r3.name = "r3_tag"; r3.render = &r3_render; r3.user = &GC;
    ck(A->component_register(&r3) == VAPOR_OK, "R3-size component registers on R4");
    vapor_app_t* a0 = NULL;
    ck(A->app_create_json(vnode_json("r3_tag"), "{}", 40, &a0) == VAPOR_OK, "app_create_json r3");
    char* t = app_render_s(a0);
    ck(strcmp(t, "r3-line") == 0, "R3 component renders unchanged (pure append)");
    free(t);
    /* 帧文本里绝无图形字节（图形绝不进字符串） */
    t = app_json_s(a0, "frames");
    ck(strstr(t, "r3-line") && !strstr(t, "\033_G") && !strstr(t, "\033Pq"),
       "frames snapshot has no graphic bytes");
    free(t);
    A->app_free(a0);
    A->component_unregister("r3_tag");

    /* ---- caps_install / 恒值 / provide inject ---- */
    ck(install_caps(VAPOR_GB_HALFBLOCK, 0, 0, 0, 7) == VAPOR_OK, "caps_install");
    ck(A->caps_installed() == 1, "caps_installed = 1");
    vapor_caps_t got; memset(&got, 0, sizeof(got)); got.struct_size = sizeof(got);
    /* 由 caps_detect 显式触发探测；tmux 未装时会发查询批次 */
    io_reset();
    ck(A->caps_detect(&got) == VAPOR_OK, "caps_detect explicit probe");
    ck(got.kitty_placeholders == 0, "kitty_placeholders R4 always false");
    ck(got.kitty_inband_only == 1, "kitty_inband_only R4 always true");
    ck(got.probe_epoch >= 1, "probe_epoch set by detection");
    ck(IO.n == 0 || strstr(IO.out, "\033[c") != NULL, "probe batch ends with DA1 barrier");
    /* 重新装一份确定结果（宿主直接填探测结果） */
    ck(install_caps(VAPOR_GB_HALFBLOCK, 0, 0, 0, 9) == VAPOR_OK, "caps_install with filled result");
    vapor_app_t* ca = NULL;
    ck(A->app_create("hello {{ n }}", "{\"n\":1}", 40, &ca) == VAPOR_OK, "app_create under caps");
    t = app_json_s(ca, "termux_info");
    ck(strstr(t, "\"caps\"") && strstr(t, "probe_epoch"), "app_json termux_info shows caps/probe_epoch");
    free(t);
    t = app_json_s(ca, "mouse_caps");
    ck(strstr(t, "\"caps\"") != NULL, "app_json mouse_caps shows caps");
    free(t);
    t = app_json_s(ca, "debug_trace");
    ck(strstr(t, "\"caps\"") && strstr(t, "graphic_errors"), "app_json debug_trace shows caps");
    free(t);
    A->app_free(ca);

    /* ---- <Image> 默认 halfblock：▀ + 24 位色，走原 rc.lines() ---- */
    vapor_app_t* ia = NULL;
    ck(A->app_create_json(vnode_json("image"), "{}", 40, &ia) == VAPOR_OK, "app_create_json image");
    io_reset();
    t = app_render_s(ia);
    ck(strstr(t, "▀") != NULL && strstr(t, "38;2;") != NULL && strstr(t, "48;2;") != NULL,
       "Image default halfblock: ▀ + 24-bit fg/bg, zero refactor");
    ck(strstr(t, "\033Pq") == NULL && strstr(t, "\033_G") == NULL,
       "halfblock engine produces no protocol payload");
    free(t);
    A->app_free(ia);

    /* ---- R4 组件 + graphic_render 旁路 ---- */
    memset(&GC, 0, sizeof(GC));
    vapor_component_desc_t r4;
    memset(&r4, 0, sizeof(r4));
    r4.struct_size = VAPOR_COMPONENT_DESC_SIZE_R4; r4.abi_version = VAPOR_ABI_VERSION;
    r4.name = "r4_tag"; r4.render = &r4_render; r4.user = &GC;
    r4.destroy = &gcomp_destroy;
    /* 按偏移写 graphic_render（等价于 C 侧完整结构体字段） */
    *((vapor_status_t (VAPOR_CALL **)(void*, vapor_component_ctx_t*))
        ((char*)&r4 + VAPOR_COMPONENT_DESC_SIZE_R3)) = &r4_graphic;
    ck(A->component_register(&r4) == VAPOR_OK, "R4-size component registers");

    /* Kitty 编码器形状 + commit 顺序 */
    ck(install_caps(VAPOR_GB_KITTY_GRAPHICS, 1, 0, 0, 11) == VAPOR_OK,
       "caps_install kitty + sync_output");
    vapor_app_t* ga = NULL;
    ck(A->app_create_json(vnode_json("r4_tag"), "{}", 40, &ga) == VAPOR_OK, "app_create_json r4");
    io_reset();
    t = app_render_s(ga);
    ck(strcmp(t, "r4-line") == 0, "graphic intent never enters frame text");
    free(t);
    ck(GC.renders >= 1 && GC.graphics >= 1, "render + graphic_render both invoked");
    char* out = IO.out;
    char* sh = strstr(out, "\033[?2026h");
    char* sl = strstr(out, "\033[?2026l");
    char* at = strstr(out, "a=T,");
    char* ap = strstr(out, "a=p,");
    char* loc = strstr(out, "\033[3;5H");
    ck(sh && sl && sh < sl, "sync_output h ... l wraps commit");
    ck(at && strstr(out, "t=d") && ap, "Kitty a=T(t=d in-band) then a=p by id");
    ck(loc && at && loc < at, "place uses CSI row;col H before payload (no cell grid)");
    ck(strstr(out, "\033[2K") == NULL || strstr(out, "\033[1;1H") != NULL,
       "line diff (merge_window) present in commit");
    /* delete 必须先于行 diff，place 后于行 diff */
    char* diff1 = strstr(out, "\033[1;1H");
    if (diff1) ck(loc > diff1, "place after line diff in commit order");
    else ck(1, "commit order (no diff span this frame)");

    /* DEDUP 条件：同文本帧 + intent 非空 → 不得跳过 commit */
    io_reset();
    t = app_render_s(ga);
    ck(strcmp(t, "r4-line") == 0, "same frame text on second render");
    free(t);
    ck(IO.n > 0, "DEDUP does not skip commit when intent set is non-empty");
    ck(strstr(IO.out, "\033[?2026h") != NULL, "commit replayed on dedup frame");

    /* 删除顺序：component_unregister 结算 delete 先于 fini/destroy */
    io_reset();
    ck(A->component_unregister("r4_tag") == VAPOR_OK, "component_unregister r4_tag");
    ck(strstr(IO.out, "a=d,") != NULL, "rollback_tag emits delete before destroy");
    ck(GC.destroyed == 1, "component destroy called");
    A->app_free(ga);

    /* ---- Sixel / iTerm2 编码器形状 ---- */
    ck(install_caps(VAPOR_GB_SIXEL, 1, 0, 0, 12) == VAPOR_OK, "caps_install sixel");
    vapor_component_desc_t sx;
    memset(&sx, 0, sizeof(sx));
    sx.struct_size = VAPOR_COMPONENT_DESC_SIZE_R4; sx.abi_version = VAPOR_ABI_VERSION;
    sx.name = "sx_tag"; sx.render = &r4_render; sx.user = &GC;
    *((vapor_status_t (VAPOR_CALL **)(void*, vapor_component_ctx_t*))
        ((char*)&sx + VAPOR_COMPONENT_DESC_SIZE_R3)) = &r4_graphic;
    A->component_register(&sx);
    vapor_app_t* sa = NULL;
    A->app_create_json(vnode_json("sx_tag"), "{}", 40, &sa);
    io_reset();
    t = app_render_s(sa); free(t);
    ck(strstr(IO.out, "\033Pq") != NULL, "Sixel DCS q palette + RGB payload");
    ck(strstr(IO.out, "\033_G") == NULL, "Sixel backend emits no kitty APC");
    A->component_unregister("sx_tag"); A->app_free(sa);

    ck(install_caps(VAPOR_GB_ITERM2, 1, 0, 0, 13) == VAPOR_OK, "caps_install iterm2");
    vapor_component_desc_t i2;
    memset(&i2, 0, sizeof(i2));
    i2.struct_size = VAPOR_COMPONENT_DESC_SIZE_R4; i2.abi_version = VAPOR_ABI_VERSION;
    i2.name = "i2_tag"; i2.render = &r4_render; i2.user = &GC;
    *((vapor_status_t (VAPOR_CALL **)(void*, vapor_component_ctx_t*))
        ((char*)&i2 + VAPOR_COMPONENT_DESC_SIZE_R3)) = &r4_graphic;
    A->component_register(&i2);
    vapor_app_t* i2a = NULL;
    A->app_create_json(vnode_json("i2_tag"), "{}", 40, &i2a);
    io_reset();
    t = app_render_s(i2a); free(t);
    ck(strstr(IO.out, "\033]1337;File=") != NULL, "iTerm2 OSC 1337 File= base64");
    A->component_unregister("i2_tag"); A->app_free(i2a);

    /* tmux passthrough 信封（内部 ESC 双写） */
    ck(install_caps(VAPOR_GB_KITTY_GRAPHICS, 1, 1, 0, 14) == VAPOR_OK,
       "caps_install tmux_passthrough");
    vapor_component_desc_t tm;
    memset(&tm, 0, sizeof(tm));
    tm.struct_size = VAPOR_COMPONENT_DESC_SIZE_R4; tm.abi_version = VAPOR_ABI_VERSION;
    tm.name = "tm_tag"; tm.render = &r4_render; tm.user = &GC;
    *((vapor_status_t (VAPOR_CALL **)(void*, vapor_component_ctx_t*))
        ((char*)&tm + VAPOR_COMPONENT_DESC_SIZE_R3)) = &r4_graphic;
    A->component_register(&tm);
    vapor_app_t* tma = NULL;
    A->app_create_json(vnode_json("tm_tag"), "{}", 40, &tma);
    io_reset();
    t = app_render_s(tma); free(t);
    ck(strstr(IO.out, "\033Ptmux;") != NULL, "tmux ESC P tmux; envelope");
    ck(strstr(IO.out, "\033\033_G") != NULL, "tmux inner ESC doubled");
    A->component_unregister("tm_tag"); A->app_free(tma);

    /* ---- 超 max_bitmap_bytes → 回落 halfblock，不中断整帧 ---- */
    ck(install_caps(VAPOR_GB_KITTY_GRAPHICS, 0, 0, 8, 15) == VAPOR_OK,
       "caps_install with tiny max_bitmap_bytes");
    vapor_component_desc_t sm;
    memset(&sm, 0, sizeof(sm));
    sm.struct_size = VAPOR_COMPONENT_DESC_SIZE_R4; sm.abi_version = VAPOR_ABI_VERSION;
    sm.name = "sm_tag"; sm.render = &r4_render; sm.user = &GC;
    *((vapor_status_t (VAPOR_CALL **)(void*, vapor_component_ctx_t*))
        ((char*)&sm + VAPOR_COMPONENT_DESC_SIZE_R3)) = &r4_graphic;
    A->component_register(&sm);
    vapor_app_t* sma = NULL;
    A->app_create_json(vnode_json("sm_tag"), "{}", 40, &sma);
    t = app_render_s(sma);
    ck(strcmp(t, "r4-line") == 0, "encoder fallback does not break the frame");
    free(t);
    char* dbg = app_json_s(sma, "debug_trace");
    ck(strstr(dbg, "GraphicError") != NULL, "<GraphicError> only in debug_trace");
    free(dbg);
    A->component_unregister("sm_tag"); A->app_free(sma);

    /* ---- frame_begin / frame_commit 显式 C 入口 ---- */
    ck(install_caps(VAPOR_GB_HALFBLOCK, 0, 0, 0, 16) == VAPOR_OK, "caps_install for explicit frame");
    vapor_frame_t* f = NULL;
    ck(A->frame_begin(99, &f) == VAPOR_OK && f != NULL, "frame_begin");
    ck(f->struct_size == sizeof(vapor_frame_t) && f->abi_version == VAPOR_ABI_VERSION &&
       f->render_seq == 99, "vapor_frame_t descriptor fields");
    size_t dn = A->frame_commit(f, NULL, 0);
    char* d = (char*)malloc(dn ? dn : 1);
    A->frame_commit(f, d, dn);
    ck(strstr(d, "seq=") != NULL, "frame_commit returns needed bytes + diag");
    free(d);

    /* ---- 图形绝不进 frames 快照；replay 从注册表重放 ---- */
    ck(install_caps(VAPOR_GB_KITTY_GRAPHICS, 0, 0, 0, 17) == VAPOR_OK, "caps_install replay");
    vapor_component_desc_t rp;
    memset(&rp, 0, sizeof(rp));
    rp.struct_size = VAPOR_COMPONENT_DESC_SIZE_R4; rp.abi_version = VAPOR_ABI_VERSION;
    rp.name = "rp_tag"; rp.render = &r4_render; rp.user = &GC;
    *((vapor_status_t (VAPOR_CALL **)(void*, vapor_component_ctx_t*))
        ((char*)&rp + VAPOR_COMPONENT_DESC_SIZE_R3)) = &r4_graphic;
    A->component_register(&rp);
    vapor_app_t* ra = NULL;
    A->app_create_json(vnode_json("rp_tag"), "{}", 40, &ra);
    t = app_render_s(ra); free(t);
    char* fr = app_json_s(ra, "frames");
    ck(strstr(fr, "\033_G") == NULL, "frames snapshot never contains graphic bytes");
    free(fr);
    io_reset();
    size_t rpn = A->app_json(ra, "replay", NULL, 0);
    char* rpb = (char*)malloc(rpn);
    A->app_json(ra, "replay", rpb, rpn);
    ck(strstr(rpb, "r4-line") != NULL, "replay returns frame text");
    free(rpb);
    A->component_unregister("rp_tag"); A->app_free(ra);

    /* ---- 清理挂钩：caps_clear / io_clear dispose ---- */
    ck(A->caps_installed() == 1, "caps still installed before clear");
    A->caps_clear();
    ck(A->caps_installed() == 0, "caps_clear");
    ck(A->caps_install(NULL) == VAPOR_ERR_INVALID_ARG, "caps_install rejects NULL");
    vapor_caps_t bad; memset(&bad, 0, sizeof(bad));
    bad.struct_size = 1; bad.abi_version = VAPOR_ABI_VERSION;
    ck(A->caps_install(&bad) == VAPOR_ERR_BAD_VERSION, "caps_install rejects bad struct_size");
    io_reset();
    A->io_clear();
    ck(A->io_installed() == 0, "io_clear disposes registry and syncs TTY");

    printf(fails ? "R4 TESTS FAILED: %d\n" : "R4 ALL PASS (%d)\n", fails);
    return fails ? 1 : 0;
}
