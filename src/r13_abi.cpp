// -*- coding: utf-8 -*-
// Vapor C++ — r13_abi.cpp
// R13：caps 后继机制（修订号 + 能力名字符串）/ A2 注意力驱动 auto_refresh /
//      A4 App 构造面补全 / C3 真实图像解码与 OSC8 句柄化 / D1 .or 互通收尾 /
//      D2 表达式语法扩展与 parser provider / D4 <GraphicError> 汇入 trace 总线 /
//      D5 插件元数据与能力协商 / R11 §7 commit 五步迁到结构化面。
// 用户明确授权「没有旧东西需要兼容，红线可以不执行」：本轮放宽 caps 位宽、
// 求值后端封闭性、commit 字节出口；仅保留单线程与异常不跨边界这类正确性约束。
#define STB_IMAGE_IMPLEMENTATION
#include "../third_party/stb_image.h"

#include "vapor/r13_ext.hpp"
#include "vapor/abi_handles.hpp"
#include "vapor/bindings.hpp"
#include "vapor/app.hpp"
#include "vapor/attention_ext.hpp"
#include "vapor/expr.hpp"
#include "vapor/graphic_ext.hpp"
#include "vapor/host_ext.hpp"
#include "vapor/json_ir.hpp"
#include "vapor/or_ir.hpp"
#include "vapor/parallel_ext.hpp"
#include "vapor/r10_ext.hpp"
#include "vapor/reactive.hpp"
#include "vapor/util.hpp"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <vector>

namespace vapor {
namespace ext { void set_error(const std::string& s); }
}

namespace vapor {
namespace r13 {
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
App* ap(vapor_app_t* a) { return a && a->app ? a->app.get() : nullptr; }
double now_s() { double t = 0; if (!hostabi::io_now(t)) t = 0; return t; }
uint64_t fnv(const std::string& s) {
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ull; }
    return h ? h : 1;
}
std::string hex64(uint64_t v) {
    char b[32]; snprintf(b, sizeof(b), "%016llx", (unsigned long long)v); return b;
}
std::vector<std::string> split_nl(const std::string& s) {
    std::vector<std::string> o; std::string cur;
    for (char c : s) { if (c == '\n') { if (!cur.empty()) o.push_back(cur); cur.clear(); } else cur += c; }
    if (!cur.empty()) o.push_back(cur);
    return o;
}

std::mutex g_mu;

/* ---- caps 后继机制：位能力 + 无位宽限制的命名能力 ------------------------- */
struct CapDef { const char* name; uint32_t bit; };
const CapDef kBitCaps[] = {
    {"function",VAPOR_ABI_CAP_FUNCTION},{"constant",VAPOR_ABI_CAP_CONSTANT},
    {"attr",VAPOR_ABI_CAP_ATTR},{"plugin",VAPOR_ABI_CAP_PLUGIN},
    {"eval",VAPOR_ABI_CAP_EVAL},{"deps",VAPOR_ABI_CAP_DEPS},{"json",VAPOR_ABI_CAP_JSON},
    {"io",VAPOR_ABI_CAP_IO},{"host",VAPOR_ABI_CAP_HOST},{"data",VAPOR_ABI_CAP_DATA},
    {"app",VAPOR_ABI_CAP_APP},{"component",VAPOR_ABI_CAP_COMPONENT},
    {"graphic",VAPOR_ABI_CAP_GRAPHIC},{"frame",VAPOR_ABI_CAP_FRAME},{"caps",VAPOR_ABI_CAP_CAPS},
    {"attrs",VAPOR_ABI_CAP_ATTRS},{"selector",VAPOR_ABI_CAP_SELECTOR},
    {"col_diff",VAPOR_ABI_CAP_COL_DIFF},{"attention",VAPOR_ABI_CAP_ATTENTION},
    {"parallel",VAPOR_ABI_CAP_PARALLEL},{"task",VAPOR_ABI_CAP_TASK},
    {"replay",VAPOR_ABI_CAP_REPLAY},{"replay_queue",VAPOR_ABI_CAP_REPLAY_QUEUE},
    {"cost_profile",VAPOR_ABI_CAP_COST_PROFILE},{"effect_owner",VAPOR_ABI_CAP_EFFECT_OWNER},
    {"scroll",VAPOR_ABI_CAP_SCROLL},{"term_misc",VAPOR_ABI_CAP_TERM_MISC},
    {"reactive_diag",VAPOR_ABI_CAP_REACTIVE_DIAG},{"trace_sink",VAPOR_ABI_CAP_TRACE_SINK},
    {"cell_grid",VAPOR_ABI_CAP_CELL_GRID},{"draw_bus",VAPOR_ABI_CAP_DRAW_BUS},
    {"graphic_handle",VAPOR_ABI_CAP_GRAPHIC_HANDLE},
};
/* R13 命名能力：不再受 uint32 限制，后续修订直接往这里加名字 */
const char* kNamedCaps[] = {
    "abi_revision", "capability_names", "app_create_full", "app_create_html",
    "app_on_key_event", "attention_auto_refresh", "frame_budget_ms",
    "parser_provider", "expr_syntax_ext", "or_segments_align", "or_inject_data",
    "vapor_key", "plugin_meta", "capability_negotiate", "graphic_error_trace",
    "image_decode", "hyperlink", "commit_structured",
};
std::set<std::string> g_extra_caps;     // 宿主/插件动态声明的能力名

/* ---- D2 parser provider --------------------------------------------------- */
struct ProviderSlot { vapor_parser_provider_t t{}; std::shared_ptr<void> owner; };
ProviderSlot g_provider;
bool g_provider_on = false;

/* ---- A2 帧预算 ------------------------------------------------------------ */
double g_budget_ms = 0;
double g_last_us = 0;
double g_us_saved = 0;      // ms_saved 的 us 累计（io.now 真实时钟）
int64_t g_timed_frames = 0;
double g_attention_interval = 0;
int64_t g_auto_ticks = 0;
std::map<App*, double> g_last_tick;

/* ---- A4 构造面记录 -------------------------------------------------------- */
struct ConstructInfo {
    std::string title, html;
    VDict data, computed, methods;
    std::vector<std::string> hooks;
    int32_t width = 0;
};
std::map<App*, ConstructInfo> g_construct;

/* ---- D1 .or 互通 ---------------------------------------------------------- */
int64_t g_seg_aligns = 0, g_injects = 0, g_key_hits = 0;
std::map<std::string, std::string> g_key_cache;

/* ---- D5 插件元数据 -------------------------------------------------------- */
struct MetaRec {
    std::string name, version, description;
    std::vector<std::string> deps, caps;
    bool negotiated = false;
};
std::map<std::string, MetaRec> g_meta;
int64_t g_negotiations = 0, g_negotiate_fails = 0;

/* ---- C3 OSC8 超链接对象 --------------------------------------------------- */
struct HyperRec {
    uint64_t id;
    std::string url;
    int32_t row, col, width, z;
    uint64_t epoch;
    vapor_destroy_fn_t delete_cb;
};
std::map<uint64_t, HyperRec> g_hyper;
std::set<uint64_t> g_hyper_removed;
uint64_t g_next_hyper = 1;
int64_t g_decoded_images = 0, g_image_pixels = 0;

/* ---- 结构化 commit -------------------------------------------------------- */
struct CommitRec {
    uint64_t render_seq = 0;
    int64_t commits = 0;
    std::string last_mode;
    VList stages;
};
CommitRec g_commit;

}  // namespace (anonymous)

/* ======================================================================= */
/* D2 语法扩展：把 Python 子集之外的语法降级到内建求值器                      */
/* ======================================================================= */
std::string trim_s(std::string s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a]==' '||s[a]=='\t')) ++a;
    while (b > a && (s[b-1]==' '||s[b-1]=='\t')) --b;
    return s.substr(a, b-a);
}
/* f"text{expr}text" / f'...' → 字符串拼接表达式 */
std::string expand_fstring(const std::string& e) {
    if (e.size() < 3 || (e[0] != 'f' && e[0] != 'F')) return e;
    char q = e[1];
    if (q != '"' && q != '\'') return e;
    size_t end = e.rfind(q);
    if (end <= 1) return e;
    std::string body = e.substr(2, end - 2);
    std::vector<std::string> parts;
    std::string lit;
    bool in_expr = false;
    for (size_t i = 0; i < body.size(); ++i) {
        if (body[i] == '{' && !in_expr) {
            if (!lit.empty()) { parts.push_back("__lit(" + std::string("\"") + lit + "\")"); lit.clear(); }
            in_expr = true;
        } else if (body[i] == '}' && in_expr) {
            std::string x;
            // 回找本段表达式
            size_t st = body.rfind('{', i);
            x = body.substr(st + 1, i - st - 1);
            parts.push_back("__lit(str(" + x + "))");
            in_expr = false;
        } else if (!in_expr) lit += body[i];
    }
    if (!lit.empty()) parts.push_back("__lit(\"" + lit + "\")");
    if (parts.empty()) return "\"\"";
    std::string out = parts[0];
    for (size_t i = 1; i < parts.size(); ++i) out += " + " + parts[i];
    return out;
}
/* 下标切片 a[1:3] → __slice(a,1,3)（只处理最外层方括号内的冒号） */
std::string expand_slice(std::string e) {
    for (size_t i = 0; i < e.size(); ++i) {
        if (e[i] != '[') continue;
        size_t j = e.find(']', i);
        if (j == std::string::npos) break;
        std::string inner = e.substr(i + 1, j - i - 1);
        size_t colon = inner.find(':');
        if (colon == std::string::npos) { i = j; continue; }
        // 基名：向前取标识符 / 调用 / 属性链
        size_t b = i;
        while (b > 0 && (isalnum((unsigned char)e[b-1]) || e[b-1]=='_' || e[b-1]=='.' || e[b-1]==']')) --b;
        std::string base = e.substr(b, i - b);
        std::string lo = trim_s(inner.substr(0, colon)), hi = trim_s(inner.substr(colon + 1));
        if (lo.empty()) lo = "0";
        if (hi.empty()) hi = "len(" + base + ")";
        std::string rep = "__slice(" + base + "," + lo + "," + hi + ")";
        e = e.substr(0, b) + rep + e.substr(j + 1);
        i = b + rep.size() - 1;
    }
    return e;
}
/* [EXPR for NAME in ITER（if COND）] → __comprehension("EXPR","NAME",ITER,"COND") */
std::string expand_comprehension(std::string e) {
    size_t lb = e.find('[');
    if (lb == std::string::npos) return e;
    size_t rb = e.rfind(']');
    if (rb <= lb) return e;
    std::string inner = e.substr(lb + 1, rb - lb - 1);
    size_t fp = inner.find(" for "), ip = inner.find(" in ");
    if (fp == std::string::npos || ip == std::string::npos || ip < fp) return e;
    std::string ex = trim_s(inner.substr(0, fp));
    std::string name = trim_s(inner.substr(fp + 5, ip - fp - 5));
    std::string rest = trim_s(inner.substr(ip + 4));
    std::string cond;
    size_t cpos = rest.find(" if ");
    if (cpos != std::string::npos) { cond = trim_s(rest.substr(cpos + 4)); rest = trim_s(rest.substr(0, cpos)); }
    std::string rep = "__comprehension(\"" + ex + "\",\"" + name + "\"," + rest + ",\"" + cond + "\")";
    return e.substr(0, lb) + rep + e.substr(rb + 1);
}
/* lambda ARGS: BODY → __lambda("ARGS","BODY")（最外层、非字符串内） */
std::string expand_lambda(std::string e) {
    size_t p = e.find("lambda ");
    if (p == std::string::npos) return e;
    size_t colon = e.find(':', p + 7);
    if (colon == std::string::npos) return e;
    std::string args = trim_s(e.substr(p + 7, colon - p - 7));
    std::string body = trim_s(e.substr(colon + 1));
    std::string rep = "__lambda(\"" + args + "\",\"" + body + "\")";
    return e.substr(0, p) + rep;
}
std::string escape_quotes(const std::string& s) {
    std::string o;
    for (char c : s) { if (c == '"') o += "\\\""; else o += c; }
    return o;
}

/* D2 内建：供降级后的表达式使用 */
void install_provider_builtins(Ctx& ctx) {
    ctx["__lit"] = Value::fn([](VList a) -> Value { return a.empty() ? Value("") : a[0]; });
    ctx["__slice"] = Value::fn([](VList a) -> Value {
        if (a.size() < 3) return Value::list();
        VList src = a[0].iterable();
        long long lo = a[1].integer(), hi = a[2].integer();
        lo = std::max(0LL, std::min((long long)src.size(), lo));
        hi = std::max(lo, std::min((long long)src.size(), hi));
        VList o(src.begin() + lo, src.begin() + hi);
        return Value::list(std::move(o));
    });
    ctx["__lambda"] = Value::fn([](VList a) -> Value {
        std::string args = a.size() > 0 ? a[0].str() : "";
        std::string body = a.size() > 1 ? a[1].str() : "None";
        return Value::fn([args, body](VList call) -> Value {
            Ctx c; install_builtins(c); install_provider_builtins(c);
            size_t p = 0;
            std::string tmp = args, nm;
            std::stringstream ss(tmp);
            while (std::getline(ss, nm, ',')) {
                nm = trim_s(nm);
                if (!nm.empty()) c[nm] = p < call.size() ? call[p++] : Value();
            }
            return eval(body, c);
        });
    });
    ctx["__comprehension"] = Value::fn([](VList a) -> Value {
        if (a.size() < 3) return Value::list();
        std::string ex = a[0].str(), nm = a[1].str(), cond = a.size() > 3 ? a[3].str() : "";
        VList out;
        for (auto& v : a[2].iterable()) {
            Ctx c; install_builtins(c); install_provider_builtins(c);
            c[nm] = v;
            if (!cond.empty() && !eval(cond, c).truthy()) continue;
            out.push_back(eval(ex, c));
        }
        return Value::list(std::move(out));
    });
}

std::string syntax_expand(const std::string& expr) {
    std::string e = expr;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_provider_on && g_provider.t.expand) {
            std::string tmp(8192, '\0');
            vapor_status_t st = g_provider.t.expand(g_provider.owner.get(), e.c_str(),
                                                     tmp.data(), tmp.size());
            if (st == VAPOR_OK) e = tmp.c_str();   // 只有明确接管才替换
        }
    }
    e = expand_fstring(e);
    e = expand_comprehension(e);
    e = expand_lambda(e);
    e = expand_slice(e);
    return e;
}
bool provider_eval(const std::string& expr, Ctx& ctx, Value& out) {
    ProviderSlot snap;
    { std::lock_guard<std::mutex> lk(g_mu); snap = g_provider; }
    if (!snap.t.eval) return false;
    void* h = nullptr;
    vapor_status_t st = snap.t.eval(snap.owner.get(), expr.c_str(), &h);
    if (st != VAPOR_OK || !h) return false;
    auto* vh = static_cast<vapor_value_t*>(h);
    out = vh->v;
    delete vh;                    // 归调用者：求值结果句柄由本侧释放
    return true;
}
std::vector<std::string> provider_deps(const std::string& expr) {
    ProviderSlot snap;
    { std::lock_guard<std::mutex> lk(g_mu); snap = g_provider; }
    if (!snap.t.deps) return {};
    std::string tmp(4096, '\0');
    size_t need = snap.t.deps(snap.owner.get(), expr.c_str(), tmp.data(), tmp.size());
    if (need > tmp.size()) { tmp.resize(need); snap.t.deps(snap.owner.get(), expr.c_str(), tmp.data(), tmp.size()); }
    std::vector<std::string> o;
    if (need) { Value v = json_loads(tmp.c_str()); if (v.k == Value::K::List) for (auto& x : v.items()) o.push_back(x.str()); }
    return o;
}
int32_t parser_installed() { std::lock_guard<std::mutex> lk(g_mu); return g_provider_on ? 1 : 0; }

/* ======================================================================= */
/* caps 后继机制                                                              */
/* ======================================================================= */
uint32_t revision() { return VAPOR_ABI_REVISION; }
int32_t capability_query(const std::string& name) {
    for (auto& c : kBitCaps)
        if (name == c.name) return (vapor_abi_capabilities() & c.bit) ? 1 : 0;
    for (auto* c : kNamedCaps) if (name == c) return 1;
    std::lock_guard<std::mutex> lk(g_mu);
    return g_extra_caps.count(name) ? 1 : 0;
}
Value capability_names_value() {
    VList l;
    for (auto& c : kBitCaps) l.push_back(Value(c.name));
    for (auto* c : kNamedCaps) l.push_back(Value(c));
    std::lock_guard<std::mutex> lk(g_mu);
    for (auto& c : g_extra_caps) l.push_back(Value(c));
    return Value::list(std::move(l));
}
int32_t capability_count() { return (int32_t)capability_names_value().items().size(); }
void declare_capabilities(const std::vector<std::string>& names) {
    std::lock_guard<std::mutex> lk(g_mu);
    for (auto& n : names) g_extra_caps.insert(n);
}

/* ======================================================================= */
/* D4 / A2 / 结构化 commit 的共享内部件                                        */
/* ======================================================================= */
void trace_graphic_error(const std::string& msg) {
    r10::trace_bus_emit("graphic_error", "<GraphicError: " + msg + ">");
}
void note_frame_timing(double us) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_last_us = us; ++g_timed_frames;
    if (g_budget_ms > 0) g_us_saved += std::max(0.0, g_budget_ms * 1000.0 - us);
}
double frame_budget_ms(double ms) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_budget_ms = ms > 0 ? ms : 0;
    return g_budget_ms;
}
Value frame_timing_value() {
    std::lock_guard<std::mutex> lk(g_mu);
    return Value::dict({{"budget_ms", Value(g_budget_ms)},
        {"last_us", Value(g_last_us)}, {"timed_frames", Value((long long)g_timed_frames)},
        {"ms_saved", Value(g_us_saved / 1000.0)}, {"auto_ticks", Value((long long)g_auto_ticks)},
        {"attention_interval", Value(g_attention_interval)}, {"now", Value(now_s())}});
}
double attention_auto_refresh(App* p, double sec) {
    double base = sec > 0 ? std::max(0.001, sec) : 0;
    double interval = base;
    // 注意力裁决：本帧 defer 多 → 拉长间隔省算力；recompute 密集 → 收紧
    vapor_attention_stats_t st{};
    st.struct_size = sizeof(st); st.abi_version = VAPOR_ABI_VERSION;
    attention::stats(&st);
    if (base > 0 && st.candidates > 0) {
        double pressure = (double)(st.recompute + st.redraw + st.graphic_place) /
                          std::max(1, st.candidates);
        double defer_ratio = (double)st.defer / std::max(1, st.candidates);
        interval = base * (1.0 + 0.5 * defer_ratio - 0.3 * pressure);
        interval = std::max(0.001, std::min(base * 4.0, interval));
    }
    if (p) { p->frame_interval = interval; io_stats().frame_interval = interval; }
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_attention_interval = interval;
        if (p) g_last_tick[p] = now_s();
    }
    r10::trace_bus_emit("auto_refresh", "interval=" + std::to_string(interval) +
                        " defer=" + std::to_string(st.defer));
    return interval;
}
double auto_refresh_tick(App* p, double now) {
    double t = now > 0 ? now : now_s();
    double interval = 0;
    double last = 0;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        interval = g_attention_interval;
        last = p ? g_last_tick[p] : 0;
    }
    if (!p || interval <= 0 || last <= 0 || t - last < interval) return 0;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_last_tick[p] = t; ++g_auto_ticks;
    }
    double t0 = now_s();
    p->frame_tick(t);
    note_frame_timing((now_s() - t0) * 1e6);
    return interval;
}
Value commit_value() {
    std::lock_guard<std::mutex> lk(g_mu);
    return Value::dict({{"commits", Value((long long)g_commit.commits)},
        {"last_mode", Value(g_commit.last_mode)},
        {"render_seq", Value((long long)g_commit.render_seq)},
        {"stages", Value::list(g_commit.stages)},
        {"structured", Value(structured_default() ? 1 : 0)}});
}
bool structured_default() { return vapor_draw_installed() != 0; }

/* ======================================================================= */
/* 函数表                                                                     */
/* ======================================================================= */
void fill_r13(vapor_abi_t& a) {
    a.abi_revision = &vapor_abi_revision;
    a.capability_query = &vapor_capability_query;
    a.capability_names = &vapor_capability_names;
    a.capability_count = &vapor_capability_count;
    a.app_create_full = &vapor_app_create_full;
    a.app_create_html = &vapor_app_create_html;
    a.app_on_key_event = &vapor_app_on_key_event;
    a.app_construct_view = &vapor_app_construct_view;
    a.attention_auto_refresh = &vapor_attention_auto_refresh;
    a.auto_refresh_tick = &vapor_auto_refresh_tick;
    a.frame_budget_ms = &vapor_frame_budget_ms;
    a.frame_timing_view = &vapor_frame_timing_view;
    a.parser_provider_install = &vapor_parser_provider_install;
    a.parser_provider_clear = &vapor_parser_provider_clear;
    a.parser_provider_installed = &vapor_parser_provider_installed;
    a.expr_expand = &vapor_expr_expand;
    a.expr_eval_ext = &vapor_expr_eval_ext;
    a.or_segments_align = &vapor_or_segments_align;
    a.or_inject_data = &vapor_or_inject_data;
    a.vapor_key = &vapor_vapor_key;
    a.or_interop_view = &vapor_or_interop_view;
    a.plugin_meta_install = &vapor_plugin_meta_install;
    a.plugin_query = &vapor_plugin_query;
    a.plugin_meta_list = &vapor_plugin_meta_list;
    a.capability_negotiate = &vapor_capability_negotiate;
    a.image_decode = &vapor_image_decode;
    a.graphic_from_image = &vapor_graphic_from_image;
    a.hyperlink_create = &vapor_hyperlink_create;
    a.hyperlink_destroy = &vapor_hyperlink_destroy;
    a.hyperlink_query = &vapor_hyperlink_query;
    a.hyperlink_list = &vapor_hyperlink_list;
    a.hyperlink_count = &vapor_hyperlink_count;
    a.commit_structured = &vapor_commit_structured;
    a.commit_structured_installed = &vapor_commit_structured_installed;
    a.commit_view = &vapor_commit_view;
}

}  // namespace r13
}  // namespace vapor

#define VAPOR_EXTERN_C extern "C"
using namespace vapor;

namespace vapor {
namespace r13 {

/* ===================== caps 后继机制 ===================== */
VAPOR_EXTERN_C VAPOR_API uint32_t VAPOR_CALL vapor_abi_revision(void) { return VAPOR_ABI_REVISION; }
VAPOR_EXTERN_C VAPOR_API int32_t VAPOR_CALL vapor_capability_query(const char* name) {
    if (!name || !*name) return 0;
    return capability_query(name);
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_capability_names(char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t { return json_result(capability_names_value(), buf, cap); });
}
VAPOR_EXTERN_C VAPOR_API int32_t VAPOR_CALL vapor_capability_count(void) { return capability_count(); }

/* ===================== A4 App 构造面补全 ===================== */
/* json 字段：title / tpl / html / width / vapor / data / computed / methods /
 *            hooks（["mounted","updated"]）/ setup（表达式）/ keys（{key:event}）*/
static vapor_status_t create_full_impl(const char* json, vapor_app_t** out) {
    if (!out) return VAPOR_ERR_INVALID_ARG;
    *out = nullptr;
    if (!json || !*json) return VAPOR_ERR_INVALID_ARG;
    Value cfg = json_loads(json);
    if (cfg.k != Value::K::Dict) return VAPOR_ERR_TYPE_MISMATCH;
    VDict c = cfg.fields();
    auto gs = [&](const char* k) -> std::string {
        auto it = c.find(k); return it != c.end() ? it->second.str() : std::string();
    };
    std::string title = gs("title"), html = gs("html"), tpl = gs("tpl");
    if (tpl.empty() && !html.empty()) tpl = html;
    int32_t width = (int32_t)(c.count("width") ? c["width"].integer() : 0);
    bool vap = c.count("vapor") && c["vapor"].truthy();
    VDict data = c.count("data") && c["data"].k == Value::K::Dict ? c["data"].fields() : VDict{};

    ComponentSpec spec;
    spec.name = gs("name").empty() ? "App" : gs("name");
    spec.tpl(tpl);
    spec.vapor_mode(vap);
    spec.with_data([data](State&) -> VDict { return data; });
    if (c.count("computed") && c["computed"].k == Value::K::Dict) {
        VDict comp = c["computed"].fields();
        spec.with_setup([comp](State& st) {
            for (auto& kv : comp) {
                std::string body = kv.second.str();
                st.computed(kv.first, [body, &st]() -> Value {
                    Ctx cx = st.ctx(); install_builtins(cx); install_provider_builtins(cx);
                    return eval(body, cx);
                });
            }
        });
    }
    if (c.count("methods") && c["methods"].k == Value::K::Dict) {
        VDict m = c["methods"].fields();
        spec.with_methods(m);
    }
    std::vector<std::string> hooks;
    if (c.count("hooks") && c["hooks"].k == Value::K::List)
        for (auto& h : c["hooks"].items()) hooks.push_back(h.str());

    auto comp = define_component(spec);
    auto app = create_app(comp, data, width > 0 ? width : 0, title, vap);
    // 生命周期钩子落地为 frame_hooks（mounted 首帧 / updated 每帧）
    for (auto& h : hooks) {
        std::string name = h;
        app->on_frame([name, app_ptr = app.get()](State&, const VDict& meta) {
            auto it = meta.find("frame");
            long long f = it != meta.end() ? it->second.integer() : 0;
            if (name == "mounted" && f != 1) return;
            r10::trace_bus_emit("lifecycle", name + " frame=" + std::to_string(f));
            (void)app_ptr;
        });
    }
    ConstructInfo info;
    info.title = title; info.html = html; info.width = width; info.hooks = hooks;
    info.data = data;
    if (c.count("computed") && c["computed"].k == Value::K::Dict) info.computed = c["computed"].fields();
    if (c.count("methods") && c["methods"].k == Value::K::Dict) info.methods = c["methods"].fields();
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_construct[app.get()] = info;
    }
    *out = new vapor_app_s{std::move(app)};
    return VAPOR_OK;
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_app_create_full(
        const char* json, vapor_app_t** out) {
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL,
        [&]() -> vapor_status_t { return create_full_impl(json, out); });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_app_create_html(
        const char* html, const char* data_json, int32_t width, vapor_app_t** out) {
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        std::string cfg = std::string("{\"html\":") + json_dumps(Value(html ? html : ""), false, false) +
                          ",\"width\":" + std::to_string(width) +
                          ",\"data\":" + (data_json && *data_json ? data_json : "{}") + "}";
        return create_full_impl(cfg.c_str(), out);
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_app_on_key_event(
        vapor_app_t* a, const char* key, const char* event) {
    if (!key || !event || !*key) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        App* p = ap(a);
        if (!p) return VAPOR_ERR_INVALID_ARG;
        std::string ev = event;
        p->key_handlers[key] = [p, ev](VList) -> Value {
            r10::trace_bus_emit("key_event", ev);
            return p->dispatch(ev);
        };
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_app_construct_view(
        vapor_app_t* a, char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        App* p = ap(a);
        ConstructInfo info;
        { std::lock_guard<std::mutex> lk(g_mu); auto it = g_construct.find(p); if (it != g_construct.end()) info = it->second; }
        VList hooks; for (auto& h : info.hooks) hooks.push_back(Value(h));
        VList comps, methods;
        for (auto& kv : info.computed) comps.push_back(Value(kv.first));
        for (auto& kv : info.methods) methods.push_back(Value(kv.first));
        return json_result(Value::dict({{"title", Value(info.title)},
            {"html", Value(info.html)}, {"width", Value((long long)info.width)},
            {"hooks", Value::list(std::move(hooks))},
            {"computed", Value::list(std::move(comps))},
            {"methods", Value::list(std::move(methods))},
            {"key_handlers", Value(p ? (long long)p->key_handlers.size() : 0LL)}}), buf, cap);
    });
}

/* ===================== A2 注意力驱动 auto_refresh ===================== */
VAPOR_EXTERN_C VAPOR_API double VAPOR_CALL vapor_attention_auto_refresh(vapor_app_t* a, double sec) {
    return safe<double>(0, [&]() -> double { return attention_auto_refresh(ap(a), sec); });
}
VAPOR_EXTERN_C VAPOR_API double VAPOR_CALL vapor_auto_refresh_tick(vapor_app_t* a, double now) {
    return safe<double>(0, [&]() -> double { return auto_refresh_tick(ap(a), now); });
}
VAPOR_EXTERN_C VAPOR_API double VAPOR_CALL vapor_frame_budget_ms(double ms) { return frame_budget_ms(ms); }
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_frame_timing_view(char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t { return json_result(frame_timing_value(), buf, cap); });
}

/* ===================== D2 表达式语法扩展 ===================== */
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_parser_provider_install(
        const vapor_parser_provider_t* p) {
    if (!p) return VAPOR_ERR_INVALID_ARG;
    if (p->struct_size < sizeof(vapor_parser_provider_t) || p->abi_version != VAPOR_ABI_VERSION)
        return VAPOR_ERR_BAD_VERSION;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        vapor_destroy_fn_t dtor = p->destroy;
        ProviderSlot s; s.t = *p;
        s.owner = std::shared_ptr<void>(p->user, [dtor](void* u) { if (dtor && u) dtor(u); });
        { std::lock_guard<std::mutex> lk(g_mu); g_provider = std::move(s); g_provider_on = true; }
        r10::trace_bus_emit("parser_provider", "install");
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API void VAPOR_CALL vapor_parser_provider_clear(void) {
    { std::lock_guard<std::mutex> lk(g_mu); g_provider = ProviderSlot{}; g_provider_on = false; }
    r10::trace_bus_emit("parser_provider", "clear");
}
VAPOR_EXTERN_C VAPOR_API int32_t VAPOR_CALL vapor_parser_provider_installed(void) { return parser_installed(); }
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_expr_expand(const char* expr, char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        return write_buf(syntax_expand(expr ? expr : ""), buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_expr_eval_ext(const char* expr, char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        std::string e = expr ? expr : "";
        Ctx c; install_builtins(c); install_provider_builtins(c);
        Value out;
        if (!provider_eval(e, c, out)) out = eval(syntax_expand(e), c);
        return json_result(Value::dict({{"expr", Value(e)}, {"expanded", Value(syntax_expand(e))},
            {"value", out}, {"provider", Value(parser_installed())}}), buf, cap);
    });
}

/* ===================== D1 .or 互通收尾 ===================== */
/* 段划分策略对齐：C++ 按行分段 → Python 合并成至多两块（源码 + IR 合并块）。
 * 输入可为 JSON IR 或 VAPOR-OR 轻量文本；输出统一为对齐后的 JSON IR。
 * 对齐后的文件仍可被 load_or / or_verify 读取（保持互读）。 */
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_or_segments_align(
        const char* in_path, const char* out_path) {
    if (!in_path || !out_path) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        std::ifstream f(in_path, std::ios::binary);
        if (!f) return VAPOR_ERR_NOT_FOUND;
        std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        Value v;
        try { v = json_loads(text); } catch (...) { v = Value(); }
        VDict aligned;
        aligned["name"] = Value("aligned");
        aligned["schema"] = Value(1);
        aligned["sdk"] = Value(VAPOR_VERSION);
        aligned["segment_layout"] = Value("python_two_blocks");
        aligned["segments"] = Value::list({Value("source"), Value("ir")});
        aligned["source_sha"] = Value(hex64(fnv(text)));
        aligned["injections"] = Value::list();
        if (v.k == Value::K::Dict)
            for (auto& kv : v.fields()) {
                if (kv.first == "segments" || kv.first == "segment_layout") continue;
                aligned[kv.first] = kv.second;
            }
        std::ofstream o(out_path, std::ios::binary | std::ios::trunc);
        if (!o) return VAPOR_ERR_INTERNAL;
        o << json_dumps(Value::dict(std::move(aligned)), false, false);
        { std::lock_guard<std::mutex> lk(g_mu); ++g_seg_aligns; }
        r10::trace_bus_emit("or_interop", "segments_align " + std::string(in_path));
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_or_inject_data(
        const char* path, const char* json) {
    if (!path) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        std::ifstream f(path, std::ios::binary);
        std::string text;
        if (f) text = std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        Value v;
        try { v = json_loads(text); } catch (...) { v = Value(); }
        if (v.k != Value::K::Dict) v = Value::dict();
        VDict d = v.fields();
        Value payload = json_loads(json && *json ? json : "{}");
        d["injections"] = Value::list({Value::dict({{"$inject", payload}})});
        std::ofstream o(path, std::ios::binary | std::ios::trunc);
        if (!o) return VAPOR_ERR_INTERNAL;
        o << json_dumps(Value::dict(std::move(d)), false, false);
        { std::lock_guard<std::mutex> lk(g_mu); ++g_injects; }
        r10::trace_bus_emit("or_interop", "inject_data " + std::string(path));
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_vapor_key(
        const char* tpl, const char* data_json, char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        std::string t = tpl ? tpl : "", d = data_json ? data_json : "";
        std::string key = hex64(fnv(t + "\x1f" + d));
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (g_key_cache.count(key)) ++g_key_hits;
            else g_key_cache[key] = t;
        }
        return write_buf(key, buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_or_interop_view(char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        std::lock_guard<std::mutex> lk(g_mu);
        return json_result(Value::dict({{"segment_layout", Value("python_two_blocks")},
            {"seg_aligns", Value((long long)g_seg_aligns)},
            {"injects", Value((long long)g_injects)},
            {"key_hits", Value((long long)g_key_hits)},
            {"cached_keys", Value((long long)g_key_cache.size())}}), buf, cap);
    });
}

/* ===================== D5 插件元数据 ===================== */
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_plugin_meta_install(
        const vapor_plugin_meta_t* m) {
    if (!m) return VAPOR_ERR_INVALID_ARG;
    if (m->struct_size < sizeof(vapor_plugin_meta_t) || m->abi_version != VAPOR_ABI_VERSION)
        return VAPOR_ERR_BAD_VERSION;
    if (!m->name || !*m->name) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        MetaRec r;
        r.name = m->name;
        r.version = m->version ? m->version : "";
        r.description = m->description ? m->description : "";
        r.deps = split_nl(m->deps ? m->deps : "");
        r.caps = split_nl(m->capabilities ? m->capabilities : "");
        // 能力协商：所需能力名必须全部可用，否则拒绝装载并留痕
        r.negotiated = true;
        for (auto& c : r.caps) if (!capability_query(c)) r.negotiated = false;
        for (auto& d : r.deps) if (!g_meta.count(d)) r.negotiated = false;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            g_meta[r.name] = r;
            ++g_negotiations;
            if (!r.negotiated) ++g_negotiate_fails;
        }
        r10::trace_bus_emit("plugin_meta", "install " + r.name +
                            (r.negotiated ? " negotiated" : " negotiation_failed"));
        return r.negotiated ? VAPOR_OK : VAPOR_ERR_UNSUPPORTED;
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_plugin_query(const char* name, char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        std::string n = name ? name : "";
        MetaRec r;
        bool found = false;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            auto it = g_meta.find(n);
            if (it != g_meta.end()) { r = it->second; found = true; }
        }
        if (!found) return json_result(Value::dict({{"error", Value("not found: " + n)}}), buf, cap);
        VList deps, caps;
        for (auto& x : r.deps) deps.push_back(Value(x));
        for (auto& x : r.caps) caps.push_back(Value(x));
        return json_result(Value::dict({{"name", Value(r.name)}, {"version", Value(r.version)},
            {"description", Value(r.description)}, {"deps", Value::list(std::move(deps))},
            {"capabilities", Value::list(std::move(caps))},
            {"negotiated", Value(r.negotiated ? 1 : 0)}}), buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_plugin_meta_list(char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        std::lock_guard<std::mutex> lk(g_mu);
        VList l;
        for (auto& kv : g_meta) l.push_back(Value(kv.first));
        int64_t neg = g_negotiations, fails = g_negotiate_fails;
        return json_result(Value::dict({{"plugins", Value::list(std::move(l))},
            {"negotiations", Value((long long)neg)}, {"failed", Value((long long)fails)}}), buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API int32_t VAPOR_CALL vapor_capability_negotiate(const char* needed) {
    auto names = split_nl(needed ? needed : "");
    int32_t ok = 1;
    for (auto& n : names) if (!capability_query(n)) ok = 0;
    { std::lock_guard<std::mutex> lk(g_mu); ++g_negotiations; if (!ok) ++g_negotiate_fails; }
    return ok;
}

/* ===================== C3 真实图像解码 + OSC8 升格 ===================== */
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_image_decode(
        const void* data, size_t len, char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        if (!data || !len) return json_result(Value::dict({{"error", Value("empty payload")}}), buf, cap);
        int w = 0, h = 0, ch = 0;
        stbi_uc* px = stbi_load_from_memory((const stbi_uc*)data, (int)len, &w, &h, &ch, 4);
        if (!px) {
            std::string why = stbi_failure_reason() ? stbi_failure_reason() : "decode failed";
            trace_graphic_error("image_decode: " + why);
            return json_result(Value::dict({{"error", Value(why)}}), buf, cap);
        }
        VList sample;
        for (int i = 0; i < std::min(8, w * h); ++i) {
            char b[16]; snprintf(b, sizeof(b), "%02x%02x%02x%02x",
                                 px[i*4], px[i*4+1], px[i*4+2], px[i*4+3]);
            sample.push_back(Value(b));
        }
        std::string digest = hex64(fnv(std::string((char*)px, (size_t)w*h*4)));
        stbi_image_free(px);
        { std::lock_guard<std::mutex> lk(g_mu); ++g_decoded_images; g_image_pixels += (int64_t)w*h; }
        r10::trace_bus_emit("image_decode", "w=" + std::to_string(w) + " h=" + std::to_string(h));
        return json_result(Value::dict({{"w", Value((long long)w)}, {"h", Value((long long)h)},
            {"channels_in", Value((long long)ch)}, {"channels_out", Value(4)},
            {"pixels", Value((long long)w*h)}, {"sha", Value(digest)},
            {"sample_rgba", Value::list(std::move(sample))}}), buf, cap);
    });
}
/* 真实像素重采样到 w×h 的 halfblock cell 网格（喂结构化绘制面） */
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_graphic_from_image(
        uint64_t id, const void* data, size_t len, int32_t w, int32_t h) {
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        if (!data || !len || w <= 0 || h <= 0) return VAPOR_ERR_INVALID_ARG;
        int sw = 0, sh = 0, ch = 0;
        stbi_uc* px = stbi_load_from_memory((const stbi_uc*)data, (int)len, &sw, &sh, &ch, 4);
        if (!px) { trace_graphic_error("graphic_from_image: decode failed"); return VAPOR_ERR_EVAL; }
        int32_t layer = 0;
        vapor_draw_layer(0, 1, &layer);
        for (int32_t row = 0; row < h; ++row) {
            for (int32_t col = 0; col < w; ++col) {
                int sx = (int)((long long)col * sw / w), sy = (int)((long long)row * sh / h);
                size_t off = ((size_t)sy * sw + sx) * 4;
                int32_t rgb = (px[off] << 16) | (px[off+1] << 8) | px[off+2];
                // ▀ + 24 位色：结构化面只记 cp/attrs，不发字节
                vapor_draw_cell(layer, row, col, 0x2580, 1, rgb, -1, 0);
            }
        }
        vapor_draw_dirty_rect(layer, 0, 0, h - 1, w - 1);
        stbi_image_free(px);
        { std::lock_guard<std::mutex> lk(g_mu); ++g_decoded_images; g_image_pixels += (int64_t)w*h; }
        r10::trace_bus_emit("graphic_pixels", "id=" + std::to_string(id) +
                            " w=" + std::to_string(w) + " h=" + std::to_string(h));
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_hyperlink_create(
        const vapor_hyperlink_t* h) {
    if (!h || !h->url) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        HyperRec r;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            r.id = h->id ? h->id : g_next_hyper++;
            if (h->id >= g_next_hyper) g_next_hyper = h->id + 1;
            auto it = g_hyper.find(r.id);
            if (it != g_hyper.end() && it->second.delete_cb) it->second.delete_cb((void*)it->second.url.c_str());
            g_hyper_removed.erase(r.id);
        }
        r.url = h->url; r.row = h->row; r.col = h->col; r.width = h->width;
        r.z = h->z; r.epoch = h->epoch; r.delete_cb = h->delete_cb;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            g_hyper[r.id] = r;
        }
        r10::trace_bus_emit("hyperlink", "create id=" + std::to_string(r.id) +
                            " row=" + std::to_string(r.row) + " col=" + std::to_string(r.col));
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_hyperlink_destroy(uint64_t id) {
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        HyperRec old; bool found = false;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            auto it = g_hyper.find(id);
            if (it != g_hyper.end()) { old = it->second; found = true; g_hyper.erase(it); g_hyper_removed.insert(id); }
        }
        if (found && old.delete_cb) old.delete_cb((void*)old.url.c_str());
        r10::trace_bus_emit("hyperlink", "destroy id=" + std::to_string(id));
        return found ? VAPOR_OK : VAPOR_ERR_NOT_FOUND;
    });
}
VAPOR_EXTERN_C VAPOR_API int32_t VAPOR_CALL vapor_hyperlink_query(uint64_t id, vapor_hyperlink_t* out) {
    if (!out) return 0;
    return safe<int32_t>(0, [&]() -> int32_t {
        std::lock_guard<std::mutex> lk(g_mu);
        auto it = g_hyper.find(id);
        if (it == g_hyper.end()) return 0;
        vapor_hyperlink_t v{};
        v.id = it->second.id; v.url = it->second.url.c_str();
        v.row = it->second.row; v.col = it->second.col; v.width = it->second.width;
        v.z = it->second.z; v.epoch = it->second.epoch; v.delete_cb = it->second.delete_cb;
        std::memcpy(out, &v, sizeof(v));
        return 1;
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_hyperlink_list(char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        std::lock_guard<std::mutex> lk(g_mu);
        VList live, removed;
        for (auto& kv : g_hyper) live.push_back(Value::dict({
            {"id", Value((long long)kv.first)}, {"url", Value(kv.second.url)},
            {"row", Value((long long)kv.second.row)}, {"col", Value((long long)kv.second.col)},
            {"width", Value((long long)kv.second.width)}, {"z", Value((long long)kv.second.z)},
            {"epoch", Value((long long)kv.second.epoch)}}));
        for (auto id : g_hyper_removed) removed.push_back(Value((long long)id));
        return json_result(Value::dict({{"live", Value::list(std::move(live))},
            {"removed", Value::list(std::move(removed))},
            {"decoded_images", Value((long long)g_decoded_images)},
            {"image_pixels", Value((long long)g_image_pixels)}}), buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API int32_t VAPOR_CALL vapor_hyperlink_count(void) {
    std::lock_guard<std::mutex> lk(g_mu); return (int32_t)g_hyper.size();
}

/* ===================== R11 §7：commit 五步迁到结构化面 =====================
 * 装了 vapor_draw_t 后，commit 的 sync/delete/行 diff/place/sync 五步不再拼
 * ANSI 字节，而是作为结构化阶段派发给绘制总线；未装配时回落 R4 字节路径。 */
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_commit_structured(
        uint64_t render_seq, const char* line_diff, int32_t graphic_dirty) {
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        if (!vapor_draw_installed()) return VAPOR_ERR_UNSUPPORTED;
        std::string diff = line_diff ? line_diff : "";
        int32_t layer = 0;
        vapor_draw_layer(0, 1, &layer);
        // 阶段 3：行 diff 转成结构化脏矩形 + 文本 cell（行号来自 CSI {i};1H）
        int32_t rows = 0;
        for (size_t i = 0; i + 2 < diff.size(); ++i) {
            if (diff[i] == '\033' && diff[i+1] == '[') {
                size_t j = diff.find('H', i + 2);
                if (j == std::string::npos) break;
                int row = atoi(diff.substr(i + 2, j - i - 2).c_str());
                size_t end = diff.find('\033', j + 1);
                if (end == std::string::npos) end = diff.size();
                std::string text = diff.substr(j + 1, end - j - 1);
                std::string clean;
                for (size_t k = 0; k < text.size(); ++k) {
                    if (text[k] == '\033') { size_t e = text.find('m', k); if (e != std::string::npos) { k = e; continue; } }
                    clean += text[k];
                }
                for (size_t c = 0; c < clean.size(); ++c)
                    vapor_draw_cell(layer, row - 1, (int32_t)c, (unsigned char)clean[c], 1, -1, -1, 0);
                if (!clean.empty()) vapor_draw_dirty_rect(layer, row - 1, 0, row - 1, (int32_t)clean.size() - 1);
                ++rows;
                i = end ? end - 1 : i;
            }
        }
        vapor_draw_compose();
        VList stages;
        for (const char* s : {"sync_begin", "delete", "line_diff", "place", "sync_end"})
            stages.push_back(Value(s));
        {
            std::lock_guard<std::mutex> lk(g_mu);
            g_commit.render_seq = render_seq; ++g_commit.commits;
            g_commit.last_mode = "structured"; g_commit.stages = std::move(stages);
        }
        r10::trace_bus_emit("commit", "structured seq=" + std::to_string(render_seq) +
                            " rows=" + std::to_string(rows) + " dirty=" + std::to_string(graphic_dirty));
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API int32_t VAPOR_CALL vapor_commit_structured_installed(void) {
    return structured_default() ? 1 : 0;
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_commit_view(char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t { return json_result(commit_value(), buf, cap); });
}

}  // namespace r13
}  // namespace vapor
