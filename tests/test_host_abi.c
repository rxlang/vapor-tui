/* -*- coding: utf-8 -*-
 * R2（IO/终端后端表 + 宿主服务表 + 数据面）纯 C99 一致性测试。
 *   gcc -std=c99 -Iinclude tests/test_host_abi.c libvapor.a -lstdc++ -ldl -lm -pthread -o test_host_abi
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

/* ---------------- IO 后端状态 ---------------- */
typedef struct {
    char out[8192]; size_t out_n;
    int flushes, destroyed;
    int w, h, tty;
    double now;
    char key[64]; size_t key_n;
} io_state_t;
static io_state_t IO;

static vapor_status_t VAPOR_CALL io_write(void* user, const char* b, size_t n) {
    io_state_t* s = (io_state_t*)user;
    if (s->out_n + n < sizeof(s->out)) { memcpy(s->out + s->out_n, b, n); s->out_n += n; }
    return VAPOR_OK;
}
static vapor_status_t VAPOR_CALL io_flush(void* user) {
    ((io_state_t*)user)->flushes++; return VAPOR_OK;
}
static size_t VAPOR_CALL io_read_key(void* user, char* buf, size_t cap, double timeout) {
    io_state_t* s = (io_state_t*)user;
    (void)timeout;
    size_t n = s->key_n < cap ? s->key_n : cap;
    memcpy(buf, s->key, n);
    return n;
}
static vapor_status_t VAPOR_CALL io_dimensions(void* user, int32_t* w, int32_t* h) {
    io_state_t* s = (io_state_t*)user;
    *w = s->w; *h = s->h; return VAPOR_OK;
}
static int32_t VAPOR_CALL io_is_tty(void* user) { return ((io_state_t*)user)->tty; }
static double VAPOR_CALL io_now(void* user) { return ((io_state_t*)user)->now; }
static void VAPOR_CALL io_destroy(void* user) { ((io_state_t*)user)->destroyed++; }

/* ---------------- 宿主服务状态 ---------------- */
typedef struct { int calls, destroyed; } host_state_t;
static host_state_t HS;

static vapor_status_t VAPOR_CALL host_call(void* user, const char* group,
                                          const char* method,
                                          const vapor_value_t* const* args,
                                          size_t argc, vapor_value_t** out) {
    host_state_t* s = (host_state_t*)user;
    s->calls++;
    if (strcmp(group, "vfs") == 0 && strcmp(method, "read") == 0) {
        char buf[256];
        size_t need = A->value_str_copy(argc ? args[0] : NULL, buf, sizeof(buf));
        const char* path = (need && need <= sizeof(buf)) ? buf : "";
        char msg[320];
        int n = snprintf(msg, sizeof(msg), "HOST-VFS:%s", path);
        *out = A->value_strn(msg, (size_t)n);
        return VAPOR_OK;
    }
    if (strcmp(group, "pkg") == 0 && strcmp(method, "list") == 0) {
        vapor_value_t* l = A->value_list();
        vapor_value_t* one = A->value_int(99);
        A->value_list_append(l, one);
        A->value_release(one);
        *out = l;
        return VAPOR_OK;
    }
    return VAPOR_ERR_NOT_FOUND;     /* 回落引擎中性实现 */
}
static int32_t VAPOR_CALL host_probe(void* user, const char* group) {
    (void)user;
    return (strcmp(group, "vfs") == 0 || strcmp(group, "pkg") == 0) ? 1 : 0;
}
static void VAPOR_CALL host_destroy(void* user) { ((host_state_t*)user)->destroyed++; }

/* ---------------- 工具 ---------------- */
static char* repr_of(const vapor_value_t* v) {
    size_t need = A->value_stringify(v, 1, NULL, 0);
    char* b = (char*)malloc(need ? need : 1);
    A->value_stringify(v, 1, b, need);
    return b;
}
static char* str_of(const vapor_value_t* v) {
    size_t need = A->value_stringify(v, 0, NULL, 0);
    char* b = (char*)malloc(need ? need : 1);
    A->value_stringify(v, 0, b, need);
    return b;
}
static vapor_value_t* eval_str(const char* expr, vapor_ctx_t* c) {
    vapor_value_t* out = NULL;
    return A->expr_eval(expr, c, &out) == VAPOR_OK ? out : NULL;
}
static char* encode_str(const vapor_value_t* v, int fmt, size_t* len) {
    size_t need = 0;
    A->value_encode(v, fmt, NULL, 0, &need);
    char* b = (char*)malloc(need ? need : 1);
    vapor_status_t st = A->value_encode(v, fmt, b, need, &need);
    if (st != VAPOR_OK) { free(b); return NULL; }
    *len = need;
    return b;
}

int main(void) {
    /* ---- 版本 / R2 函数表 ---- */
    ck(vapor_abi_version() == VAPOR_ABI_VERSION, "abi version unchanged (R2 keeps v1)");
    A = vapor_abi_table();
    ck(A->abi_version == VAPOR_ABI_VERSION && A->magic == VAPOR_ABI_MAGIC, "abi header");
    ck(A->struct_size >= VAPOR_ABI_SIZE_R2 && VAPOR_ABI_SIZE_R1 < VAPOR_ABI_SIZE_R2,
       "abi table R2 size / R1 < R2");
    ck(vapor_abi_capabilities() & VAPOR_ABI_CAP_IO &&
       vapor_abi_capabilities() & VAPOR_ABI_CAP_HOST &&
       vapor_abi_capabilities() & VAPOR_ABI_CAP_DATA, "capabilities IO/HOST/DATA");
    ck(A->io_install && A->io_clear && A->io_installed &&
       A->host_install && A->host_clear && A->host_installed && A->host_groups &&
       A->value_from_json && A->value_to_json && A->value_encode && A->value_decode &&
       A->sha256_hex && A->or_verify && A->configure && A->get_json && A->or_build,
       "R2 function table complete");
    ck(A->io_install == vapor_io_install && A->host_install == vapor_host_install &&
       A->value_encode == vapor_value_encode && A->or_build == vapor_or_build,
       "R2 table matches exports");
    /* 老插件视角：只认 R1 尺寸与主版本，前部字段必须原样可用 */
    ck(A->struct_size >= VAPOR_ABI_SIZE_R1 && A->abi_version == VAPOR_ABI_VERSION &&
       A->value_int == vapor_value_int && A->plugin_path == vapor_plugin_path,
       "R1 plugin view still valid on R2 engine");

    /* ---- IO 后端表 ---- */
    memset(&IO, 0, sizeof(IO));
    IO.w = 100; IO.h = 30; IO.tty = 1; IO.now = 123.5;
    memcpy(IO.key, "\033[<0;12;5M", 10); IO.key_n = 10;
    vapor_io_t io;
    memset(&io, 0, sizeof(io));
    io.struct_size = sizeof(vapor_io_t); io.abi_version = VAPOR_ABI_VERSION;
    io.write = &io_write; io.flush = &io_flush; io.read_key = &io_read_key;
    io.dimensions = &io_dimensions; io.is_tty = &io_is_tty; io.now = &io_now;
    io.user = &IO; io.destroy = &io_destroy;
    io.abi_version = 999;
    ck(A->io_install(&io) == VAPOR_ERR_BAD_VERSION, "io_install rejects bad version");
    io.abi_version = VAPOR_ABI_VERSION;
    io.struct_size = 1;
    ck(A->io_install(&io) == VAPOR_ERR_BAD_VERSION, "io_install rejects small struct_size");
    io.struct_size = sizeof(vapor_io_t);
    ck(A->io_install(&io) == VAPOR_OK && A->io_installed() == 1, "io_install");
    ck(A->io_install(NULL) == VAPOR_ERR_INVALID_ARG, "io_install null arg");
    ck(IO.tty == 1, "io state alive after install");

    /* ---- 宿主服务表 ---- */
    memset(&HS, 0, sizeof(HS));
    vapor_host_t h;
    memset(&h, 0, sizeof(h));
    h.struct_size = sizeof(vapor_host_t); h.abi_version = VAPOR_ABI_VERSION;
    h.call = &host_call; h.probe = &host_probe; h.user = &HS; h.destroy = &host_destroy;
    h.call = NULL;
    ck(A->host_install(&h) == VAPOR_ERR_INVALID_ARG, "host_install requires call");
    h.call = &host_call;
    h.abi_version = 999;
    ck(A->host_install(&h) == VAPOR_ERR_BAD_VERSION, "host_install rejects bad version");
    h.abi_version = VAPOR_ABI_VERSION;
    ck(A->host_install(&h) == VAPOR_OK && A->host_installed() == 1, "host_install");
    char gb[512];
    size_t gn = A->host_groups(gb, sizeof(gb));
    ck(gn <= sizeof(gb) && strstr(gb, "vfs") && strstr(gb, "pkg") &&
       strstr(gb, "mpx") == NULL, "host_groups respects probe");

    /* ---- 宿主服务接入模板表达式上下文 ---- */
    vapor_ctx_t* c = A->ctx_new_default();
    vapor_value_t* r = eval_str("vfs['read']('X')", c);
    char* rs = str_of(r);
    ck(rs && strcmp(rs, "HOST-VFS:X") == 0, "host service vfs.read in {{ }}");
    free(rs); A->value_release(r);
    r = eval_str("pkg['list']()", c);
    ck(r && A->value_type(r) == VAPOR_TYPE_LIST && A->value_len(r) == 1,
       "host service returns container");
    A->value_release(r);
    r = eval_str("vfs['exists']('/nothing')", c);
    ck(r && A->value_get_bool(r) == 0 && HS.calls >= 3,
       "NOT_FOUND falls back to neutral VFS");
    A->value_release(r);
    ck(HS.calls >= 3, "host.call invoked from expression ctx");
    A->ctx_free(c);

    /* ---- 数据面：JSON / 二进制 / BASE64 ---- */
    vapor_value_t* v = NULL;
    ck(A->value_from_json("{\"a\":1,\"b\":[\"x\",true,null]}", &v) == VAPOR_OK,
       "value_from_json");
    char jb[256];
    size_t jn = A->value_to_json(v, 0, jb, sizeof(jb));
    ck(jn <= sizeof(jb) && strcmp(jb, "{\"a\":1,\"b\":[\"x\",true,null]}") == 0,
       "value_to_json compact");
    char* want = repr_of(v);
    /* BASE64 只作用于字符串值，单独在下方做二进制安全测试 */
    static const int fmts[] = {VAPOR_DATA_JSON, VAPOR_DATA_CBOR, VAPOR_DATA_MSGPACK,
                               VAPOR_DATA_UBJSON, VAPOR_DATA_REPR};
    static const char* fnames[] = {"JSON", "CBOR", "MSGPACK", "UBJSON", "REPR"};
    for (size_t i = 0; i < sizeof(fmts)/sizeof(fmts[0]); ++i) {
        size_t n = 0;
        char* enc = encode_str(v, fmts[i], &n);
        char label[80];
        snprintf(label, sizeof(label), "value_encode %s", fnames[i]);
        ck(enc != NULL && n > 0, label);
        if (!enc) continue;
        vapor_value_t* back = NULL;
        vapor_status_t st = A->value_decode(fmts[i], enc, n, &back);
        if (fmts[i] == VAPOR_DATA_REPR) {
            ck(st == VAPOR_ERR_UNSUPPORTED, "value_decode REPR unsupported");
        } else {
            char* got = repr_of(back);
            snprintf(label, sizeof(label), "round-trip %s", fnames[i]);
            ck(st == VAPOR_OK && got && strcmp(got, want) == 0, label);
            free(got);
        }
        if (back) A->value_release(back);
        free(enc);
    }
    free(want);
    size_t need = 0;
    ck(A->value_encode(v, VAPOR_DATA_CBOR, NULL, 0, &need) == VAPOR_ERR_BUFFER_TOO_SMALL &&
       need > 0, "value_encode size query");
    char tiny[4];
    ck(A->value_encode(v, VAPOR_DATA_CBOR, tiny, sizeof(tiny), &need) == VAPOR_ERR_BUFFER_TOO_SMALL,
       "value_encode BUFFER_TOO_SMALL");
    ck(A->value_decode(99, "x", 1, &v) == VAPOR_ERR_UNSUPPORTED, "value_decode bad format");

    /* BASE64 二进制安全 */
    vapor_value_t* bin = A->value_strn("a\0b", 3);
    size_t bn = 0;
    char* b64 = encode_str(bin, VAPOR_DATA_BASE64, &bn);
    ck(b64 && bn == 4 && memcmp(b64, "YQBi", 4) == 0, "base64 binary-safe encode");
    vapor_value_t* unb = NULL;
    A->value_decode(VAPOR_DATA_BASE64, b64, bn, &unb);
    ck(unb && A->value_str_size(unb) == 3, "base64 decode restores NUL-containing str");
    free(b64); A->value_release(unb); A->value_release(bin); A->value_release(v);

    /* SHA-256 / .or 数据面闭环 */
    char sha[65];
    ck(A->sha256_hex("abc", 3, sha) == VAPOR_OK &&
       strcmp(sha, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0,
       "sha256_hex known vector");
    size_t bn2 = A->or_build("hello {{ n }}", NULL, 0);
    char* orsrc = (char*)malloc(bn2);
    A->or_build("hello {{ n }}", orsrc, bn2);
    size_t vn = A->or_verify(orsrc, strlen(orsrc), NULL, 0);
    char* vjson = (char*)malloc(vn);
    A->or_verify(orsrc, strlen(orsrc), vjson, vn);
    ck(strstr(vjson, "\"ok\":true") && strstr(vjson, "VAPOR-OR-JSON"),
       "or_build -> or_verify closed loop");
    vapor_value_t* vf = NULL;
    A->value_from_json(vjson, &vf);
    ck(vf && A->value_type(vf) == VAPOR_TYPE_DICT, "or_verify result is JSON object");
    A->value_release(vf);
    size_t badn = A->or_verify("not an or", 9, NULL, 0);
    char* badj = (char*)malloc(badn);
    A->or_verify("not an or", 9, badj, badn);
    ck(strstr(badj, "\"ok\":false") != NULL, "or_verify rejects garbage");
    free(badj); free(vjson); free(orsrc);

    /* ---- configure / get_json ---- */
    ck(A->configure("{\"R2_CFG\":{\"k\":7}}") == VAPOR_OK, "configure from C");
    size_t cfn = A->get_json("R2_CFG", NULL, 0);
    char* cfg = (char*)malloc(cfn);
    A->get_json("R2_CFG", cfg, cfn);
    ck(strcmp(cfg, "{\"k\":7}") == 0, "get_json reflects configure");
    free(cfg);
    ck(A->configure("[]") == VAPOR_ERR_INVALID_ARG, "configure rejects non-dict");
    vapor_ctx_t* c2 = A->ctx_new_default();
    r = eval_str("R2_CFG['k']", c2);
    ck(r && A->value_get_int(r) == 7, "configured value visible in expression ctx");
    A->value_release(r); A->ctx_free(c2);

    /* ---- 卸载与 destroy ---- */
    A->host_clear();
    ck(A->host_installed() == 0 && HS.destroyed == 1, "host_clear calls destroy");
    vapor_ctx_t* c3 = A->ctx_new_default();
    r = eval_str("vfs['read']('X')", c3);
    rs = str_of(r);
    ck(rs && strcmp(rs, "HOST-VFS:X") != 0, "after host_clear falls back to neutral VFS");
    free(rs); A->value_release(r); A->ctx_free(c3);
    A->io_clear();
    ck(A->io_installed() == 0 && IO.destroyed == 1, "io_clear calls destroy");

    printf(fails ? "R2 TESTS FAILED: %d\n" : "R2 ALL PASS (%d)\n", fails);
    return fails ? 1 : 0;
}
