/* -*- coding: utf-8 -*-
 * R8（边界补齐）纯 C99 一致性测试。
 *   gcc -std=c99 -Iinclude tests/test_boundary_abi.c libvapor.a \
 *       -lstdc++ -ldl -lm -pthread -o test_boundary_abi
 * 只 #include "vapor/expr_abi.h"，不引用任何 C++ 类型。
 *
 * 覆盖：epoch 同步 bump / budget_bytes 逐条截断 place / HOST_CALL 真接入 /
 *       工作线程写状态 API 不再静默丢失 / 未知 kind 不再返回占位 JSON。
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
static int HOST_CALLED = 0;
static size_t STATE_WRITE_RC = 999;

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
static const char* vnode_json(const char* tag) {
    static char buf[512];
    snprintf(buf, sizeof(buf),
        "{\"__vnode__\":true,\"tag\":\"%s\",\"props\":{},"
        "\"children\":[],\"text\":\"\",\"on\":{},\"key\":null}", tag);
    return buf;
}
static vapor_status_t submit(int32_t kind, int32_t lane, int32_t cost,
                             uint64_t epoch, const char* key,
                             const char* input, uint64_t* out) {
    vapor_task_desc_t d;
    memset(&d, 0, sizeof(d));
    d.struct_size = sizeof(d); d.abi_version = VAPOR_ABI_VERSION;
    d.kind = kind; d.lane = lane; d.cost = cost; d.epoch = epoch;
    snprintf(d.key, sizeof(d.key), "%s", key);
    d.input = input; d.input_len = input ? strlen(input) : 0;
    d.owner_begin = 100; d.owner_end = 200;
    return A->task_submit(&d, out);
}
static void parallel_cfg(int workers, uint32_t deadline, uint64_t budget_bytes,
                         int32_t flags) {
    vapor_parallel_t p;
    memset(&p, 0, sizeof(p));
    p.struct_size = sizeof(p); p.abi_version = VAPOR_ABI_VERSION;
    p.max_workers = workers; p.deadline_ms = deadline;
    p.queue_capacity = 64; p.budget_bytes = budget_bytes; p.flags = flags;
    A->parallel_install(&p);
}
static void caps_cfg(int backend) {
    vapor_caps_t c;
    memset(&c, 0, sizeof(c));
    c.struct_size = sizeof(c); c.abi_version = VAPOR_ABI_VERSION;
    c.backend = backend; c.probe_epoch = 1; c.sync_output = 1;
    A->caps_install(&c);
}
static uint64_t epoch_now(void) {
    vapor_task_stats_t st;
    memset(&st, 0, sizeof(st)); st.struct_size = sizeof(st);
    A->task_stats(&st); return st.epoch;
}

/* ---- HOST_CALL 真接入：回调在 worker 线程执行 ---- */
static vapor_status_t VAPOR_CALL host_call(void* user, const char* group,
        const char* method, const vapor_value_t* const* args, size_t argc,
        vapor_value_t** out) {
    (void)user; (void)args; (void)argc;
    ++HOST_CALLED;
    /* 红线验证：回调里调写状态 API 应被明确拒绝（不再静默不生效） */
    STATE_WRITE_RC = A->app_set(NULL, "n", NULL, NULL, 0);
    if (strcmp(group, "vfs") == 0 && strcmp(method, "read") == 0) {
        *out = vapor_value_str("host-payload");
        return VAPOR_OK;
    }
    return VAPOR_ERR_NOT_FOUND;
}
static void install_host(void) {
    vapor_host_t h;
    memset(&h, 0, sizeof(h));
    h.struct_size = sizeof(h); h.abi_version = VAPOR_ABI_VERSION;
    h.call = &host_call; h.user = NULL;
    A->host_install(&h);
}

/* ---- 组件 render 回调里声明图形 intent（用于 budget 截断实证） ---- */
static vapor_status_t VAPOR_CALL comp_render(void* user,
        vapor_component_ctx_t* ctx, vapor_value_t** out) {
    (void)user;
    vapor_graphic_intent_t it;
    memset(&it, 0, sizeof(it));
    it.struct_size = sizeof(it); it.abi_version = VAPOR_ABI_VERSION;
    it.id = 4242; it.row = 3; it.col = 5; it.w = 4; it.h = 2;
    it.source = "rgba-payload-0123456789";
    it.source_kind = 1; it.format = 3;
    A->ctx_graphic_place(ctx, &it);
    *out = vapor_value_str("bd-line");
    return VAPOR_OK;
}
static void install_component(void) {
    vapor_component_desc_t d;
    memset(&d, 0, sizeof(d));
    d.struct_size = VAPOR_COMPONENT_DESC_SIZE_R7;
    d.abi_version = VAPOR_ABI_VERSION;
    d.name = "bd_tag"; d.render = &comp_render; d.cost_hint = 8;
    A->component_register(&d);
}

int main(void) {
    /* ---- 1. 修订契约：R8 纯函数指针追加，所有描述符尺寸不变 ---- */
    ck(vapor_abi_version() == VAPOR_ABI_VERSION, "abi version still 1 (R8)");
    A = vapor_abi_table();
    ck(A->struct_size >= VAPOR_ABI_SIZE_R8 && VAPOR_ABI_SIZE_R8 == 1264u &&
       VAPOR_ABI_SIZE_R7 == 1216u, "R8 table = 1264, R7 = 1216");
    ck((vapor_abi_capabilities() & VAPOR_ABI_CAP_REPLAY) != 0,
       "R8 REPLAY bit present (caps grows with later revisions)");
    ck(A->parallel_epoch_bump == vapor_parallel_epoch_bump &&
       A->parallel_budget_deferred == vapor_parallel_budget_deferred &&
       A->parallel_host_calls == vapor_parallel_host_calls,
       "R8 table matches exports");
    ck(A->task_trace == vapor_task_trace && A->attention_install == vapor_attention_install &&
       A->hybrid_diff == vapor_hybrid_diff && A->caps_install == vapor_caps_install,
       "R1~R7 plugin views still valid on R8");
    ck(sizeof(vapor_io_t) == 72 && sizeof(vapor_task_stats_t) == 96 &&
       VAPOR_COMPONENT_DESC_SIZE_R7 == 64 && VAPOR_COMPONENT_DESC_SIZE_R4 == 56,
       "R8 changes no existing descriptor sizes (pure pointer append)");

    /* ---- 2. epoch 同步 bump：显式 + 换宿主/能力面 ---- */
    parallel_cfg(2, 60, 0, 0);
    uint64_t e0 = epoch_now();
    ck(A->parallel_epoch() == e0, "parallel_epoch readable");
    ck(A->parallel_epoch_bump() == VAPOR_OK && A->parallel_epoch() == e0 + 1,
       "explicit parallel_epoch_bump advances epoch");
    ck(A->parallel_epoch_bumps() >= 2, "epoch_bumps counter observable");
    uint64_t e1 = A->parallel_epoch();
    install_io();
    ck(A->parallel_epoch() > e1, "io_install bumps epoch (换 IO 宿主)");
    e1 = A->parallel_epoch();
    install_host();
    ck(A->parallel_epoch() > e1, "host_install bumps epoch (换 host 服务表)");
    e1 = A->parallel_epoch();
    caps_cfg(VAPOR_GB_HALFBLOCK);
    ck(A->parallel_epoch() > e1, "caps_install bumps epoch (换 backend/tmux)");
    e1 = A->parallel_epoch();
    vapor_caps_t co;
    memset(&co, 0, sizeof(co));
    A->caps_detect(&co);
    ck(A->parallel_epoch() > e1, "caps_detect bumps epoch (probe_epoch 递增)");
    e1 = A->parallel_epoch();
    A->caps_clear();
    ck(A->parallel_epoch() > e1, "caps_clear bumps epoch");
    char* tr = need(A->task_trace);
    ck(strstr(tr, "epoch_bump") != NULL, "task_trace records epoch bumps");
    free(tr);

    /* ---- 3. HOST_CALL 真接入 + 写状态 API 不再静默 ---- */
    install_host();
    parallel_cfg(2, 200, 0, 0);
    uint64_t ep = epoch_now(), tid = 0;
    const char* hin = "VAPOR8/HOST\nvfs\nread\n[]\n";
    ck(submit(VAPOR_TASK_HOST_CALL, VAPOR_LANE_VISIBLE, 100, ep,
              "host", hin, &tid) == VAPOR_OK, "submit HOST_CALL task");
    A->task_wait(0.0, 200);
    vapor_task_result_t rr;
    char rb[512];
    size_t nd = 0;
    memset(&rr, 0, sizeof(rr));
    ck(A->task_take(tid, &rr, rb, sizeof(rb), &nd) == VAPOR_OK, "take HOST_CALL result");
    ck(HOST_CALLED == 1, "host.call really invoked from worker thread");
    ck(A->parallel_host_calls() == 1, "parallel_host_calls counter");
    ck(strstr(rb, "host-payload") != NULL && rr.status == VAPOR_OK,
       "HOST_CALL returns real host.call payload (not placeholder JSON)");
    ck(rr.status != VAPOR_ERR_UNSUPPORTED, "HOST_CALL is a supported kind on R8");
    ck(STATE_WRITE_RC == 1, "write-state API inside worker callback explicitly rejected");
    ck(A->parallel_state_write_touches() == 1, "state_write_touches counter = 1");
    tr = need(A->task_trace);
    ck(strstr(tr, "state_write_defer api=vapor_app_set") != NULL,
       "trace shows write-state defer reason (no silent loss)");
    free(tr);
    /* 未提供的 group → fallback（引擎回落中性默认） */
    uint64_t tid2 = 0;
    const char* hin2 = "VAPOR8/HOST\nnope\nread\n[]\n";
    submit(VAPOR_TASK_HOST_CALL, VAPOR_LANE_OFFSCREEN, 10, ep, "host2", hin2, &tid2);
    A->task_wait(0.0, 200);
    memset(&rr, 0, sizeof(rr));
    A->task_take(tid2, &rr, rb, sizeof(rb), &nd);
    ck(strstr(rb, "fallback:nope.read") != NULL, "unserved group yields explicit fallback marker");

    /* ---- 4. 数据面不再占位：VAPOR8/DATA 三种 op ---- */
    parallel_cfg(2, 200, 0, 0);
    ep = epoch_now();
    uint64_t d1 = 0, d2 = 0, d3 = 0, du = 0;
    submit(VAPOR_TASK_DATA, VAPOR_LANE_VISIBLE, 10, ep, "sha",
           "VAPOR8/DATA\nsha256\nabc", &d1);
    submit(VAPOR_TASK_DATA, VAPOR_LANE_VISIBLE, 10, ep, "json",
           "VAPOR8/DATA\njson_round\n{\"a\":1}", &d2);
    submit(VAPOR_TASK_DATA, VAPOR_LANE_VISIBLE, 10, ep, "unsupportedop",
           "VAPOR8/DATA\nnope\nx", &d3);
    submit(9999, VAPOR_LANE_OFFSCREEN, 10, ep, "weird",
           "{}\nanything\n", &du);
    A->task_wait(0.0, 200);
    memset(&rr, 0, sizeof(rr));
    A->task_take(d1, &rr, rb, sizeof(rb), &nd);
    ck(strlen(rb) == 64 && rr.status == VAPOR_OK, "DATA sha256 returns 64-hex digest");
    A->task_take(d2, &rr, rb, sizeof(rb), &nd);
    ck(strstr(rb, "\"a\"") != NULL, "DATA json_round really does json_ir round-trip");
    A->task_take(d3, &rr, rb, sizeof(rb), &nd);
    ck(rr.status == VAPOR_ERR_UNSUPPORTED, "unsupported data op -> UNSUPPORTED status");
    A->task_take(du, &rr, rb, sizeof(rb), &nd);
    ck(rr.status == VAPOR_ERR_UNSUPPORTED && strstr(rr.error, "unsupported:task kind") != NULL,
       "unknown kind no longer returns placeholder JSON");

    /* ---- 5. budget_bytes 逐条截断 place 序列 ---- */
    install_component();
    caps_cfg(VAPOR_GB_KITTY_GRAPHICS);   /* 产生可观测的 a=T / a=p 编码字节 */
    parallel_cfg(2, 200, 8, 0);         /* 预算 8B：任何 place 都放不下 */
    io_reset();
    vapor_app_t* ga = NULL;
    ck(A->app_create_json(vnode_json("bd_tag"), "{}", 40, &ga) == VAPOR_OK,
       "app_create_json bd_tag");
    char* t = app_render_s(ga);
    ck(strcmp(t, "bd-line") == 0, "frame text unchanged by budget cap");
    free(t);
    ck(A->parallel_budget_deferred() >= 1, "budget_bytes deferred at least one place");
    ck(strstr(IO.out, "a=T,") == NULL, "no place payload emitted beyond budget_bytes");
    ck(strstr(IO.out, "\033[?2026h") && strstr(IO.out, "\033[?2026l"),
       "commit still emits sync h ... l on budget-defer path");
    char* dbg = app_json_s(ga, "debug_trace");
    ck(strstr(dbg, "\"budget_deferred\"") && strstr(dbg, "\"place_budget\":8"),
       "debug_trace parallel_stats exposes budget_deferred / place_budget");
    free(dbg);
    A->app_free(ga);

    /* 预算放宽：place 应重新发出 */
    io_reset();
    parallel_cfg(2, 200, 65536, 0);
    caps_cfg(VAPOR_GB_KITTY_GRAPHICS);
    ck(A->app_create_json(vnode_json("bd_tag"), "{}", 40, &ga) == VAPOR_OK,
       "app_create_json bd_tag (wide budget)");
    t = app_render_s(ga); free(t);
    ck(strstr(IO.out, "a=T,") != NULL, "wide budget lets place payload through");
    A->app_free(ga);

    /* ---- 6. 装配顺序清理 ---- */
    A->parallel_clear();
    ck(A->parallel_configured() == 0, "parallel_clear drains pool");
    A->caps_clear();
    A->io_clear();
    ck(A->io_installed() == 0, "io_clear disposes pool too");

    printf(fails ? "R8 TESTS FAILED: %d\n" : "R8 ALL PASS (%d)\n", fails);
    return fails ? 1 : 0;
}
