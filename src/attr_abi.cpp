// -*- coding: utf-8 -*-
// R5 C ABI：命名属性注册 / 属性选择器 / span 表 / 列级 diff / ctx 访问器 / fill_r5。
// 沿用「返回句柄归调用者、参数一律借用、状态码 + 线程局部 last_error、异常不跨边界」。
#include "vapor/attr_ext.hpp"
#include "vapor/abi_handles.hpp"
#include "vapor/components.hpp"
#include "vapor/json_ir.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>

#define VAPOR_EXTERN_C extern "C"

namespace vapor {
namespace ext { void set_error(const std::string&); }
namespace attr {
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
        size_t n = std::min(cap - 1, s.size());
        if (n) std::memcpy(buf, s.data(), n);
        buf[n] = '\0';
    }
    return need;
}
inline vapor_value_t* wrap(const Value& v) { return new vapor_value_s{v}; }

}  // namespace

void fill_r5(vapor_abi_t& a) {
    a.attr_register          = &vapor_attr_register;
    a.attr_unregister        = &vapor_attr_unregister;
    a.attr_count             = &vapor_attr_count;
    a.attr_name_at           = &vapor_attr_name_at;
    a.attr_info              = &vapor_attr_info;
    a.attr_place             = &vapor_attr_place;
    a.attr_clear             = &vapor_attr_clear;
    a.attr_selector_compile  = &vapor_attr_selector_compile;
    a.attr_select            = &vapor_attr_select;
    a.attr_spans_json        = &vapor_attr_spans_json;
    a.diff_mode              = &vapor_diff_mode;
    a.diff_mode_set          = &vapor_diff_mode_set;
    a.col_diff               = &vapor_col_diff;
    a.col_diff_stats         = &vapor_col_diff_stats;
    a.ctx_attr_place         = &vapor_ctx_attr_place;
    a.ctx_attr_bits          = &vapor_ctx_attr_bits;
    a.attr_apply             = &vapor_attr_apply;
    a.hybrid_diff            = &vapor_hybrid_diff;
}

}  // namespace attr
}  // namespace vapor

using namespace vapor;
using namespace vapor::attr;

static const vapor::RenderContext* rc_of(vapor_component_ctx_t* c) { return c ? c->rc : nullptr; }

VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_attr_register(
        const vapor_attr_def_t* d, vapor_attr_bits_t* out_bit) {
    if (!d) return VAPOR_ERR_INVALID_ARG;
    if (d->struct_size < sizeof(vapor_attr_def_t) || d->abi_version != VAPOR_ABI_VERSION)
        return VAPOR_ERR_BAD_VERSION;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        return register_def(d, out_bit);
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_attr_unregister(const char* name) {
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() { return unregister_name(name); });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_attr_count(void) {
    return safe<size_t>(0, [&]() { return attr_count(); });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_attr_name_at(size_t i, char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t { return write_buf(name_at(i), buf, cap); });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_attr_info(const char* name, char* buf, size_t cap) {
    if (!name) return 0;
    return safe<size_t>(0, [&]() -> size_t { return write_buf(info_json(name), buf, cap); });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_attr_place(const vapor_attr_span_t* span) {
    if (!span) return VAPOR_ERR_INVALID_ARG;
    if (span->struct_size < sizeof(vapor_attr_span_t) || span->abi_version != VAPOR_ABI_VERSION)
        return VAPOR_ERR_BAD_VERSION;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        vapor_attr_span_t d = *span;
        if (!d.epoch) d.epoch = 1;
        place_live(d);        // 宿主声明：跨帧持久
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API void VAPOR_CALL vapor_attr_clear(void) { clear_spans(); }

VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_attr_selector_compile(
        const char* spec, vapor_attr_selector_t* out) {
    if (!out) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        selector_compile(spec, out);
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_attr_select(
        const vapor_attr_selector_t* sel, char* buf, size_t cap) {
    if (!sel) return 0;
    if (sel->struct_size < sizeof(vapor_attr_selector_t) || sel->abi_version != VAPOR_ABI_VERSION)
        return 0;
    return safe<size_t>(0, [&]() -> size_t {
        return write_buf(json_dumps(select_json(*sel)), buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_attr_spans_json(char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t { return write_buf(json_dumps(spans_json()), buf, cap); });
}

VAPOR_EXTERN_C VAPOR_API int32_t VAPOR_CALL vapor_diff_mode(void) { return diff_mode(); }
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_diff_mode_set(int32_t mode) {
    if (mode < VAPOR_DIFF_LINE || mode > VAPOR_DIFF_HYBRID) return VAPOR_ERR_INVALID_ARG;
    // diff_mode 在 attr.cpp 的匿名状态里；经公开只读接口无写口，这里用内部桥接
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        set_diff_mode(mode);
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_col_diff(
        const char* prev, const char* next, char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        std::string p = prev ? prev : "", n = next ? next : "";
        return write_buf(column_bytes(p, n), buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_col_diff_stats(vapor_col_stats_t* out) {
    if (!out) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        stats(out); return VAPOR_OK;
    });
}

// ---- 组件 ctx 属性访问器（组件只声明 / 只读，不自己发查询） ----------------
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_ctx_attr_place(
        vapor_component_ctx_t* c, const vapor_attr_span_t* span) {
    if (!c || !span || !rc_of(c)) return VAPOR_ERR_INVALID_ARG;
    if (span->struct_size < sizeof(vapor_attr_span_t) || span->abi_version != VAPOR_ABI_VERSION)
        return VAPOR_ERR_BAD_VERSION;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        vapor_attr_span_t d = *span;
        if (!d.owner_begin && !d.owner_end) {
            d.owner_begin = c->owner_begin; d.owner_end = c->owner_end;
        }
        if (!d.epoch) d.epoch = 1;
        if (!d.tag[0]) std::snprintf(d.tag, sizeof(d.tag), "%s", rc_of(c)->tag.c_str());
        place(d);
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_attr_bits_t VAPOR_CALL vapor_ctx_attr_bits(vapor_component_ctx_t* c) {
    if (!c || !rc_of(c)) return 0;
    // 只读：返回本 tag 已声明 span 的合并位（组件不自己查选择器）
    return safe<vapor_attr_bits_t>(0, [&]() -> vapor_attr_bits_t {
        return bits_of_tag(rc_of(c)->tag);
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_attr_apply(
        vapor_attr_bits_t bits, char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t { return write_buf(apply_bits(bits), buf, cap); });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_hybrid_diff(
        const char* prev, const char* next, char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        std::string p = prev ? prev : "", n = next ? next : "";
        return write_buf(hybrid_bytes(p, n), buf, cap);
    });
}
