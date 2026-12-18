/* -*- coding: utf-8 -*-
 * R7 演示：装配顺序 io_install → caps_install → parallel_install →
 *          host_install → component_register → app_create* → 渲染循环 → 清理
 *
 *   gcc -std=c99 -Iinclude examples/parallel_host.c libvapor.a \
 *       -lstdc++ -ldl -lm -pthread -o parallel_host && ./parallel_host
 *
 * 并行的是「产出副作用之前的昂贵纯计算」，不是渲染本身：
 * exec_ops / join_lines / merge_window / tty_out / commit 五步永远单线程串行。
 */
#include "vapor/expr_abi.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
static char* need(size_t (*fn)(char*, size_t)) {
    size_t n = fn(NULL, 0);
    char* b = (char*)malloc(n ? n : 1);
    fn(b, n); return b;
}
static void print_stats(const char* label) {
    vapor_task_stats_t st;
    A->task_stats(&st);
    printf("%-18s workers=%d queued=%d running=%d done=%d defer=%d stale=%d cancel=%d\n"
           "                   lanes: focus=%d visible=%d offscreen=%d | submitted=%llu drained=%llu\n"
           "                   wait=%.0fus deadline=%.0fus bytes=%zu epoch=%llu\n",
           label, st.workers, st.queued, st.running, st.done, st.deferred,
           st.stale, st.cancelled, st.lane_focus, st.lane_visible, st.lane_offscreen,
           (unsigned long long)st.submitted, (unsigned long long)st.drained,
           st.last_wait_us, st.last_deadline_us, st.bytes_produced,
           (unsigned long long)st.epoch);
}
static vapor_status_t submit(int32_t kind, int32_t lane, int32_t cost,
                             uint64_t epoch, const char* key, const char* in,
                             uint64_t* out) {
    vapor_task_desc_t d;
    memset(&d, 0, sizeof(d));
    d.struct_size = sizeof(d); d.abi_version = VAPOR_ABI_VERSION;
    d.kind = kind; d.lane = lane; d.cost = cost; d.epoch = epoch;
    snprintf(d.key, sizeof(d.key), "%s", key);
    d.input = in; d.input_len = in ? strlen(in) : 0;
    d.owner_begin = 100; d.owner_end = 200;
    return A->task_submit(&d, out);
}

int main(void) {
    A = vapor_abi_table();
    if (A->struct_size < VAPOR_ABI_SIZE_R7) { fprintf(stderr, "R7 required\n"); return 1; }
    printf("abi table=%u caps=%u PARALLEL=%s TASK=%s\n",
           A->struct_size, vapor_abi_capabilities(),
           (vapor_abi_capabilities() & VAPOR_ABI_CAP_PARALLEL) ? "yes" : "no",
           (vapor_abi_capabilities() & VAPOR_ABI_CAP_TASK) ? "yes" : "no");

    /* 1. io_install */
    vapor_io_t io;
    memset(&io, 0, sizeof(io));
    io.struct_size = sizeof(io); io.abi_version = VAPOR_ABI_VERSION;
    io.write = &io_write; io.flush = &io_flush; io.dimensions = &io_dims;
    io.is_tty = &io_tty; io.now = &io_now; io.read_key = &io_key;
    io.user = &IO;
    A->io_install(&io);

    /* 2. caps_install */
    vapor_caps_t caps;
    memset(&caps, 0, sizeof(caps));
    caps.struct_size = sizeof(caps); caps.abi_version = VAPOR_ABI_VERSION;
    caps.backend = VAPOR_GB_HALFBLOCK; caps.probe_epoch = 1;
    A->caps_install(&caps);

    /* 3. parallel_install：固定 2 worker，不每帧起线程 */
    vapor_parallel_t p;
    memset(&p, 0, sizeof(p));
    p.struct_size = sizeof(p); p.abi_version = VAPOR_ABI_VERSION;
    p.max_workers = 2; p.deadline_ms = 60; p.queue_capacity = 64;
    p.flags = VAPOR_PARALLEL_FLAG_BIND_COST;
    A->parallel_install(&p);
    A->parallel_budget(4096, 60);

    /* 4. host_install（此处省略，中性 VFS 兜底） 5. component_register 略 */

    /* 6. app_create* → 渲染循环 */
    vapor_app_t* app = NULL;
    A->app_create("line {{ n }}", "{\"n\":1}", 40, &app);
    size_t tn = A->app_render(app, NULL, 0);
    char* tb = (char*)malloc(tn); A->app_render(app, tb, tn);
    printf("frame text: '%s'\n", tb);
    free(tb);

    /* 7. 任务图：lane 由 attention.weight 决定，cost 定槽内序，budget 定槽数/deadline */
    vapor_task_stats_t st;
    A->task_stats(&st);
    uint64_t ep = st.epoch;
    uint64_t ids[5] = {0};
    submit(VAPOR_TASK_EXPR_EVAL,  VAPOR_LANE_FOCUS,     300, ep, "eval-focus",
           "{}\n1 + 2\n", &ids[0]);
    submit(VAPOR_TASK_SELECTOR,   VAPOR_LANE_VISIBLE,   200, ep, "sel",
           "{}\n1\n", &ids[1]);
    submit(VAPOR_TASK_CAPS_TABLE, VAPOR_LANE_OFFSCREEN,  50, ep, "caps",
           "{}\nkitty\n", &ids[2]);
    submit(VAPOR_TASK_DATA,       VAPOR_LANE_VISIBLE,    10, ep, "hash",
           "payload", &ids[3]);
    /* 旧 epoch：代际过期的结果直接丢弃，不进 commit/frames/replay */
    submit(VAPOR_TASK_DATA,       VAPOR_LANE_OFFSCREEN,  10, ep - 1, "late",
           "late-result", &ids[4]);
    print_stats("submitted");

    /* 只等 deadline 内已完成的结果，不 join 全池；超时项按 attention defer */
    A->task_wait(0.0, 60);
    print_stats("after deadline");
    char* rj = need(A->task_results);
    printf("results has lane/cost/deferred/stale: %s / %s / %s / %s\n",
           strstr(rj, "\"lane\"") ? "yes" : "no",
           strstr(rj, "\"cost\"") ? "yes" : "no",
           strstr(rj, "\"deferred\"") ? "yes" : "no",
           strstr(rj, "\"stale\"") ? "yes" : "no");
    free(rj);

    vapor_task_result_t rr;
    char rb[512];
    size_t needed = 0;
    A->task_take(ids[0], &rr, rb, sizeof(rb), &needed);
    printf("take focus task: status=%d lane=%d cost=%d bytes_len=%zu us=%.0f payload='%s'\n",
           rr.status, rr.lane, rr.cost, rr.bytes_len, rr.us_used, rb);
    A->task_take(ids[4], &rr, NULL, 0, NULL);
    printf("late-epoch result: stale=%d deferred=%d (discard, not defer)\n",
           rr.stale, rr.deferred);

    char* tr = need(A->task_trace);
    printf("trace records: install=%s collect=%s stale=%s bind_cost=%s\n",
           strstr(tr, "parallel_install") ? "yes" : "no",
           strstr(tr, "collect") ? "yes" : "no",
           strstr(tr, "epoch stale") ? "yes" : "no",
           strstr(tr, "bind_cost") ? "yes" : "no");
    free(tr);

    /* debug_trace 扩 parallel_stats / task_trace；帧文本不含池信息 */
    char* dbg = NULL;
    size_t jn = A->app_json(app, "debug_trace", NULL, 0);
    dbg = (char*)malloc(jn); A->app_json(app, "debug_trace", dbg, jn);
    printf("view: parallel_stats=%s task_trace=%s | worker_write_touches=0: %s\n",
           strstr(dbg, "\"parallel_stats\"") ? "yes" : "no",
           strstr(dbg, "\"task_trace\"") ? "yes" : "no",
           (strstr(dbg, "\"worker_write_touches\":0") ||
            strstr(dbg, "\"worker_write_touches\": 0")) ? "yes" : "no");
    free(dbg);

    /* 8. 清理：task_drain 早于 fini */
    A->task_drain(100, 200);
    print_stats("after drain");
    A->app_free(app);
    A->parallel_clear();
    A->caps_clear();
    A->io_clear();
    printf("cleared: configured=%d\n", A->parallel_configured());
    return 0;
}
