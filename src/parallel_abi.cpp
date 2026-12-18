// -*- coding: utf-8 -*-
// R7 C ABI：固定 worker pool / 任务图。
// 沿用「参数一律借用、状态码 + 线程局部 last_error、异常不跨线程」。
#include "vapor/parallel_ext.hpp"
#include "vapor/json_ir.hpp"
#include <cstring>
#include <string>

#define VAPOR_EXTERN_C extern "C"

namespace vapor {
namespace ext { void set_error(const std::string&); }
namespace parallel {
namespace {
template <class Rt, class F>
Rt safe(Rt fallback, F&& f) noexcept {
    try { return f(); }
    catch (const std::exception& e) { ext::set_error(e.what()); return fallback; }
    catch (...) { ext::set_error("unknown C++ exception"); return fallback; }
}
size_t write_buf(const std::string& s, char* buf, size_t cap) {
    size_t need = s.size() + 1;
    if (buf && cap > 0) {
        size_t n = cap - 1 < s.size() ? cap - 1 : s.size();
        if (n) std::memcpy(buf, s.data(), n);
        buf[n] = '\0';
    }
    return need;
}
}  // namespace

void fill_r7(vapor_abi_t& a) {
    a.parallel_install   = &vapor_parallel_install;
    a.parallel_clear     = &vapor_parallel_clear;
    a.parallel_configured= &vapor_parallel_configured;
    a.parallel_budget    = &vapor_parallel_budget;
    a.task_submit        = &vapor_task_submit;
    a.task_cancel        = &vapor_task_cancel;
    a.task_drain         = &vapor_task_drain;
    a.task_stats         = &vapor_task_stats;
    a.task_wait          = &vapor_task_wait;
    a.task_take          = &vapor_task_take;
    a.task_results       = &vapor_task_results;
    a.task_trace         = &vapor_task_trace;
    /* R8 边界补齐 */
    a.parallel_epoch_bump            = &vapor_parallel_epoch_bump;
    a.parallel_epoch                 = &vapor_parallel_epoch;
    a.parallel_state_write_touches   = &vapor_parallel_state_write_touches;
    a.parallel_budget_deferred       = &vapor_parallel_budget_deferred;
    a.parallel_host_calls            = &vapor_parallel_host_calls;
    a.parallel_epoch_bumps           = &vapor_parallel_epoch_bumps;
    /* R9 收口 */
    a.parallel_replay_drain          = &vapor_parallel_replay_drain;
    a.parallel_replay_applied        = &vapor_parallel_replay_applied;
    a.parallel_replay_dropped        = &vapor_parallel_replay_dropped;
    a.parallel_cost_observe          = &vapor_parallel_cost_observe;
    a.parallel_cost_profile          = &vapor_parallel_cost_profile;
    a.parallel_effect_owner          = &vapor_parallel_effect_owner;
    a.parallel_effect_trace          = &vapor_parallel_effect_trace;
}

}  // namespace parallel
}  // namespace vapor

using namespace vapor;
using namespace vapor::parallel;

VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_parallel_install(
        const vapor_parallel_t* p) {
    if (!p) return VAPOR_ERR_INVALID_ARG;
    if (p->struct_size < sizeof(vapor_parallel_t) || p->abi_version != VAPOR_ABI_VERSION)
        return VAPOR_ERR_BAD_VERSION;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        install(*p); return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API void VAPOR_CALL vapor_parallel_clear(void) {
    safe<int>(0, [&]() -> int { clear(); return 0; });
}
VAPOR_EXTERN_C VAPOR_API int32_t VAPOR_CALL vapor_parallel_configured(void) {
    return configured() ? 1 : 0;
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_parallel_budget(
        uint64_t budget_bytes, uint32_t deadline_ms) {
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        set_budget(budget_bytes, deadline_ms); return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_task_submit(
        const vapor_task_desc_t* d, uint64_t* out_task_id) {
    return submit(d, out_task_id);
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_task_cancel(uint64_t task_id) {
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        return cancel(task_id);
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_task_drain(
        uint64_t owner_begin, uint64_t owner_end) {
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        drain_owner(owner_begin, owner_end); return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_task_stats(
        vapor_task_stats_t* out) {
    if (!out) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        stats(out); return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_task_wait(
        double now, uint32_t timeout_ms) {
    return wait_deadline(now, timeout_ms);
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_task_take(
        uint64_t task_id, vapor_task_result_t* out,
        char* bytes, size_t cap, size_t* needed) {
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        return take(task_id, out, bytes, cap, needed);
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_task_results(char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t { return write_buf(results_json(), buf, cap); });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_task_trace(char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t { return write_buf(trace_dump(), buf, cap); });
}


VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_parallel_epoch_bump(void) {
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, []() -> vapor_status_t {
        parallel::epoch_bump(); return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API uint64_t VAPOR_CALL vapor_parallel_epoch(void) {
    return parallel::current_epoch();
}
VAPOR_EXTERN_C VAPOR_API uint64_t VAPOR_CALL vapor_parallel_state_write_touches(void) {
    return parallel::state_write_touches();
}
VAPOR_EXTERN_C VAPOR_API uint64_t VAPOR_CALL vapor_parallel_budget_deferred(void) {
    return parallel::budget_deferred();
}
VAPOR_EXTERN_C VAPOR_API uint64_t VAPOR_CALL vapor_parallel_host_calls(void) {
    return parallel::host_calls();
}
VAPOR_EXTERN_C VAPOR_API uint64_t VAPOR_CALL vapor_parallel_epoch_bumps(void) {
    return parallel::epoch_bumps();
}


VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_parallel_replay_drain(void) {
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, []() -> vapor_status_t {
        parallel::drain_replay(); return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API uint64_t VAPOR_CALL vapor_parallel_replay_applied(void) {
    return parallel::replay_applied();
}
VAPOR_EXTERN_C VAPOR_API uint64_t VAPOR_CALL vapor_parallel_replay_dropped(void) {
    return parallel::replay_dropped();
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_parallel_cost_observe(
        int32_t kind, double us) {
    if (us <= 0) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        parallel::cost_observe_manual(kind, us); return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_parallel_cost_profile(
        char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        return write_buf(json_dumps(parallel::cost_profile_json()), buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_parallel_effect_owner(
        const char* effect_key, const char* tag) {
    if (!effect_key || !tag) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        parallel::effect_owner_bind(effect_key, tag); return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_parallel_effect_trace(
        char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        return write_buf(json_dumps(parallel::effect_trace_json()), buf, cap);
    });
}
