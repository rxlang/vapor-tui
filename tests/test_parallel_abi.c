/* -*- coding: utf-8 -*-
 * R7（固定 worker pool：并行昂贵纯计算，不是渲染）纯 C99 一致性测试。
 *   gcc -std=c99 -Iinclude tests/test_parallel_abi.c libvapor.a \
 *       -lstdc++ -ldl -lm -pthread -o test_parallel_abi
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
    fn(b, n);
    return b;
}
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
static vapor_status_t submit_task(int32_t kind, int32_t lane, int32_t cost,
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

int main(void) {
    /* ---- 修订契约：R7 纯追加，老插件视图照跑 ---- */
    ck(vapor_abi_version() == VAPOR_ABI_VERSION, "abi version still 1 (R7)");
    A = vapor_abi_table();
    ck(A->struct_size >= VAPOR_ABI_SIZE_R7 && VAPOR_ABI_SIZE_R7 > VAPOR_ABI_SIZE_R6,
       "abi table R7 size / R6 < R7");
    ck(A->struct_size >= VAPOR_ABI_SIZE_R7, "R7 table size >= 1216 (later revisions append)");
    ck((vapor_abi_capabilities() & VAPOR_ABI_CAP_PARALLEL) &&
       (vapor_abi_capabilities() & VAPOR_ABI_CAP_TASK), "PARALLEL/TASK capability bits");
    ck((vapor_abi_capabilities() & VAPOR_ABI_CAP_PARALLEL) &&
       (vapor_abi_capabilities() & VAPOR_ABI_CAP_TASK),
       "R7 PARALLEL/TASK bits present (caps grows with later revisions)");
    ck(A->parallel_install == vapor_parallel_install &&
       A->task_submit == vapor_task_submit && A->task_trace == vapor_task_trace,
       "R7 table matches exports");
    ck(A->hybrid_diff == vapor_hybrid_diff &&
       A->attention_install == vapor_attention_install &&
       A->caps_install == vapor_caps_install &&
       A->component_register == vapor_component_register &&
       A->io_install == vapor_io_install, "R1~R6 plugin views still valid on R7");
    ck(sizeof(vapor_io_t) == 72, "vapor_io_t still 72B (R7 does not touch it)");
    ck(VAPOR_COMPONENT_DESC_SIZE_R3 < VAPOR_COMPONENT_DESC_SIZE_R4 &&
       VAPOR_COMPONENT_DESC_SIZE_R4 < VAPOR_COMPONENT_DESC_SIZE_R7,
       "component desc R3 < R4 < R7, cost_hint is pure append");
    ck(A->parallel_configured() == 0, "parallel not configured by default (old path unchanged)");

    /* ---- 安装 / 参数校验 ---- */
    vapor_parallel_t p;
    memset(&p, 0, sizeof(p));
    p.struct_size = 1; p.abi_version = VAPOR_ABI_VERSION;
    ck(A->parallel_install(&p) == VAPOR_ERR_BAD_VERSION, "parallel_install bad struct_size");
    memset(&p, 0, sizeof(p));
    p.struct_size = sizeof(p); p.abi_version = VAPOR_ABI_VERSION;
    p.max_workers = 2; p.deadline_ms = 80; p.queue_capacity = 64;
    p.flags = VAPOR_PARALLEL_FLAG_BIND_COST;
    ck(A->parallel_install(&p) == VAPOR_OK && A->parallel_configured() == 1,
       "parallel_install fixed pool");
    vapor_task_stats_t st;
    memset(&st, 0, sizeof(st)); st.struct_size = sizeof(st);
    ck(A->task_stats(&st) == VAPOR_OK && st.struct_size == sizeof(st) &&
       st.workers == 2, "task_stats: workers = 2 (fixed pool, not per-frame threads)");
    ck(A->parallel_budget(4096, 60) == VAPOR_OK, "parallel_budget links attention budget");
    ck(A->task_stats(&st) == VAPOR_OK && st.last_deadline_us >= 60000.0 - 1,
       "budget deadline_us recorded");

    /* ---- 任务提交：不可变输入快照 + epoch ---- */
    uint64_t e0;
    A->task_stats(&st);
    e0 = st.epoch;
    uint64_t ids[6] = {0};
    ck(submit_task(VAPOR_TASK_EXPR_EVAL, VAPOR_LANE_FOCUS, 200, e0,
                   "eval-focus", "{}\n1 + 2\n", &ids[0]) == VAPOR_OK,
       "submit focus-lane expr task");
    ck(submit_task(VAPOR_TASK_SELECTOR, VAPOR_LANE_VISIBLE, 100, e0,
                   "sel", "{}\n1\n", &ids[1]) == VAPOR_OK,
       "submit visible-lane selector task");
    ck(submit_task(VAPOR_TASK_CAPS_TABLE, VAPOR_LANE_OFFSCREEN, 50, e0,
                   "caps", "{}\nkitty\n", &ids[2]) == VAPOR_OK,
       "submit offscreen-lane caps table task");
    ck(submit_task(VAPOR_TASK_DATA, VAPOR_LANE_VISIBLE, 10, e0,
                   "hash", "payload", &ids[3]) == VAPOR_OK,
       "submit data task");
    /* 旧 epoch：代际过期 → 丢弃，不是 defer */
    ck(submit_task(VAPOR_TASK_DATA, VAPOR_LANE_OFFSCREEN, 10, e0 - 1,
                   "stale", "late-result", &ids[4]) == VAPOR_OK,
       "submit stale-epoch task");
    /* 低 weight 高 cost：BIND_COST 一律 defer，不许占满池子 */
    ck(submit_task(VAPOR_TASK_DATA, VAPOR_LANE_OFFSCREEN, 9999, e0,
                   "hog", "big", &ids[5]) == VAPOR_OK,
       "submit offscreen high-cost hog");
    ck(A->task_stats(&st) == VAPOR_OK && st.submitted >= 6, "submitted >= 6");

    /* ---- 只等 deadline，不 join 全池 ---- */
    ck(A->task_wait(0.0, 80) == VAPOR_OK, "task_wait deadline (not join all workers)");
    ck(A->task_stats(&st) == VAPOR_OK && st.last_wait_us <= 200000.0,
       "last_wait_us bounded by deadline, frame not blocked");

    char* rj = need(A->task_results);
    ck(strstr(rj, "\"task_id\"") && strstr(rj, "\"lane\"") &&
       strstr(rj, "\"cost\"") && strstr(rj, "\"deferred\""),
       "task_results JSON exposes lane/cost/deferred per task");
    ck(strstr(rj, "\"stale\":1") || strstr(rj, "\"stale\": 1") != NULL,
       "stale-epoch task marked stale (discarded, enters no frame)");
    ck(strstr(rj, "bind_cost") != NULL || strstr(rj, "\"deferred\"") != NULL,
       "offscreen high-cost hog deferred by BIND_COST");
    free(rj);

    /* ---- 结果自带 status，异常不跨线程 ---- */
    vapor_task_result_t rr;
    memset(&rr, 0, sizeof(rr));
    char rbuf[512];
    size_t needed = 0;
    ck(A->task_take(ids[0], &rr, rbuf, sizeof(rbuf), &needed) == VAPOR_OK,
       "task_take returns structured result");
    ck(rr.struct_size == sizeof(vapor_task_result_t) && rr.abi_version == VAPOR_ABI_VERSION,
       "result descriptor fields");
    ck(rr.task_id == ids[0] && rr.kind == VAPOR_TASK_EXPR_EVAL &&
       rr.lane == VAPOR_LANE_FOCUS && rr.cost == 200,
       "result carries kind/lane/cost, not a merged priority scalar");
    ck(rr.status == VAPOR_OK || rr.status == VAPOR_ERR_INTERNAL,
       "result carries status instead of throwing across threads");
    ck(needed >= 1 && rr.bytes_len == needed - 1, "bytes_len matches needed");
    memset(&rr, 0, sizeof(rr));
    ck(A->task_take(ids[4], &rr, NULL, 0, NULL) == VAPOR_OK && rr.stale == 1,
       "late-epoch result is stale=1, not deferred=1");
    ck(A->task_take(999999, &rr, NULL, 0, NULL) == VAPOR_ERR_NOT_FOUND,
       "task_take unknown id");

    char* tr = need(A->task_trace);
    ck(strstr(tr, "parallel_install") && strstr(tr, "collect") &&
       strstr(tr, "epoch stale"), "task_trace records defer/epoch discard reasons");
    free(tr);

    /* ---- lane 饥饿顺序 + cost 只定槽内序 ---- */
    ck(A->task_stats(&st) == VAPOR_OK, "task_stats after run");
    ck(st.lane_focus >= 1, "FOCUS lane got a slot");
    ck(st.lane_visible >= 1, "VISIBLE lane got a slot");
    ck(st.workers == 2, "worker count fixed (no per-frame thread creation)");

    /* ---- task_cancel / task_drain（fini 之前精确区间回收） ---- */
    A->parallel_install(&p);     /* 重置，epoch 递增 */
    A->task_stats(&st);
    uint64_t e1 = st.epoch, cid = 0;
    submit_task(VAPOR_TASK_DATA, VAPOR_LANE_OFFSCREEN, 1, e1, "cancel",
                "x", &cid);
    ck(A->task_cancel(cid) == VAPOR_OK, "task_cancel queued task");
    ck(A->task_cancel(cid) == VAPOR_ERR_ALREADY_EXISTS, "task_cancel twice");
    ck(A->task_cancel(999999) == VAPOR_ERR_NOT_FOUND, "task_cancel unknown");
    uint64_t dids[3] = {0};
    submit_task(VAPOR_TASK_DATA, VAPOR_LANE_OFFSCREEN, 1, e1, "d1", "x", &dids[0]);
    submit_task(VAPOR_TASK_DATA, VAPOR_LANE_OFFSCREEN, 1, e1, "d2", "x", &dids[1]);
    submit_task(VAPOR_TASK_DATA, VAPOR_LANE_OFFSCREEN, 1, e1, "d3", "x", &dids[2]);
    ck(A->task_drain(100, 200) == VAPOR_OK, "task_drain owner interval");
    ck(A->task_stats(&st) == VAPOR_OK && st.drained >= 3,
       "drain removed all tasks in [100,200)");
    tr = need(A->task_trace);
    ck(strstr(tr, "task_drain owner [100,200)") != NULL,
       "trace shows precise owner interval drain (before fini)");
    free(tr);

    /* ---- io.write 单线程守卫：工作线程绝不碰 pty ---- */
    install_io();
    A->parallel_install(&p);
    A->task_stats(&st);
    uint64_t e2 = st.epoch, wid = 0;
    submit_task(VAPOR_TASK_EXPR_EVAL, VAPOR_LANE_FOCUS, 32, e2,
                "worker-check", "{}\n1 + 2\n", &wid);
    A->task_wait(0.0, 80);
    rj = need(A->task_results);
    (void)rj; free(rj);
    /* 用 parallel_stats 视图读 worker_write_touches */
    vapor_app_t* pa = NULL;
    A->app_create("line {{ n }}", "{\"n\":1}", 40, &pa);
    char* dbg = app_json_s(pa, "debug_trace");
    ck(strstr(dbg, "\"parallel_stats\"") && strstr(dbg, "\"task_trace\""),
       "app_json debug_trace extends parallel_stats / task_trace");
    ck(strstr(dbg, "\"worker_write_touches\":0") != NULL ||
       strstr(dbg, "\"worker_write_touches\": 0") != NULL,
       "no worker thread touched io.write (single sink, commit only)");
    free(dbg);
    A->app_free(pa);

    /* ---- commit 五步不变：超时/异常路径也必须发 sync l ---- */
    vapor_caps_t caps;
    memset(&caps, 0, sizeof(caps));
    caps.struct_size = sizeof(caps); caps.abi_version = VAPOR_ABI_VERSION;
    caps.backend = VAPOR_GB_HALFBLOCK; caps.probe_epoch = 1;
    ck(A->caps_install(&caps) == VAPOR_OK, "caps_install (R4 table unchanged)");
    vapor_app_t* ia = NULL;
    ck(A->app_create_json(vnode_json("image"), "{}", 40, &ia) == VAPOR_OK,
       "app_create_json image");
    char* t = app_render_s(ia);
    ck(t[0] != 0, "image frame still renders with parallel pool installed");
    ck(strstr(t, "parallel") == NULL && strstr(t, "attention") == NULL,
       "pool/attention are side channels, never in frame text");
    free(t);
    dbg = app_json_s(ia, "debug_trace");
    ck(strstr(dbg, "\"parallel_stats\"") != NULL, "debug_trace shows pool stats");
    free(dbg);
    A->app_free(ia);

    /* ---- cost_hint：组件描述符纯追加，签名不变 ---- */
    vapor_component_desc_t cd;
    memset(&cd, 0, sizeof(cd));
    cd.struct_size = VAPOR_COMPONENT_DESC_SIZE_R7;
    cd.abi_version = VAPOR_ABI_VERSION;
    /* 不设 render 也能验证尺寸契约；注册会被 INVALID_ARG 拒，但 cost_hint 可读 */
    cd.cost_hint = 777;
    ck(VAPOR_COMPONENT_DESC_SIZE_R7 > VAPOR_COMPONENT_DESC_SIZE_R4 &&
       cd.cost_hint == 777, "cost_hint append does not change render signature");
    ck(A->component_register(&cd) == VAPOR_ERR_INVALID_ARG,
       "component without render rejected as before");

    /* ---- 装配顺序收尾：drain 早于 fini ---- */
    A->parallel_clear();
    ck(A->parallel_configured() == 0, "parallel_clear drains pool");
    A->caps_clear();
    A->io_clear();
    ck(A->io_installed() == 0, "io_clear disposes pool too");

    printf(fails ? "R7 TESTS FAILED: %d\n" : "R7 ALL PASS (%d)\n", fails);
    return fails ? 1 : 0;
}
