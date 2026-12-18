/* -*- coding: utf-8 -*-
 * R2 演示：纯 C 宿主注入 IO/终端后端表 + 宿主服务表，再用表达式求值走完整闭环。
 *
 *   gcc -std=c99 -Iinclude examples/host_backend.c libvapor.a \
 *       -lstdc++ -ldl -lm -pthread -o host_backend && ./host_backend
 *
 * 宿主不引用任何 C++ 类型；引擎的输出、尺寸、键盘、时钟、VFS 全部由这里提供。
 */
#include "vapor/expr_abi.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const vapor_abi_t* A = NULL;

typedef struct {
    char out[4096]; size_t out_n;
    int flushes;
    int calls;
} backend_t;

static vapor_status_t VAPOR_CALL be_write(void* u, const char* b, size_t n) {
    backend_t* s = (backend_t*)u;
    if (s->out_n + n < sizeof(s->out)) { memcpy(s->out + s->out_n, b, n); s->out_n += n; }
    return VAPOR_OK;
}
static vapor_status_t VAPOR_CALL be_flush(void* u) { ((backend_t*)u)->flushes++; return VAPOR_OK; }
static vapor_status_t VAPOR_CALL be_dimensions(void* u, int32_t* w, int32_t* h) {
    (void)u; *w = 72; *h = 20; return VAPOR_OK;
}
static int32_t VAPOR_CALL be_is_tty(void* u) { (void)u; return 1; }
static double VAPOR_CALL be_now(void* u) { (void)u; return 42.0; }
static size_t VAPOR_CALL be_read_key(void* u, char* buf, size_t cap, double t) {
    (void)u; (void)t;
    const char* k = "ENTER"; size_t n = 5 < cap ? 5 : cap;
    memcpy(buf, k, n); return n;
}

/* 宿主服务：vfs.read 由宿主提供，其余 group 一律回落引擎中性实现 */
static vapor_status_t VAPOR_CALL be_call(void* u, const char* group, const char* method,
                                        const vapor_value_t* const* args, size_t argc,
                                        vapor_value_t** out) {
    backend_t* s = (backend_t*)u;
    s->calls++;
    if (strcmp(group, "vfs") == 0 && strcmp(method, "read") == 0) {
        char path[128];
        A->value_str_copy(argc ? args[0] : NULL, path, sizeof(path));
        char msg[192];
        int n = snprintf(msg, sizeof(msg), "[host fs] %s", path);
        *out = A->value_strn(msg, (size_t)n);
        return VAPOR_OK;
    }
    return VAPOR_ERR_NOT_FOUND;
}
static int32_t VAPOR_CALL be_probe(void* u, const char* group) {
    (void)u; return strcmp(group, "vfs") == 0;
}

int main(void) {
    A = vapor_abi_table();
    if (A->abi_version != VAPOR_ABI_VERSION || A->magic != VAPOR_ABI_MAGIC ||
        A->struct_size < VAPOR_ABI_SIZE_R2) {
        fprintf(stderr, "engine ABI R2 required\n");
        return 1;
    }

    backend_t be;
    memset(&be, 0, sizeof(be));

    vapor_io_t io;
    memset(&io, 0, sizeof(io));
    io.struct_size = sizeof(io); io.abi_version = VAPOR_ABI_VERSION;
    io.write = &be_write; io.flush = &be_flush; io.dimensions = &be_dimensions;
    io.is_tty = &be_is_tty; io.now = &be_now; io.read_key = &be_read_key;
    io.user = &be;
    vapor_status_t st = A->io_install(&io);

    vapor_host_t h;
    memset(&h, 0, sizeof(h));
    h.struct_size = sizeof(h); h.abi_version = VAPOR_ABI_VERSION;
    h.call = &be_call; h.probe = &be_probe; h.user = &be;
    if (st == VAPOR_OK) st = A->host_install(&h);
    if (st != VAPOR_OK) { fprintf(stderr, "install failed: %s\n", vapor_status_message(st)); return 1; }

    /* 宿主服务进入模板表达式上下文；回落路径也一并演示 */
    vapor_ctx_t* ctx = A->ctx_new_default();
    const char* exprs[] = {
        "vfs['read']('/docs/GUIDE.md')",
        "len(vfs['read']('abc'))",
        "pkg['list']()",            /* 未提供 → 回落中性包注册表 */
        "1 + 2 * 3"
    };
    for (size_t i = 0; i < sizeof(exprs)/sizeof(exprs[0]); ++i) {
        vapor_value_t* out = NULL;
        vapor_status_t r = A->expr_eval(exprs[i], ctx, &out);
        size_t need = A->value_stringify(out, 1, NULL, 0);
        char* s = (char*)malloc(need);
        A->value_stringify(out, 1, s, need);
        printf("%s  =>  %s  (status=%s)\n", exprs[i], s, vapor_status_message(r));
        free(s);
        if (out) A->value_release(out);
    }
    A->ctx_free(ctx);

    /* 数据面闭环：模板 → .or JSON → 校验 */
    size_t n = A->or_build("hello {{ n }}", NULL, 0);
    char* orsrc = (char*)malloc(n);
    A->or_build("hello {{ n }}", orsrc, n);
    size_t vn = A->or_verify(orsrc, strlen(orsrc), NULL, 0);
    char* vj = (char*)malloc(vn);
    A->or_verify(orsrc, strlen(orsrc), vj, vn);
    printf("or_verify => %s\n", vj);
    free(vj); free(orsrc);

    printf("host.calls=%d  io.flushes=%d  io.out_bytes=%zu\n",
           be.calls, be.flushes, be.out_n);

    A->host_clear();
    A->io_clear();
    return 0;
}
