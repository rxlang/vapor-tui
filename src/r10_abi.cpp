// -*- coding: utf-8 -*-
// Vapor C++ — r10_abi.cpp
// R10：A5 响应式只读诊断 / B1 滚动契约 / B2 终端杂项 / D4 统一 trace 总线 + 帧历史。
// 冻结面：vapor_io_t 72B、tty_out 七个调用点、commit 五步、所有既有描述符尺寸。
#include "vapor/r10_ext.hpp"
#include "vapor/app.hpp"
#include "vapor/abi_handles.hpp"
#include "vapor/attr_ext.hpp"
#include "vapor/attention_ext.hpp"
#include "vapor/graphic_ext.hpp"
#include "vapor/host_ext.hpp"
#include "vapor/json_ir.hpp"
#include "vapor/parallel_ext.hpp"
#include "vapor/reactive.hpp"
#include "vapor/util.hpp"
#include <algorithm>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace vapor {
namespace ext {
void set_error(const std::string& s);
}
}

namespace vapor {
namespace r10 {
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
size_t json_result(const Value& v, char* buf, size_t cap) {
    return write_buf(json_dumps(v, false, false), buf, cap);
}

std::mutex g_mu;
/* ---- B1 ---- */
struct ScrollSlot { vapor_scroll_t t{}; std::shared_ptr<void> owner; };
ScrollSlot g_scroll;
bool g_scroll_installed = false;
int32_t g_region_top = 1, g_region_bottom = 24;
int64_t g_ring_size = 200;
int32_t g_viewport_top = 0, g_viewport_h = 24;
int64_t g_host_scrolls = 0;
std::vector<std::string> g_ring;    // 引擎持有的 scrollback ring buffer
/* ---- B2 ---- */
struct MiscSlot { vapor_term_misc_t t{}; std::shared_ptr<void> owner; };
MiscSlot g_misc;
bool g_misc_installed = false;
/* ---- D4 ---- */
struct SinkSlot { vapor_trace_sink_t t{}; std::shared_ptr<void> owner; };
SinkSlot g_sink;
bool g_sink_installed = false;
VList g_history;
uint64_t g_seq = 0;

double now_s() { double t = 0; if (!hostabi::io_now(t)) t = 0; return t; }

/* 统一出口：走 R2 的 io_write（不是新增 tty_out 调用点）；未装 IO 后端时静默忽略 */
void emit_bytes(const std::string& s) { if (!s.empty()) hostabi::io_write(s); }

std::string b64(const std::string& s) {
    static const char* T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o;
    for (size_t i = 0; i < s.size(); i += 3) {
        uint32_t v = ((uint32_t)(unsigned char)s[i] << 16);
        if (i + 1 < s.size()) v |= (uint32_t)(unsigned char)s[i + 1] << 8;
        if (i + 2 < s.size()) v |= (unsigned char)s[i + 2];
        o += T[(v >> 18) & 63]; o += T[(v >> 12) & 63];
        o += (i + 1 < s.size()) ? T[(v >> 6) & 63] : '=';
        o += (i + 2 < s.size()) ? T[v & 63] : '=';
    }
    return o;
}

}  // namespace

uint32_t caps_bits() {
    return VAPOR_ABI_CAP_SCROLL | VAPOR_ABI_CAP_TERM_MISC |
           VAPOR_ABI_CAP_REACTIVE_DIAG | VAPOR_ABI_CAP_TRACE_SINK;
}

/* ===================== D4：统一 trace 总线 ===================== */
void trace_bus_emit(const std::string& source, const std::string& message) {
    SinkSlot snap;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        ++g_seq;
        g_history.push_back(Value::dict({
            {"seq", Value((long long)g_seq)}, {"source", Value(source)},
            {"message", Value(message)}, {"now", Value(now_s())}}));
        if (g_history.size() > 200) g_history.erase(g_history.begin());
        snap = g_sink;
    }
    // 取表快照再解锁：回调可重入任意 vapor_*，不会与总线锁自锁
    if (snap.t.emit) snap.t.emit(snap.owner.get(), source.c_str(), message.c_str(), now_s());
}
Value trace_history_value() {
    std::lock_guard<std::mutex> lk(g_mu);
    return Value::list(g_history);
}
void trace_bus_ingest() {
    // 汇既有旁路：task_trace / attention / io_stats / caps debug / diff 模式
    std::string tt = parallel::trace_dump();
    if (!tt.empty() && tt != "[]" && tt != "{}")
        trace_bus_emit("task_trace", tt.size() > 256 ? tt.substr(0, 256) : tt);
    vapor_attention_stats_t as{};
    as.struct_size = sizeof(as); as.abi_version = VAPOR_ABI_VERSION;
    attention::stats(&as);
    trace_bus_emit("attention", "recompute=" + std::to_string(as.recompute) +
                   " defer=" + std::to_string(as.defer) +
                   " focus=" + std::string(as.focus_owner));
    auto& io = io_stats();
    trace_bus_emit("io_stats", "bytes_out=" + std::to_string(io.bytes_out) +
                   " scroll_ops=" + std::to_string(io.scroll_ops));
    trace_bus_emit("attr", "diff_mode=" + std::to_string(attr::diff_mode()));
    trace_bus_emit("caps", "probe_epoch=" + std::to_string(graphic::probe_epoch()));
}

/* ===================== A5：响应式只读诊断 ===================== */
Value reactive_diag_value(App* p) {
    if (!p) return Value();
    VList refs, computed, methods;
    if (p->state) {
        for (auto& kv : p->state->refs_) refs.push_back(Value(kv.first));
        for (auto& kv : p->state->computed_) computed.push_back(Value(kv.first));
        for (auto& kv : p->state->methods_) methods.push_back(Value(kv.first));
    }
    vapor_attention_stats_t as{};
    as.struct_size = sizeof(as); as.abi_version = VAPOR_ABI_VERSION;
    attention::stats(&as);
    vapor_task_stats_t ts{};
    ts.struct_size = sizeof(ts); ts.abi_version = VAPOR_ABI_VERSION;
    parallel::stats(&ts);
    std::string defer_reason = "none";
    if (as.defer > 0) defer_reason = "attention_budget";
    else if (ts.deferred > 0) defer_reason = "task_deadline";
    else if (parallel::budget_deferred() > 0) defer_reason = "place_budget_bytes";
    return Value::dict({
        {"refs", Value::list(std::move(refs))},
        {"computed", Value::list(std::move(computed))},
        {"methods", Value::list(std::move(methods))},
        {"effects", Value((long long)p->owned_effects.size())},
        {"frame_hooks", Value((long long)p->frame_hooks.size())},
        {"regions", Value((long long)p->regions.size())},
        {"key_handlers", Value((long long)p->key_handlers.size())},
        {"mouse_handlers", Value((long long)p->mouse_handlers.size())},
        {"render_seq", Value((long long)p->render_seq)},
        {"frame_seq", Value((long long)p->frame_seq)},
        {"frame_dirty", Value(p->frame_dirty ? 1 : 0)},
        {"mounted", Value(p->mounted_flag ? 1 : 0)},
        {"closed", Value(p->closed ? 1 : 0)},
        {"vapor_mode", Value(p->vapor_mode ? 1 : 0)},
        {"defer_reason", Value(defer_reason)},
        {"attention_defer", Value((long long)as.defer)},
        {"task_deferred", Value((long long)ts.deferred)},
        {"diff_mode", Value((long long)attr::diff_mode())},
        {"readonly", Value(1)}       /* 契约：只给读，不给 C 写 */
    });
}

/* ===================== 函数表 ===================== */
void fill_r10(vapor_abi_t& a) {
    a.scroll_install      = &vapor_scroll_install;
    a.scroll_clear        = &vapor_scroll_clear;
    a.scroll_installed    = &vapor_scroll_installed;
    a.scroll_apply        = &vapor_scroll_apply;
    a.scroll_view         = &vapor_scroll_view;
    a.scroll_stats        = &vapor_scroll_stats;
    a.term_misc_install   = &vapor_term_misc_install;
    a.term_misc_clear     = &vapor_term_misc_clear;
    a.term_misc_installed = &vapor_term_misc_installed;
    a.term_misc_emit      = &vapor_term_misc_emit;
    a.reactive_diag       = &vapor_reactive_diag;
    a.trace_sink_install  = &vapor_trace_sink_install;
    a.trace_sink_clear    = &vapor_trace_sink_clear;
    a.trace_sink_installed= &vapor_trace_sink_installed;
    a.trace_emit          = &vapor_trace_emit;
    a.trace_history       = &vapor_trace_history;
    a.frame_history       = &vapor_frame_history;
}

}  // namespace r10
}  // namespace vapor

#define VAPOR_EXTERN_C extern "C"

namespace vapor {
namespace r10 {

inline App* ap(vapor_app_t* a) { return a && a->app ? a->app.get() : nullptr; }

/* ===================== B1：滚动契约表 ===================== */
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_scroll_install(const vapor_scroll_t* t) {
    if (!t) return VAPOR_ERR_INVALID_ARG;
    if (t->struct_size < sizeof(vapor_scroll_t) || t->abi_version != VAPOR_ABI_VERSION)
        return VAPOR_ERR_BAD_VERSION;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        vapor_destroy_fn_t dtor = t->destroy;
        ScrollSlot slot;
        slot.t = *t;
        slot.owner = std::shared_ptr<void>(t->user, [dtor](void* u) { if (dtor && u) dtor(u); });
        {
            std::lock_guard<std::mutex> lk(g_mu);
            g_scroll = std::move(slot);       // 旧 owner 在此释放
            g_scroll_installed = true;
            g_host_scrolls = 0;
        }
        if (t->attach) t->attach(t->user, g_ring_size);
        trace_bus_emit("scroll", "install ring_size=" + std::to_string(g_ring_size));
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API void VAPOR_CALL vapor_scroll_clear(void) {
    ScrollSlot old;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        old = g_scroll;
        g_scroll = ScrollSlot{};
        g_scroll_installed = false;
        g_ring.clear();
        g_region_top = 1; g_region_bottom = 24;
        g_viewport_top = 0; g_viewport_h = 24;
        g_host_scrolls = 0;
    }
    trace_bus_emit("scroll", "clear");
}
VAPOR_EXTERN_C VAPOR_API int32_t VAPOR_CALL vapor_scroll_installed(void) {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_scroll_installed ? 1 : 0;
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_scroll_apply(
        const char* prev, const char* next, int32_t down, char* buf, size_t cap) {
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        std::string p = prev ? prev : "", n = next ? next : "";
        auto pl = split_lines(p), nl = split_lines(n);
        /* 两个悬空工具函数的真实调用点：decstbm 与 scroll_shift（后者累加 scroll_ops） */
        std::string out = decstbm(g_region_top, g_region_bottom);
        std::string shift = scroll_shift(p, nl, down != 0);
        bool active = !shift.empty();      // 相同帧不产生滚动指令，也不打扰宿主
        out += shift;
        ScrollSlot snap;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            snap = g_scroll;
            for (auto& l : nl) {
                g_ring.push_back(l);
                if ((int64_t)g_ring.size() > g_ring_size) g_ring.erase(g_ring.begin());
            }
            g_viewport_top = (int32_t)std::max<int64_t>(0, (int64_t)g_ring.size() - g_viewport_h);
        }
        if (active && snap.t.set_region)
            snap.t.set_region(snap.owner.get(), g_region_top, g_region_bottom);
        int32_t count = (int32_t)std::max<size_t>(1, nl.size() > pl.size() ? nl.size() - pl.size() : 1);
        if (active && snap.t.scroll) {
            vapor_status_t st = snap.t.scroll(snap.owner.get(), count, down);
            if (st == VAPOR_OK) { std::lock_guard<std::mutex> lk(g_mu); ++g_host_scrolls; }
        }
        emit_bytes(out);     // 统一走 R2 io_write，不新增 tty_out 调用点
        trace_bus_emit("scroll", "apply down=" + std::to_string(down) +
                       " count=" + std::to_string(count) + " bytes=" + std::to_string(out.size()));
        write_buf(out, buf, cap);
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_scroll_view(char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        ScrollSlot snap;
        std::vector<std::string> ring;
        int32_t top = 0, h = 24;
        { std::lock_guard<std::mutex> lk(g_mu); snap = g_scroll; ring = g_ring;
          top = g_viewport_top; h = g_viewport_h; }
        std::string out;
        if (snap.t.view) {
            std::string tmp(4096, '\0');
            size_t n = snap.t.view(snap.owner.get(), top, tmp.data(), tmp.size());
            if (n > tmp.size()) { tmp.resize(n); snap.t.view(snap.owner.get(), top, tmp.data(), tmp.size()); }
            out = tmp.c_str();
        } else {
            for (int32_t i = top; i < top + h && i < (int32_t)ring.size(); ++i) {
                if (!out.empty()) out += '\n';
                out += ring[i];
            }
        }
        return write_buf(out, buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_scroll_stats(vapor_scroll_stats_t* out) {
    if (!out) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        /* 固定写完整描述符：不依赖调用方预先初始化 struct_size（R7 教训） */
        vapor_scroll_stats_t v{};
        std::lock_guard<std::mutex> lk(g_mu);
        v.scroll_ops = io_stats().scroll_ops;
        v.region_top = g_region_top; v.region_bottom = g_region_bottom;
        v.ring_size = g_ring_size;
        v.viewport_top = g_viewport_top; v.viewport_h = g_viewport_h;
        v.attached = g_scroll_installed ? 1 : 0;
        v.host_scrolls = g_host_scrolls;
        std::memcpy(out, &v, sizeof(v));
        out->struct_size = sizeof(*out);
        out->abi_version = VAPOR_ABI_VERSION;
        return VAPOR_OK;
    });
}

/* ===================== B2：终端杂项能力表 ===================== */
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_term_misc_install(const vapor_term_misc_t* t) {
    if (!t) return VAPOR_ERR_INVALID_ARG;
    if (t->struct_size < sizeof(vapor_term_misc_t) || t->abi_version != VAPOR_ABI_VERSION)
        return VAPOR_ERR_BAD_VERSION;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        vapor_destroy_fn_t dtor = t->destroy;
        MiscSlot slot;
        slot.t = *t;
        slot.owner = std::shared_ptr<void>(t->user, [dtor](void* u) { if (dtor && u) dtor(u); });
        { std::lock_guard<std::mutex> lk(g_mu); g_misc = std::move(slot); g_misc_installed = true; }
        if (t->raw_mode) t->raw_mode(t->user, "\033[?1h", 5);   // raw mode 归属通知
        trace_bus_emit("term_misc", "install");
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API void VAPOR_CALL vapor_term_misc_clear(void) {
    { std::lock_guard<std::mutex> lk(g_mu); g_misc = MiscSlot{}; g_misc_installed = false; }
    trace_bus_emit("term_misc", "clear");
}
VAPOR_EXTERN_C VAPOR_API int32_t VAPOR_CALL vapor_term_misc_installed(void) {
    std::lock_guard<std::mutex> lk(g_mu); return g_misc_installed ? 1 : 0;
}
/* op: 0=OSC52 clipboard 1=OSC0/2 title 2=bell 3=cursor shape 4=raw 5=mouse_caps */
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_term_misc_emit(int32_t op, const char* text) {
    if (op < 0 || op > 5) return VAPOR_ERR_UNSUPPORTED;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        std::string s = text ? text : "", bytes;
        MiscSlot snap;
        { std::lock_guard<std::mutex> lk(g_mu); snap = g_misc; }
        switch (op) {
            case 0: bytes = "\033]52;c;" + b64(s) + "\007";
                    if (snap.t.clipboard) snap.t.clipboard(snap.owner.get(), bytes.data(), bytes.size());
                    break;
            case 1: bytes = "\033]0;" + s + "\007";
                    if (snap.t.title) snap.t.title(snap.owner.get(), bytes.data(), bytes.size());
                    break;
            case 2: bytes = "\007";
                    if (snap.t.bell) snap.t.bell(snap.owner.get(), bytes.data(), bytes.size());
                    break;
            case 3: {
                    int32_t shape = (int32_t)std::strtol(s.c_str(), nullptr, 10);
                    if (shape <= 0 || shape > 6) shape = 1;
                    bytes = "\033[" + std::to_string(shape) + " q";
                    if (snap.t.cursor) snap.t.cursor(snap.owner.get(), bytes.data(), bytes.size());
                    break;
            }
            case 4: bytes = "\033[?1h";
                    if (snap.t.raw_mode) snap.t.raw_mode(snap.owner.get(), bytes.data(), bytes.size());
                    break;
            case 5: /* mouse_caps 外露：经 trace 总线出，不进帧文本 */
                    trace_bus_emit("mouse_caps", "clipboard_osc52=" +
                                   std::to_string(graphic::caps().clipboard_osc52));
                    break;
        }
        emit_bytes(bytes);
        trace_bus_emit("term_misc", "emit op=" + std::to_string(op) +
                       " bytes=" + std::to_string(bytes.size()));
        return VAPOR_OK;
    });
}

/* ===================== A5：响应式只读诊断 ===================== */
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_reactive_diag(
        vapor_app_t* a, char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        return json_result(reactive_diag_value(ap(a)), buf, cap);
    });
}

/* ===================== D4：trace sink / 帧历史 ===================== */
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_trace_sink_install(
        const vapor_trace_sink_t* t) {
    if (!t) return VAPOR_ERR_INVALID_ARG;
    if (t->struct_size < sizeof(vapor_trace_sink_t) || t->abi_version != VAPOR_ABI_VERSION)
        return VAPOR_ERR_BAD_VERSION;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        vapor_destroy_fn_t dtor = t->destroy;
        SinkSlot slot;
        slot.t = *t;
        slot.owner = std::shared_ptr<void>(t->user, [dtor](void* u) { if (dtor && u) dtor(u); });
        { std::lock_guard<std::mutex> lk(g_mu); g_sink = std::move(slot); g_sink_installed = true; }
        trace_bus_emit("trace_sink", "install");
        trace_bus_ingest();     // 汇既有旁路快照，证明总线不是空壳
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API void VAPOR_CALL vapor_trace_sink_clear(void) {
    { std::lock_guard<std::mutex> lk(g_mu); g_sink = SinkSlot{}; g_sink_installed = false; }
    trace_bus_emit("trace_sink", "clear");
}
VAPOR_EXTERN_C VAPOR_API int32_t VAPOR_CALL vapor_trace_sink_installed(void) {
    std::lock_guard<std::mutex> lk(g_mu); return g_sink_installed ? 1 : 0;
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_trace_emit(
        const char* source, const char* message) {
    if (!source || !message) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        trace_bus_emit(source, message); return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_trace_history(char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        return json_result(trace_history_value(), buf, cap);
    });
}
/* mode: 0=JSON 帧列表 1=录屏导出（拼接文本） 2=裁剪统计（只读，不改 frames） */
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_frame_history(
        vapor_app_t* a, int32_t n, int32_t mode, char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        App* p = ap(a);
        if (!p) return json_result(Value(), buf, cap);
        size_t total = p->frames.size();
        size_t start = (n > 0 && (size_t)n < total) ? total - (size_t)n : 0;
        VList sel;
        for (size_t i = start; i < total; ++i) sel.push_back(Value(p->frames[i]));
        trace_bus_emit("frame_history", "mode=" + std::to_string(mode) +
                       " frames=" + std::to_string(sel.size()));
        if (mode == 1) {
            std::string rec;
            for (auto& v : sel) { if (!rec.empty()) rec += '\n'; rec += v.s; }
            return write_buf(rec, buf, cap);
        }
        if (mode == 2)
            return json_result(Value::dict({{"total", Value((long long)total)},
                {"selected", Value((long long)sel.size())},
                {"start", Value((long long)start)}, {"readonly", Value(1)}}), buf, cap);
        return json_result(Value::list(std::move(sel)), buf, cap);
    });
}

}  // namespace r10
}  // namespace vapor
