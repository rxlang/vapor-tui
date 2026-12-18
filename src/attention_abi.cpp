// -*- coding: utf-8 -*-
// R6 C ABI：组件注意力机制（统一权重 / 预算面）。
// 沿用「返回句柄归调用者、参数一律借用、状态码 + 线程局部 last_error、异常不跨边界」。
#include "vapor/attention_ext.hpp"
#include "vapor/r14_ext.hpp"
#include "vapor/abi_handles.hpp"
#include "vapor/components.hpp"
#include "vapor/json_ir.hpp"
#include <cstring>
#include <string>

#define VAPOR_EXTERN_C extern "C"

namespace vapor {
namespace ext { void set_error(const std::string&); }
namespace attention {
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
inline const vapor::RenderContext* rc_of(vapor_component_ctx_t* c) { return c ? c->rc : nullptr; }
}  // namespace

void fill_r6(vapor_abi_t& a) {
    a.attention_install       = &vapor_attention_install;
    a.attention_clear         = &vapor_attention_clear;
    a.attention_installed     = &vapor_attention_installed;
    a.attention_focus         = &vapor_attention_focus;
    a.attention_focus_set     = &vapor_attention_focus_set;
    a.attention_viewport      = &vapor_attention_viewport;
    a.attention_viewport_set  = &vapor_attention_viewport_set;
    a.attention_watch         = &vapor_attention_watch;
    a.attention_dirty_rows    = &vapor_attention_dirty_rows;
    a.attention_frame         = &vapor_attention_frame;
    a.attention_decisions     = &vapor_attention_decisions;
    a.attention_stats         = &vapor_attention_stats;
    a.ctx_attention_weight    = &vapor_ctx_attention_weight;
    a.ctx_attention_decision  = &vapor_ctx_attention_decision;
    a.ctx_attention_focus     = &vapor_ctx_attention_focus;
}

}  // namespace attention
}  // namespace vapor

using namespace vapor;
using namespace vapor::attention;

VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_attention_install(
        const vapor_attention_t* a) {
    if (!a) return VAPOR_ERR_INVALID_ARG;
    if (a->struct_size < sizeof(vapor_attention_t) || a->abi_version != VAPOR_ABI_VERSION)
        return VAPOR_ERR_BAD_VERSION;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        install(*a); return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API void VAPOR_CALL vapor_attention_clear(void) {
    safe<int>(0, [&]() -> int { clear(); return 0; });
}
VAPOR_EXTERN_C VAPOR_API int32_t VAPOR_CALL vapor_attention_installed(void) {
    return installed() ? 1 : 0;
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_attention_focus(char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t { return write_buf(focus_owner(), buf, cap); });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_attention_focus_set(const char* key) {
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        set_focus(key ? key : ""); return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_attention_viewport(
        int32_t* top, int32_t* h) {
    if (!top && !h) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        int32_t t = 0, hh = 0;
        viewport(t, hh);
        if (top) *top = t;
        if (h) *h = hh;
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_attention_viewport_set(
        int32_t top, int32_t h) {
    if (top < 0 || h < 0) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        set_viewport(top, h); return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_attention_watch(
        const char* key, const char* deps_csv, int32_t row, int32_t h) {
    if (!key || !*key) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        watch(key, deps_csv ? deps_csv : "", row, h);
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_attention_dirty_rows(
        const int32_t* rows, size_t n) {
    if (!rows && n) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        std::vector<int32_t> v;
        for (size_t i = 0; i < n; ++i) v.push_back(rows[i]);
        note_dirty_rows(v);
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_attention_frame(
        uint64_t render_seq, char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        // 显式触发一次结算（App::do_render 已隐式调用）；无 app 上下文时用空视口
        // 用独立 seq 空间，避免与 App::do_render 的隐式结算互抢幂等键
        r14::note_anim_dirty();       // R14：显式结算也带动画脏集合
        settle(render_seq | (1ULL << 63), nullptr);
        return write_buf(json_dumps(stats_json()), buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_attention_decisions(char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        return write_buf(json_dumps(decisions_json()), buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_attention_stats(
        vapor_attention_stats_t* out) {
    if (!out) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        stats(out); return VAPOR_OK;
    });
}

// ---- 组件 ctx 注意力访问器（组件只读，不自己发查询） ----------------------
VAPOR_EXTERN_C VAPOR_API int32_t VAPOR_CALL vapor_ctx_attention_weight(
        vapor_component_ctx_t* c) {
    if (!c || !rc_of(c)) return 0;
    return safe<int32_t>(0, [&]() -> int32_t { return weight_of(rc_of(c)->tag); });
}
VAPOR_EXTERN_C VAPOR_API int32_t VAPOR_CALL vapor_ctx_attention_decision(
        vapor_component_ctx_t* c) {
    if (!c || !rc_of(c)) return VAPOR_ATTN_SKIP;
    return safe<int32_t>(VAPOR_ATTN_SKIP, [&]() -> int32_t {
        return decision_of(rc_of(c)->tag);
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_ctx_attention_focus(
        vapor_component_ctx_t* c, char* buf, size_t cap) {
    if (!c || !rc_of(c)) return 0;
    return safe<size_t>(0, [&]() -> size_t { return write_buf(focus_owner(), buf, cap); });
}
