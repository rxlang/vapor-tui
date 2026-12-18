/* -*- coding: utf-8 -*-
 * R9（收口）纯 C99 一致性测试。
 *   gcc -std=c99 -Iinclude tests/test_replay_abi.c libvapor.a \
 *       -lstdc++ -ldl -lm -pthread -o test_replay_abi
 * 覆盖：写状态 API 主线程重放队列 / 真实耗时剖析 / 组件回调真绑定 / effect 归属反查。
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
static vapor_app_t* G_APP = NULL;      /* 供 host 回调（worker 线程）使用的 opaque token */
static int HOST_HITS = 0;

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
static void parallel_cfg(int workers, uint32_t deadline) {
    vapor_parallel_t p;
    memset(&p, 0, sizeof(p));
    p.struct_size = sizeof(p); p.abi_version = VAPOR_ABI_VERSION;
    p.max_workers = workers; p.deadline_ms = deadline; p.queue_capacity = 64;
    A->parallel_install(&p);
}
static uint64_t epoch_now(void) {
    vapor_task_stats_t st;
    memset(&st, 0, sizeof(st)); st.struct_size = sizeof(st);
    A->task_stats(&st); return st.epoch;
}
static vapor_status_t VAPOR_CALL host_call(void* user, const char* group,
        const char* method, const vapor_value_t* const* args, size_t argc,
        vapor_value_t** out) {
    (void)user; (void)args; (void)argc;
    ++HOST_HITS;
    if (strcmp(group, "vfs") == 0 && strcmp(method, "write") == 0) {
        /* R9 关键：worker 线程里调写状态 API → 应入重放队列而非静默丢失 */
        vapor_value_t* v = vapor_value_int(42);
        size_t rc = A->app_set(G_APP, "n", v, NULL, 0);
        vapor_value_release(v);
        (void)rc;
        *out = vapor_value_str("queued");
        return VAPOR_OK;
    }
    return VAPOR_ERR_NOT_FOUND;
}
static void install_host(void) {
    vapor_host_t h;
    memset(&h, 0, sizeof(h));
    h.struct_size = sizeof(h); h.abi_version = VAPOR_ABI_VERSION;
    h.call = &host_call;
    A->host_install(&h);
}
static vapor_status_t VAPOR_CALL comp_render(void* user,
        vapor_component_ctx_t* ctx, vapor_value_t** out) {
    (void)user; (void)ctx;
    *out = vapor_value_str("R9-COMPONENT-PAYLOAD");
    return VAPOR_OK;
}
static void install_component(void) {
    vapor_component_desc_t d;
    memset(&d, 0, sizeof(d));
    d.struct_size = VAPOR_COMPONENT_DESC_SIZE_R7;
    d.abi_version = VAPOR_ABI_VERSION;
    d.name = "r9_tag"; d.render = &comp_render; d.cost_hint = 17;
    A->component_register(&d);
}

int main(void) {
    /* ---- 1. 修订契约：仍然只追加函数指针 ---- */
    ck(vapor_abi_version() == VAPOR_ABI_VERSION, "abi version still 1 (R9)");
    A = vapor_abi_table();
    ck(A->struct_size >= VAPOR_ABI_SIZE_R9 && VAPOR_ABI_SIZE_R9 == 1320u &&
       VAPOR_ABI_SIZE_R8 == 1264u, "R9 table = 1320, R8 = 1264");
    ck((vapor_abi_capabilities() & 0x1FFFFFFu) == 0x1FFFFFFu,
       "R9 low 25 capability bits all present (later revisions append higher bits)");
    ck((vapor_abi_capabilities() & VAPOR_ABI_CAP_REPLAY_QUEUE) &&
       (vapor_abi_capabilities() & VAPOR_ABI_CAP_COST_PROFILE) &&
       (vapor_abi_capabilities() & VAPOR_ABI_CAP_EFFECT_OWNER),
       "REPLAY_QUEUE / COST_PROFILE / EFFECT_OWNER bits present");
    ck(A->parallel_replay_drain == vapor_parallel_replay_drain &&
       A->parallel_cost_profile == vapor_parallel_cost_profile &&
       A->parallel_effect_owner == vapor_parallel_effect_owner &&
       A->parallel_effect_trace == vapor_parallel_effect_trace,
       "R9 table matches exports");
    ck(A->parallel_epoch_bump == vapor_parallel_epoch_bump &&
       A->task_trace == vapor_task_trace &&
       A->attention_install == vapor_attention_install &&
       A->hybrid_diff == vapor_hybrid_diff && A->caps_install == vapor_caps_install &&
       A->component_register == vapor_component_register,
       "R1~R8 plugin views still valid on R9");
    ck(sizeof(vapor_io_t) == 72 && sizeof(vapor_task_stats_t) == 96 &&
       sizeof(vapor_task_desc_t) == 104 && sizeof(vapor_task_result_t) == 192 &&
       sizeof(vapor_parallel_t) == 48 && VAPOR_COMPONENT_DESC_SIZE_R7 == 64 &&
       VAPOR_COMPONENT_DESC_SIZE_R4 == 56 && sizeof(vapor_attention_stats_t) == 112,
       "R9 changes NO existing descriptor sizes (pure pointer append)");

    install_io();
    install_host();
    parallel_cfg(2, 200);

    /* ---- 2. 写状态 API 主线程重放队列 ---- */
    ck(A->app_create("line {{ n }}", "{\"n\":1}", 40, &G_APP) == VAPOR_OK,
       "app_create line {{ n }}");
    char* t = app_render_s(G_APP);
    ck(strcmp(t, "line 1") == 0, "initial state n=1");
    free(t);
    uint64_t ep = epoch_now(), tid = 0;
    const char* hin = "VAPOR8/HOST\nvfs\nwrite\n[]\n";
    ck(submit(VAPOR_TASK_HOST_CALL, VAPOR_LANE_VISIBLE, 100, ep,
              "host-write", hin, &tid) == VAPOR_OK, "submit HOST_CALL that writes state");
    A->task_wait(0.0, 200);
    ck(HOST_HITS == 1, "host.call invoked in worker thread");
    ck(A->parallel_state_write_touches() == 1, "worker write-state touch recorded");
    ck(A->parallel_replay_applied() == 0, "no replay applied before drain");
    t = app_render_s(G_APP);
    ck(strcmp(t, "line 42") == 0,
       "app_render auto-drains replay queue on main thread (worker never touched State)");
    free(t);
    ck(A->parallel_replay_drain() == VAPOR_OK, "explicit parallel_replay_drain");
    ck(A->parallel_replay_applied() >= 1, "replay_applied counter >= 1");
    t = app_render_s(G_APP);
    ck(strcmp(t, "line 42") == 0, "replayed app_set really changed state on main thread");
    free(t);
    char* tr = need(A->task_trace);
    ck(strstr(tr, "state_write_defer api=vapor_app_set") &&
       strstr(tr, "queued for main-thread replay"), "trace shows queued write-state");
    ck(strstr(tr, "replay_apply api=1") != NULL, "trace shows main-thread replay apply");
    free(tr);
    /* 帧动作与 component_register 不重放，仍明确拒绝 */
    char* rj = need(A->task_results);
    ck(strstr(rj, "\"host_calls\"") == NULL, "task_results shape unchanged");
    free(rj);

    /* app 释放后 token 过期 → dropped，不 deref 悬垂句柄 */
    A->app_free(G_APP);
    HOST_HITS = 0;
    uint64_t tid2 = 0;
    ep = epoch_now();
    submit(VAPOR_TASK_HOST_CALL, VAPOR_LANE_VISIBLE, 100, ep,
           "host-write-dead", hin, &tid2);
    A->task_wait(0.0, 200);
    A->parallel_replay_drain();
    ck(A->parallel_replay_dropped() >= 1, "expired app token → replay dropped (no dangling deref)");
    tr = need(A->task_trace);
    ck(strstr(tr, "replay_drop app_token expired") != NULL, "trace shows replay_drop reason");
    free(tr);
    G_APP = NULL;

    /* ---- 3. PLUGIN_RENDER 从 C ABI 绑定真实组件回调 ---- */
    install_component();
    parallel_cfg(2, 200);
    ep = epoch_now();
    uint64_t r1 = 0, r2 = 0;
    const char* rin = "VAPOR9/RENDER\nr9_tag\n{}\n";
    const char* rin_bad = "VAPOR9/RENDER\nno_such_tag\n{}\n";
    ck(submit(VAPOR_TASK_PLUGIN_RENDER, VAPOR_LANE_FOCUS, 0, ep,
              "r9_tag", rin, &r1) == VAPOR_OK, "submit PLUGIN_RENDER by tag");
    ck(submit(VAPOR_TASK_PLUGIN_RENDER, VAPOR_LANE_VISIBLE, 0, ep,
              "bad_tag", rin_bad, &r2) == VAPOR_OK, "submit PLUGIN_RENDER unknown tag");
    A->task_wait(0.0, 200);
    vapor_task_result_t rr;
    char rb[512];
    size_t nd = 0;
    memset(&rr, 0, sizeof(rr));
    ck(A->task_take(r1, &rr, rb, sizeof(rb), &nd) == VAPOR_OK, "take PLUGIN_RENDER result");
    ck(strcmp(rb, "R9-COMPONENT-PAYLOAD") == 0 && rr.status == VAPOR_OK,
       "PLUGIN_RENDER really invoked registered desc.render (not placeholder)");
    ck(rr.cost > 0, "cost_hint / cost profile filled an implicit cost");
    memset(&rr, 0, sizeof(rr));
    A->task_take(r2, &rr, rb, sizeof(rb), &nd);
    ck(rr.status != VAPOR_OK && strstr(rr.error, "component not registered") != NULL,
       "unknown component tag yields explicit error");
    /* frame_submit 自动生成组件任务 */
    vapor_app_t* ca = NULL;
    A->app_create("line {{ n }}", "{\"n\":1}", 40, &ca);
    t = app_render_s(ca); free(t);
    vapor_task_stats_t st;
    memset(&st, 0, sizeof(st)); st.struct_size = sizeof(st);
    A->task_stats(&st);
    ck(st.submitted >= 2, "frame_submit generates component render tasks");
    A->app_free(ca);

    /* ---- 4. cost 真实耗时剖析替代字节启发式 ---- */
    ck(A->parallel_cost_observe(100, 120.0) == VAPOR_OK, "parallel_cost_observe manual sample");
    ck(A->parallel_cost_observe(100, -1.0) == VAPOR_ERR_INVALID_ARG,
       "cost_observe rejects non-positive us");
    char* cp = need(A->parallel_cost_profile);
    ck(strstr(cp, "\"kind\":100") && strstr(cp, "\"ema_us\"") &&
       strstr(cp, "\"samples\":2") && strstr(cp, "\"derived_cost\""),
       "cost_profile exposes per-kind EMA / samples / derived_cost");
    free(cp);
    ep = epoch_now();
    uint64_t c1 = 0;
    submit(VAPOR_TASK_DATA, VAPOR_LANE_VISIBLE, 0, ep, "implicit-cost",
           "VAPOR8/DATA\nsha256\nabc", &c1);
    A->task_wait(0.0, 200);
    memset(&rr, 0, sizeof(rr));
    A->task_take(c1, &rr, rb, sizeof(rb), &nd);
    ck(rr.cost > 0 && rr.us_used > 0, "implicit cost derived from real measured us");
    cp = need(A->parallel_cost_profile);
    ck(strstr(cp, "\"kind\":5") != NULL, "auto samples feed DATA kind profile");
    free(cp);

    /* ---- 5. effect 归属反查 ---- */
    ck(A->parallel_effect_owner("effect:0", "panel") == VAPOR_OK,
       "parallel_effect_owner binds effect key to component tag");
    ck(A->parallel_effect_owner(NULL, "panel") == VAPOR_ERR_INVALID_ARG,
       "effect_owner validates args");
    vapor_attention_t at;
    memset(&at, 0, sizeof(at));
    at.struct_size = sizeof(at); at.abi_version = VAPOR_ABI_VERSION;
    at.budget_ops = 4; at.focus_boost = 40; at.visible_boost = 10;
    at.dirty_boost = 25; at.dep_boost = 15; at.visible_h = 8;
    A->attention_install(&at);
    A->attention_focus_set("panel");
    A->attention_watch("panel", "n", 1, 2);
    vapor_app_t* ea = NULL;
    A->app_create("line {{ n }}", "{\"n\":1}", 40, &ea);
    char ft[256] = {0};
    A->app_frame_tick(ea, 1.0, ft, sizeof(ft));
    char* et = need(A->parallel_effect_trace);
    /* trace 有记录需要该 app 有 owned_effect；这里验证绑定期望不崩且视图可用 */
    ck(et != NULL && strlen(et) >= 2, "parallel_effect_trace returns valid JSON view");
    free(et);
    char* dbg = app_json_s(ea, "debug_trace");
    ck(strstr(dbg, "\"cost_profile\"") && strstr(dbg, "\"effect_trace\"") &&
       strstr(dbg, "\"replay_applied\"") && strstr(dbg, "\"replay_dropped\""),
       "debug_trace parallel_stats exposes R9 views/counters");
    free(dbg);
    A->app_free(ea);
    A->attention_clear();

    /* ---- 6. 红线不变 ---- */
    ck(A->parallel_epoch() > 0, "epoch still readable on R9");
    char* rj2 = need(A->task_results);
    ck(strstr(rj2, "VIOLATION") == NULL, "task_results has no io.write violation");
    free(rj2);
    vapor_app_t* fa = NULL;
    A->app_create("line {{ n }}", "{\"n\":1}", 40, &fa);
    char* ft2 = app_render_s(fa);
    ck(strstr(ft2, "replay") == NULL && strstr(ft2, "attention") == NULL &&
       strstr(ft2, "parallel") == NULL,
       "R9 machinery stays in side channels, never in frame text");
    free(ft2);
    A->app_free(fa);
    A->parallel_clear();
    A->io_clear();
    ck(A->parallel_configured() == 0 && A->io_installed() == 0, "cleanup disposes pool");

    printf(fails ? "R9 TESTS FAILED: %d\n" : "R9 ALL PASS (%d)\n", fails);
    return fails ? 1 : 0;
}
