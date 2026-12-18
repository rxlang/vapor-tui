/* -*- coding: utf-8 -*-
 * R4 演示：纯 C 宿主装 caps → 注册带 graphic_render 的组件 → 驱动一帧。
 *
 *   gcc -std=c99 -Iinclude examples/image_host.c libvapor.a \
 *       -lstdc++ -ldl -lm -pthread -o image_host && ./image_host
 *
 * 顺序：io_install → caps_install（或 caps_detect）→ host_install →
 * component_register → app_create* → 渲染循环 → 清理。
 * 帧文本里永远不会出现图形字节；commit 旁路序列由 io.write 捕获。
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

static int graphics = 0;
static vapor_status_t VAPOR_CALL text_render(void* u, vapor_component_ctx_t* c,
                                              vapor_value_t** out) {
    (void)u; (void)c;
    *out = A->value_str("vapor image frame");
    return VAPOR_OK;
}
static vapor_status_t VAPOR_CALL graphic_render(void* u, vapor_component_ctx_t* c) {
    (void)u;
    graphics++;
    vapor_graphic_intent_t it;
    memset(&it, 0, sizeof(it));
    it.struct_size = sizeof(it); it.abi_version = VAPOR_ABI_VERSION;
    it.id = A->ctx_graphic_key(c, "logo");   /* For 用项 key，id 稳定 */
    it.row = 2; it.col = 1; it.w = 8; it.h = 3;
    it.source = "logo.png"; it.source_kind = 0; it.format = 1;
    return A->ctx_graphic_place(c, &it);
}

static char* app_render_s(vapor_app_t* a) {
    size_t n = A->app_render(a, NULL, 0);
    char* b = (char*)malloc(n);
    A->app_render(a, b, n);
    return b;
}

int main(int argc, char** argv) {
    (void)argc;
    A = vapor_abi_table();
    if (A->struct_size < VAPOR_ABI_SIZE_R4) { fprintf(stderr, "R4 required\n"); return 1; }

    /* 1. IO 后端（vapor_io_t 未被 R4 改动） */
    memset(&IO, 0, sizeof(IO));
    vapor_io_t io;
    memset(&io, 0, sizeof(io));
    io.struct_size = sizeof(io); io.abi_version = VAPOR_ABI_VERSION;
    io.write = &io_write; io.flush = &io_flush; io.dimensions = &io_dims;
    io.is_tty = &io_tty; io.now = &io_now; io.user = &IO;
    A->io_install(&io);

    /* 2. 能力：宿主直接填一份探测结果（也可 A->caps_detect(NULL) 显式探测） */
    vapor_caps_t caps;
    memset(&caps, 0, sizeof(caps));
    caps.struct_size = sizeof(caps); caps.abi_version = VAPOR_ABI_VERSION;
    caps.backend = (argv[1] && strcmp(argv[1], "halfblock") == 0)
                       ? VAPOR_GB_HALFBLOCK : VAPOR_GB_KITTY_GRAPHICS;
    caps.cell_px_w = 8; caps.cell_px_h = 16;
    caps.sixel_regs = 256; caps.sixel_geom = 1024;
    caps.sync_output = 1;
    caps.probe_epoch = 1;
    A->caps_install(&caps);

    /* 3. R4 尺寸组件：render 签名不变，末尾追加 graphic_render */
    vapor_component_desc_t d;
    memset(&d, 0, sizeof(d));
    d.struct_size = VAPOR_COMPONENT_DESC_SIZE_R4;
    d.abi_version = VAPOR_ABI_VERSION;
    d.name = "r4_image";
    d.render = &text_render;
    d.doc = "R4 image component (graphic_render side channel)";
    *((vapor_status_t (VAPOR_CALL **)(void*, vapor_component_ctx_t*))
        ((char*)&d + VAPOR_COMPONENT_DESC_SIZE_R3)) = &graphic_render;
    if (A->component_register(&d) != VAPOR_OK) { fprintf(stderr, "register failed\n"); return 1; }

    /* 4. 以 JSON VNode 为根创建 App */
    const char* root =
        "{\"__vnode__\":true,\"tag\":\"r4_image\",\"props\":{},"
        "\"children\":[],\"text\":\"\",\"on\":{},\"key\":null}";
    vapor_app_t* app = NULL;
    if (A->app_create_json(root, "{}", 60, &app) != VAPOR_OK) return 1;

    /* 5. 渲染循环；帧文本不含图形字节 */
    memset(&IO, 0, sizeof(IO));
    char* frame = app_render_s(app);
    int frame_has_gfx = (strstr(frame, "\033_G") || strstr(frame, "\033Pq")) ? 1 : 0;
    printf("frame text   : %s\n", frame); free(frame);
    printf("graphics     : %d intent(s) via graphic_render\n", graphics);
    printf("commit bytes : %zu\n", IO.n);
    printf("sync wrap    : %s\n",
           (strstr(IO.out, "\033[?2026h") && strstr(IO.out, "\033[?2026l")) ? "yes" : "no");
    printf("kitty inband : %s\n", strstr(IO.out, "t=d") ? "yes" : "no (halfblock)");
    printf("place loc    : %s\n", strstr(IO.out, "\033[2;1H") ? "CSI 2;1H" : "none");
    printf("frame has gfx bytes : %s\n", frame_has_gfx ? "BROKEN" : "no");

    /* 6. 清理挂钩：app_free → component_unregister → caps_clear → io_clear */
    A->app_free(app);
    A->component_unregister("r4_image");
    A->caps_clear();
    A->io_clear();
    return 0;
}
