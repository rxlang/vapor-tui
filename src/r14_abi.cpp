// -*- coding: utf-8 -*-
// Vapor C++ — r14_abi.cpp
// R14：动画时间轴 / 页面栈与 store / CSS 语义 / 跨文件模块系统。
//
// 设计要点：
//  * 动画 tick 只把「活动轨道的 target」塞进 attention 脏集合，其余组件靠
//    attention 原有的 weight<=0 SKIP 与 defer_carry/budget 裁决，整屏不被拖死。
//  * 动画插值同时落地到 R5 属性 span 与 R11 结构化 cell（halfblock 降级），
//    CSS 类规则提供主题色/状态/降级策略，三者共用一次 tick 的产物。
//  * 页面栈用 attention::set_page_scope 做白名单，非当前页候选自动降权/SKIP；
//    keep-alive 保留 store、帧快照与 focus owner，返回时恢复焦点。
//  * 模块系统按 module::symbol 隔离，只有显式 imports + exports 交集可见。
#include "vapor/r14_ext.hpp"
#include "vapor/attr_ext.hpp"
#include "vapor/attention_ext.hpp"
#include "vapor/expr_abi.h"
#include "vapor/host_ext.hpp"
#include "vapor/json_ir.hpp"
#include "vapor/r10_ext.hpp"
#include "vapor/r13_ext.hpp"
#include "vapor/util.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace vapor {
namespace ext { void set_error(const std::string& s); }
}

#define VAPOR_EXTERN_C extern "C"

namespace vapor {
namespace r14 {
namespace {

template <class R, class F>
R safe(R fallback, F&& fn) noexcept {
    try { return fn(); }
    catch (const std::exception& e) { ext::set_error(e.what()); return fallback; }
    catch (...) { ext::set_error("unknown C++ exception"); return fallback; }
}
size_t put(const std::string& s, char* buf, size_t cap) {
    size_t need = s.size() + 1;
    if (buf && cap > 0) {
        size_t n = std::min(cap - 1, s.size());
        if (n) std::memcpy(buf, s.data(), n);
        buf[n] = '\0';
    }
    return need;
}
size_t jput(const Value& v, char* buf, size_t cap) {
    return put(json_dumps(v, false, false), buf, cap);
}
std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b-1] == ' ' || s[b-1] == '\t' || s[b-1] == '\r' || s[b-1] == '\n')) --b;
    return s.substr(a, b - a);
}
std::vector<std::string> split_any(const std::string& s, const std::string& seps) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        size_t j = s.find_first_of(seps, i);
        if (j == std::string::npos) { out.push_back(s.substr(i)); break; }
        if (j > i) out.push_back(s.substr(i, j - i));
        i = j + 1;
    }
    return out;
}
std::set<std::string> to_set(const std::string& s) {
    std::set<std::string> out;
    for (auto& p : split_any(s, ",\n\r\t")) {
        std::string t = trim(p);
        if (!t.empty()) out.insert(t);
    }
    return out;
}
void cs(char* dst, size_t cap, const std::string& v) {
    if (!dst || !cap) return;
    size_t n = std::min(cap - 1, v.size());
    if (n) std::memcpy(dst, v.data(), n);
    dst[n] = '\0';
}
double num(const Value& v, double dflt = 0) {
    if (v.k == Value::K::Int) return (double)v.i;
    if (v.k == Value::K::Real) return v.r;
    if (v.k == Value::K::Bool) return v.b ? 1 : 0;
    if (v.k == Value::K::Str) { try { return std::stod(v.s); } catch (...) {} }
    return dflt;
}
std::string str(const Value& v, const std::string& dflt = "") {
    if (v.k == Value::K::Str) return v.s;
    if (v.k == Value::K::None) return dflt;
    return v.str();
}
const Value* field(const Value& v, const std::string& k) {
    if (v.k != Value::K::Dict) return nullptr;
    auto it = v.fields().find(k);
    return it == v.fields().end() ? nullptr : &it->second;
}

std::mutex g_mu;

/* ===================== 动画 ===================== */
struct Anim {
    vapor_anim_t d{};
    bool running = false, done = false;
    double t0 = 0, value = 0, now = 0;
    int32_t cycles = 0;
};
std::map<std::string, Anim> g_anims;     // key = "<module>::<name>" 或 "<name>"
int64_t g_repeats = 0, g_frames = 0, g_spans = 0, g_cells = 0;
int32_t g_active = 0, g_dirty_tags = 0;
double g_now = 0;
uint64_t g_last_seq = 0;
std::set<std::string> g_anim_tags;       // 本帧活动 target 脏集合
int32_t g_anim_layer = -1;

/* ===================== 页面栈 ===================== */
struct Page {
    vapor_page_t d{};
    VDict store;
    std::string focus;                   // 切走时保存
    std::string frame;                   // keep-alive 帧快照
    bool has_frame = false;
};
std::vector<Page> g_stack;
std::map<std::string, Page> g_keep;      // keep-alive 缓存（切走再回来状态还在）
std::map<std::string, VDict> g_stores;   // 页面级 store（非 keep-alive 也按页名隔离）
int32_t g_push = 0, g_pop = 0, g_back = 0, g_focus_restored = 0;
std::string g_active_page;

/* ===================== CSS 语义 ===================== */
struct Rule {
    std::string module, selector, cls, attr, state;
    std::map<std::string, std::string> props;
};
std::vector<Rule> g_rules;
std::map<std::string, std::string> g_vars;                    // 全局变量
std::map<std::string, std::map<std::string, std::string>> g_themes;
std::string g_theme = "default";
int32_t g_css_queries = 0, g_css_extends = 0;

/* ===================== 模块系统 ===================== */
struct Module {
    std::string name, path;
    std::set<std::string> imports;                            // 已授权导入的模块名
    std::map<std::string, std::set<std::string>> grants;      // from -> 允许的符号（"*" 全放行）
    std::set<std::string> exports;
    bool export_all = false;
    std::map<std::string, Value> symbols;                    // "css:.btn" -> {...}
};
std::map<std::string, Module> g_mods;
int64_t g_resolves = 0, g_denied = 0;

/* -------------------------------------------------------------------------- */
double now_s() { double t = 0; if (!hostabi::io_now(t)) t = 0; return t; }

void trace(const std::string& source, const std::string& msg) {
    r10::trace_bus_emit(source, msg);
}

/* CSS 变量解析：$name → 主题变量 → 全局变量；#rrggbb 原样 */
std::string resolve_var(const std::string& raw) {
    std::string v = trim(raw);
    if (!v.empty() && v[0] == '$') {
        std::string n = v.substr(1);
        auto t = g_themes.find(g_theme);
        if (t != g_themes.end()) {
            auto it = t->second.find(n);
            if (it != t->second.end()) return it->second;
        }
        auto it = g_vars.find(n);
        if (it != g_vars.end()) return it->second;
    }
    return v;
}
int32_t color_of(const std::string& raw) {
    std::string v = resolve_var(raw);
    if (v.size() >= 2 && v[0] == '#') {
        try { return (int32_t)std::stoul(v.substr(1), nullptr, 16) & 0xFFFFFF; }
        catch (...) {}
    }
    try { return (int32_t)std::stol(v); } catch (...) { return -1; }
}
int32_t bits_of_props(const std::map<std::string, std::string>& props) {
    vapor_attr_bits_t bits = 0;
    static const char* kKnown[] = {"bold","dim","blink","underline","italic","reverse","strike","hidden"};
    for (auto& k : kKnown) {
        auto it = props.find(k);
        if (it != props.end() && (it->second == "1" || it->second == "true" || it->second == "on"))
            bits |= attr::bit_of(k);
    }
    return (int32_t)bits;
}

/* ---- CSS 文本解析（css 语义，api 可不同） --------------------------------- */
void add_props(const std::string& body, std::map<std::string, std::string>& props) {
    for (auto& part : split_any(body, ";\n")) {
        std::string t = trim(part);
        if (t.empty()) continue;
        size_t c = t.find('=');
        if (c == std::string::npos) c = t.find(':');
        std::string k, v;
        if (c != std::string::npos) { k = trim(t.substr(0, c)); v = trim(t.substr(c+1)); }
        else { k = t; v = "1"; }
        if (!k.empty()) props[k] = resolve_var(v);
    }
}
void parse_css(const std::string& module, const std::string& text,
               std::vector<Rule>& out, std::set<std::string>& imports) {
    std::string line;
    std::istringstream in(text);
    std::string pending_selector, pending_theme;
    std::map<std::string, std::string> pending_props;
    auto flush = [&]() {
        if (pending_selector.empty()) return;
        Rule r; r.module = module; r.selector = pending_selector;
        r.props = pending_props;
        /* 拆 .class / [attr] / :state / #id */
        size_t p = 0;
        while (p < pending_selector.size()) {
            char c = pending_selector[p];
            if (c == '[') {
                size_t e = pending_selector.find(']', p);
                if (e != std::string::npos) { r.attr = pending_selector.substr(p+1, e-p-1); p = e+1; }
                else break;
            } else if (c == '.' || c == ':' || c == '#') {
                size_t e = pending_selector.find_first_of("[:.#", p+1);
                std::string part = pending_selector.substr(p+1, e == std::string::npos ? e : e-p-1);
                if (c == ':') r.state = part;
                else r.cls = (c == '#' ? "#" : "") + part;
                if (e == std::string::npos) break;
                p = e;
            } else ++p;
        }
        out.push_back(r);
        pending_selector.clear(); pending_props.clear();
    };
    while (std::getline(in, line)) {
        std::string l = trim(line);
        if (l.empty() || l.rfind("//",0)==0 || l.rfind("/*",0)==0 || l.rfind("*",0)==0) continue;
        if (l.rfind("@use", 0) == 0 || l.rfind("@import", 0) == 0) {
            std::string arg = trim(l.substr(l.find(' ')));
            if (!arg.empty() && arg.back() == ';') arg.pop_back();
            for (auto& m : split_any(arg, ",; \t\"")) { std::string t = trim(m); if (!t.empty()) imports.insert(t); }
            continue;
        }
        if (l.rfind("@theme", 0) == 0) {
            flush();
            size_t sp = l.find(' '), br = l.find('{');
            pending_theme = trim(l.substr(sp, br == std::string::npos ? br : br-sp));
            /* 单行 @theme name { $var: v; $var2: v2; } */
            if (br != std::string::npos) {
                size_t er = l.find('}', br);
                std::string body = l.substr(br+1, er == std::string::npos ? er : er-br-1);
                for (auto& part : split_any(body, ";\n")) {
                    std::string t = trim(part);
                    if (t.rfind("$",0) != 0) continue;
                    size_t c = t.find(':'); if (c == std::string::npos) c = t.find('=');
                    if (c == std::string::npos) continue;
                    std::string k = trim(t.substr(1, c-1)), v = trim(t.substr(c+1));
                    g_themes[pending_theme][k] = resolve_var(v);
                }
            }
            continue;
        }
        if (l.rfind("@extend", 0) == 0) {
            std::string base = trim(l.substr(7));
            if (!base.empty() && base.back() == ';') base.pop_back();
            for (auto& r : out) if (r.selector == base) {
                for (auto& kv : r.props) if (!pending_props.count(kv.first)) pending_props[kv.first] = kv.second;
                ++g_css_extends;
            }
            continue;
        }
        if (l.rfind("$", 0) == 0 && l.find('{') == std::string::npos) {
            size_t c = l.find(':'); if (c == std::string::npos) c = l.find('=');
            if (c == std::string::npos) continue;
            std::string k = trim(l.substr(1, c-1)), v = trim(l.substr(c+1));
            if (!v.empty() && v.back() == ';') v.pop_back();
            if (!pending_theme.empty()) g_themes[pending_theme][k] = resolve_var(v);
            else g_vars[k] = resolve_var(v);
            continue;
        }
        if (l == "}" || l == "};") { flush(); pending_theme.clear(); continue; }
        size_t br = l.find('{');
        if (br != std::string::npos) {
            flush();
            pending_selector = trim(l.substr(0, br));
            size_t er = l.find('}', br);
            if (er != std::string::npos) {
                add_props(l.substr(br+1, er-br-1), pending_props);   /* 单行规则 */
                flush();
            }
            continue;
        }
        /* 多行规则体里的 k=v; 行 */
        size_t c = l.find('='); if (c == std::string::npos) c = l.find(':');
        if (c != std::string::npos) {
            std::string k = trim(l.substr(0, c)), v = trim(l.substr(c+1));
            if (!v.empty() && v.back() == ';') v.pop_back();
            if (!k.empty()) pending_props[k] = resolve_var(v);
        }
    }
    flush();
}

/* ---- 动画插值 ------------------------------------------------------------ */
double easing_at(int32_t easing, double p, double stiffness, double damping) {
    p = std::max(0.0, std::min(1.0, p));
    switch (easing) {
        case VAPOR_EASE_IN:     return p * p;
        case VAPOR_EASE_OUT:    return 1.0 - (1.0-p)*(1.0-p);
        case VAPOR_EASE_IN_OUT: return p < .5 ? 2*p*p : 1.0 - std::pow(-2*p+2, 2)/2;
        case VAPOR_EASE_BOUNCE: {
            double x = p, a = 1.0 - std::fabs(std::sin(x * 3.5 * 3.14159265358979)) * std::exp(-4.0*x);
            return std::max(0.0, std::min(1.0, a));
        }
        case VAPOR_EASE_SPRING: {
            double k = stiffness > 0 ? stiffness : 120.0;
            double c = damping > 0 ? damping : 12.0;
            double w = std::sqrt(k / 50.0);
            double z = c / (2.0 * std::sqrt(k * 50.0));
            if (z >= 1.0) return 1.0 - std::exp(-6.0*w*p) * (1.0 + 6.0*w*p);
            double wd = w * std::sqrt(1.0 - z*z);
            return 1.0 - std::exp(-z*w*6.0*p) * std::cos(wd*6.0*p);
        }
        default: return p;
    }
}

/* 一次 tick 的产物：活动 target 脏集合 + 属性 span + 结构化 cell（图形降级） */
void apply_frame(const std::vector<std::string>& active_targets,
                 const std::map<std::string, Anim>& anims) {
    bool css_on = !g_rules.empty();
    for (auto& tag : active_targets) {
        /* 1) R5 属性 span 跟随：进度条/光标闪/颜色渐变都由同名 tag 命中 */
        vapor_attr_span_t span{};
        span.struct_size = sizeof(span); span.abi_version = VAPOR_ABI_VERSION;
        span.row = 1; span.col = 1; span.w = 1; span.epoch = g_frames;
        cs(span.tag, sizeof(span.tag), tag);
        /* 找该 tag 的 CSS 规则合并属性位（状态无关的部分） */
        std::map<std::string, std::string> props;
        if (css_on) for (auto& r : g_rules)
            if (r.cls == tag || r.selector == tag || ("." + r.cls) == tag)
                for (auto& kv : r.props) props[kv.first] = kv.second;
        span.bits = (vapor_attr_bits_t)bits_of_props(props);
        /* 动画属性驱动 span 几何：progress/width/x/y */
        for (auto& kv : anims) {
            const Anim& a = kv.second;
            if (!a.running || std::string(a.d.target) != tag) continue;
            std::string pr = a.d.prop;
            if (pr == "progress" || pr == "width") span.w = std::max(1, (int32_t)std::lround(a.value));
            else if (pr == "x" || pr == "col") span.col = std::max(1, (int32_t)std::lround(a.value));
            else if (pr == "y" || pr == "row") span.row = std::max(1, (int32_t)std::lround(a.value));
            else if (pr == "blink" || pr == "bold" || pr == "dim") {
                if (std::fmod(a.value, 2.0) >= 1.0) span.bits |= (vapor_attr_bits_t)attr::bit_of(pr);
            }
        }
        attr::place_live(span);
        ++g_spans;

        /* 2) R11 结构化面：halfblock ▀ + 24 位色，颜色渐变/面板滑入的统一降级 */
        if (g_anim_layer >= 0) {
            int32_t row = span.row - 1, col = span.col - 1;
            int32_t fg = -1, bg = -1;
            auto pc = props.find("color"), pb = props.find("bg");
            if (pc != props.end()) fg = color_of(pc->second);
            if (pb != props.end()) bg = color_of(pb->second);
            for (auto& kv : anims) {
                const Anim& a = kv.second;
                if (!a.running || std::string(a.d.target) != tag) continue;
                if (std::string(a.d.prop) == "color" || std::string(a.d.prop) == "opacity") {
                    int32_t v = (int32_t)std::lround(std::max(0.0, std::min(1.0, a.value)) * 255.0);
                    fg = (v << 16) | (v << 8) | v;
                }
            }
            if (vapor_draw_cell(g_anim_layer, row, col, 0x2580 /* ▀ */, 1, fg, bg,
                                (uint32_t)span.bits) == VAPOR_OK) ++g_cells;
            vapor_draw_dirty_rect(g_anim_layer, row, col, row, col + span.w);
        }
    }
}

}  // namespace

/* ===================== 供引擎接入 ===================== */
void note_anim_dirty() {
    if (g_anim_tags.empty()) return;
    attention::note_anim_tags(std::vector<std::string>(g_anim_tags.begin(), g_anim_tags.end()));
}
std::string active_page() { std::lock_guard<std::mutex> lk(g_mu); return g_active_page; }
std::vector<std::string> active_tags() {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<std::string> out;
    if (!g_active_page.empty()) out.push_back(g_active_page);
    /* 当前页注册的组件/tag 由 page_view 与模块符号共同决定，这里给动画 target 白名单 */
    for (auto& t : g_anim_tags) out.push_back(t);
    return out;
}
bool scope_active() {
    std::lock_guard<std::mutex> lk(g_mu);
    return !g_active_page.empty();
}
void frame_begin(uint64_t render_seq) {
    /* 默认关闭：既无活动动画也无页面栈时零开销 */
    bool any = false;
    { std::lock_guard<std::mutex> lk(g_mu);
      for (auto& kv : g_anims) if (kv.second.running) { any = true; break; } }
    if (!any) return;
    /* 合成时间轴（宿主用 anim_tick 显式驱动帧）时不要自动用墙钟 tick，
       否则会把测试/回放的确定性时间轴一把冲掉。 */
    { std::lock_guard<std::mutex> lk(g_mu);
      if (g_now > 0 && g_now < 1e9) return; }
    double t = now_s();
    vapor_anim_tick(t, render_seq);   // 声明已在 expr_abi.h
}

/* ===================== 函数表 ===================== */
void fill_r14(vapor_abi_t& a) {
    a.anim_create = &vapor_anim_create;       a.anim_destroy = &vapor_anim_destroy;
    a.anim_list = &vapor_anim_list;           a.anim_count = &vapor_anim_count;
    a.anim_start = &vapor_anim_start;         a.anim_stop = &vapor_anim_stop;
    a.anim_tick = &vapor_anim_tick;           a.anim_value = &vapor_anim_value;
    a.anim_stats = &vapor_anim_stats;
    a.page_push = &vapor_page_push;           a.page_pop = &vapor_page_pop;
    a.page_back = &vapor_page_back;           a.page_replace = &vapor_page_replace;
    a.page_current = &vapor_page_current;     a.page_list = &vapor_page_list;
    a.page_depth = &vapor_page_depth;         a.page_store_set = &vapor_page_store_set;
    a.page_store_get = &vapor_page_store_get; a.page_view = &vapor_page_view;
    a.css_load = &vapor_css_load;             a.css_rule_add = &vapor_css_rule_add;
    a.css_query = &vapor_css_query;           a.css_theme = &vapor_css_theme;
    a.css_classes = &vapor_css_classes;       a.css_view = &vapor_css_view;
    a.css_clear = &vapor_css_clear;
    a.module_load_file = &vapor_module_load_file; a.module_load = &vapor_module_load;
    a.module_import = &vapor_module_import;   a.module_export = &vapor_module_export;
    a.module_resolve = &vapor_module_resolve; a.module_symbols = &vapor_module_symbols;
    a.module_view = &vapor_module_view;       a.module_clear = &vapor_module_clear;
}
uint32_t revision() { return 14; }
std::vector<std::string> capability_names() {
    return {"animation_timeline", "spring_easing", "anim_dirty_set", "page_stack",
            "page_keep_alive", "page_store", "page_attention_scope", "css_classes",
            "css_theme", "css_state", "css_graphic_fallback", "modules",
            "module_import_export", "cross_file_css", "cross_file_anim",
            "cross_file_pages", "cross_file_templates"};
}

/* ========================================================================== */
/* 动画 API                                                                    */
/* ========================================================================== */
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_anim_create(const vapor_anim_t* a) {
    if (!a || !a->name[0] || !a->target[0]) return VAPOR_ERR_INVALID_ARG;
    if (a->struct_size < sizeof(vapor_anim_t) || a->abi_version != VAPOR_ABI_VERSION)
        return VAPOR_ERR_BAD_VERSION;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        std::lock_guard<std::mutex> lk(g_mu);
        std::string key = a->module[0] ? std::string(a->module) + "::" + a->name : a->name;
        if (g_anims.count(key)) return VAPOR_ERR_ALREADY_EXISTS;
        Anim an; an.d = *a; an.value = a->from;
        g_anims[key] = an;
        trace("anim", "create " + key + " ease=" + std::to_string(a->easing));
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_anim_destroy(const char* name) {
    if (!name) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        std::lock_guard<std::mutex> lk(g_mu);
        auto it = g_anims.find(name);
        if (it != g_anims.end()) { g_anims.erase(it); return VAPOR_OK; }
        for (auto it2 = g_anims.begin(); it2 != g_anims.end(); ++it2)
            if (std::string(it2->second.d.name) == name) { g_anims.erase(it2); return VAPOR_OK; }
        return VAPOR_ERR_NOT_FOUND;
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_anim_list(char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        std::lock_guard<std::mutex> lk(g_mu);
        VList l;
        for (auto& kv : g_anims) {
            const vapor_anim_t& d = kv.second.d;
            l.push_back(Value::dict({{"name", Value(std::string(d.name))},
                {"target", Value(std::string(d.target))}, {"prop", Value(std::string(d.prop))},
                {"easing", Value((long long)d.easing)}, {"duration_ms", Value(d.duration_ms)},
                {"delay_ms", Value(d.delay_ms)}, {"repeat", Value((long long)d.repeat)},
                {"module", Value(std::string(d.module))},
                {"running", Value(kv.second.running ? 1 : 0)},
                {"value", Value(kv.second.value)}}));
        }
        return jput(Value::list(std::move(l)), buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API int32_t VAPOR_CALL vapor_anim_count(void) {
    std::lock_guard<std::mutex> lk(g_mu); return (int32_t)g_anims.size();
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_anim_start(const char* name, double now) {
    if (!name) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        std::lock_guard<std::mutex> lk(g_mu);
        auto it = g_anims.find(name);
        if (it == g_anims.end())
            for (auto it2 = g_anims.begin(); it2 != g_anims.end(); ++it2)
                if (std::string(it2->second.d.name) == name) { it = it2; break; }
        if (it == g_anims.end()) return VAPOR_ERR_NOT_FOUND;
        Anim& a = it->second;
        a.running = true; a.done = false; a.cycles = 0;
        a.t0 = now > 0 ? now : now_s();
        if (a.t0 > 0 && a.t0 < 1e9) g_now = a.t0;
        a.value = a.d.from;
        trace("anim", "start " + std::string(name));
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_anim_stop(const char* name) {
    if (!name) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        std::lock_guard<std::mutex> lk(g_mu);
        auto it = g_anims.find(name);
        if (it == g_anims.end()) return VAPOR_ERR_NOT_FOUND;
        it->second.running = false; return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_anim_tick(double now, uint64_t render_seq) {
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        std::map<std::string, Anim> snap;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (render_seq && g_last_seq == render_seq) return VAPOR_OK;   // 同帧幂等
            g_last_seq = render_seq;
            double t = now > 0 ? now : now_s();
            g_now = t; ++g_frames;
            std::set<std::string> tags;
            int32_t active = 0;
            for (auto& kv : g_anims) {
                Anim& a = kv.second;
                if (!a.running) continue;
                double dur = a.d.duration_ms > 0 ? a.d.duration_ms : 1000.0;
                double el = (t - a.t0) * 1000.0 - (a.cycles == 0 ? a.d.delay_ms : 0.0);
                if (el < 0) { a.value = a.d.from; continue; }
                double p = el / dur;
                if (p >= 1.0) {
                    bool again = a.d.repeat < 0 || a.cycles < a.d.repeat;
                    if (again) {
                        ++a.cycles; ++g_repeats; a.t0 = t;
                        p = 0.0;
                    } else {
                        a.value = a.d.to; a.running = false; a.done = true;
                        continue;
                    }
                }
                double e = easing_at(a.d.easing, p, a.d.spring_stiffness, a.d.spring_damping);
                a.value = a.d.from + (a.d.to - a.d.from) * e;
                a.now = t;
                ++active;
                tags.insert(a.d.target);
            }
            g_active = active;
            g_anim_tags = tags;
            g_dirty_tags = (int32_t)tags.size();
            snap = g_anims;
        }
        /* 锁外：注入 attention 脏集合 + 落地 span/cell（回调可重入 vapor_*） */
        if (!g_anim_tags.empty()) {
            if (g_anim_layer < 0) {
                int32_t layer = 0;
                if (vapor_draw_layer(50, 1, &layer) == VAPOR_OK) g_anim_layer = layer;
            }
            attention::note_anim_tags(std::vector<std::string>(g_anim_tags.begin(), g_anim_tags.end()));
            apply_frame(std::vector<std::string>(g_anim_tags.begin(), g_anim_tags.end()), snap);
            if (!g_active_page.empty())
                attention::set_page_scope(g_active_page,
                    std::vector<std::string>(g_anim_tags.begin(), g_anim_tags.end()), 1);
            trace("anim", "tick seq=" + std::to_string(render_seq) +
                  " active=" + std::to_string(g_active) + " dirty_tags=" + std::to_string(g_dirty_tags));
        }
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_anim_value(const char* name, char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        std::lock_guard<std::mutex> lk(g_mu);
        auto it = g_anims.find(name ? name : "");
        if (it == g_anims.end() && name)
            for (auto it2 = g_anims.begin(); it2 != g_anims.end(); ++it2)
                if (std::string(it2->second.d.name) == name) { it = it2; break; }
        if (it == g_anims.end()) return jput(Value::dict({{"error", Value("not found")}}), buf, cap);
        const Anim& a = it->second;
        return jput(Value::dict({{"name", Value(std::string(a.d.name))},
            {"value", Value(a.value)}, {"running", Value(a.running ? 1 : 0)},
            {"cycles", Value((long long)a.cycles)}, {"prop", Value(std::string(a.d.prop))}}), buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_anim_stats(vapor_anim_stats_t* out) {
    if (!out) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        vapor_anim_stats_t s{};
        std::lock_guard<std::mutex> lk(g_mu);
        s.tracks = (int32_t)g_anims.size(); s.active = g_active; s.dirty_tags = g_dirty_tags;
        s.repeats = (int32_t)g_repeats; s.frames = (uint64_t)g_frames; s.now = g_now;
        s.spans_written = g_spans; s.cells_written = g_cells;
        std::memcpy(out, &s, sizeof(s));
        out->struct_size = sizeof(*out); out->abi_version = VAPOR_ABI_VERSION;
        return VAPOR_OK;
    });
}

/* ========================================================================== */
/* 页面栈 API                                                                  */
/* ========================================================================== */
void sync_scope_locked() {
    if (g_active_page.empty()) { attention::clear_page_scope(); return; }
    std::vector<std::string> tags;
    tags.push_back(g_active_page);
    /* 当前页组件/动画 tag 白名单；动画 tick 会用 mode=1 再扩一次 */
    for (auto& t : g_anim_tags) tags.push_back(t);
    attention::set_page_scope(g_active_page, tags, 0);
}
void enter_page_locked(const std::string& name, const std::string& focus) {
    g_active_page = name;
    if (!focus.empty()) { attention::set_focus(focus); }
    sync_scope_locked();
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_page_push(const vapor_page_t* p) {
    if (!p || !p->name[0]) return VAPOR_ERR_INVALID_ARG;
    if (p->struct_size < sizeof(vapor_page_t) || p->abi_version != VAPOR_ABI_VERSION)
        return VAPOR_ERR_BAD_VERSION;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        std::lock_guard<std::mutex> lk(g_mu);
        std::string prev = g_active_page;
        if (!prev.empty() && !g_stack.empty()) {
            /* 切走时保存焦点，keep_alive 页状态进缓存 */
            g_stack.back().focus = attention::focus_owner();
            if (g_stack.back().d.keep_alive) g_keep[prev] = g_stack.back();
        }
        Page pg; pg.d = *p;
        auto k = g_keep.find(p->name);
        if (k != g_keep.end()) { pg.store = k->second.store; pg.focus = k->second.focus;
                                 pg.frame = k->second.frame; pg.has_frame = k->second.has_frame; }
        auto st = g_stores.find(p->name);
        if (st != g_stores.end()) pg.store = st->second;
        g_stack.push_back(pg); ++g_push;
        enter_page_locked(p->name, p->focus[0] ? std::string(p->focus) : pg.focus);
        trace("page", "push " + std::string(p->name) + " depth=" + std::to_string(g_stack.size()));
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_page_pop(char* buf, size_t cap) {
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_stack.empty()) return VAPOR_ERR_NOT_FOUND;
        Page old = g_stack.back(); g_stack.pop_back(); ++g_pop;
        if (old.d.keep_alive) { g_keep[old.d.name] = old; g_stores[old.d.name] = old.store; }
        else { g_stores.erase(old.d.name); g_keep.erase(old.d.name); }
        std::string name, focus;
        if (!g_stack.empty()) {
            name = g_stack.back().d.name;
            focus = g_stack.back().focus.empty() ? std::string(g_stack.back().d.focus) : g_stack.back().focus;
        }
        enter_page_locked(name, focus);
        if (!focus.empty()) ++g_focus_restored;
        cs(buf, cap, old.d.name);
        trace("page", "pop " + std::string(old.d.name) + " restore_focus=" + focus);
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_page_back(char* buf, size_t cap) {
    vapor_status_t st = vapor_page_pop(buf, cap);
    if (st == VAPOR_OK) { std::lock_guard<std::mutex> lk(g_mu); ++g_back; }
    return st;
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_page_replace(const vapor_page_t* p) {
    if (!p || !p->name[0]) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_stack.empty()) return vapor_page_push(p);
        Page pg; pg.d = *p;
        auto st = g_stores.find(p->name);
        if (st != g_stores.end()) pg.store = st->second;
        g_stack.back() = pg;
        enter_page_locked(p->name, p->focus[0] ? std::string(p->focus) : std::string());
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_page_current(char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        std::lock_guard<std::mutex> lk(g_mu);
        return put(g_active_page, buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_page_list(char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        std::lock_guard<std::mutex> lk(g_mu);
        VList l;
        for (auto& p : g_stack) l.push_back(Value::dict({
            {"name", Value(std::string(p.d.name))}, {"module", Value(std::string(p.d.module))},
            {"component", Value(std::string(p.d.component))}, {"store", Value(std::string(p.d.store))},
            {"focus", Value(p.focus)}, {"keep_alive", Value((long long)p.d.keep_alive)}}));
        return jput(Value::list(std::move(l)), buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API int32_t VAPOR_CALL vapor_page_depth(void) {
    std::lock_guard<std::mutex> lk(g_mu); return (int32_t)g_stack.size();
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_page_store_set(
        const char* page, const char* key, const char* json) {
    if (!page || !key || !json) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        Value v = json_loads(json);
        std::lock_guard<std::mutex> lk(g_mu);
        g_stores[page][key] = v;
        for (auto& p : g_stack) if (std::string(p.d.name) == page) p.store[key] = v;
        auto k = g_keep.find(page);
        if (k != g_keep.end()) k->second.store[key] = v;
        attention::note_change(std::string(page) + "." + key);
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_page_store_get(
        const char* page, const char* key, char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        std::lock_guard<std::mutex> lk(g_mu);
        auto it = g_stores.find(page ? page : "");
        if (it != g_stores.end()) {
            auto f = it->second.find(key ? key : "");
            if (f != it->second.end()) return jput(f->second, buf, cap);
        }
        return jput(Value(), buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_page_view(char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        std::lock_guard<std::mutex> lk(g_mu);
        VList keep;
        for (auto& kv : g_keep) keep.push_back(Value(kv.first));
        return jput(Value::dict({
            {"active", Value(g_active_page)}, {"depth", Value((long long)g_stack.size())},
            {"pushes", Value((long long)g_push)}, {"pops", Value((long long)g_pop)},
            {"backs", Value((long long)g_back)}, {"focus_restored", Value((long long)g_focus_restored)},
            {"keep_alive", Value::list(std::move(keep))},
            {"stores", Value((long long)g_stores.size())},
            {"scope_active", Value(g_active_page.empty() ? 0 : 1)}}), buf, cap);
    });
}

/* ========================================================================== */
/* CSS 语义 API                                                                */
/* ========================================================================== */
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_css_load(
        const char* module, const char* text) {
    if (!text) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        std::vector<Rule> rules; std::set<std::string> imports;
        std::lock_guard<std::mutex> lk(g_mu);
        parse_css(module ? module : "default", text, rules, imports);
        for (auto& r : rules) g_rules.push_back(r);
        std::string mod = module ? module : "default";
        auto& m = g_mods[mod];
        if (m.name.empty()) m.name = mod;
        for (auto& r : rules) {
            VDict d;
            for (auto& kv : r.props) d[kv.first] = Value(kv.second);
            d["module"] = Value(r.module); d["selector"] = Value(r.selector);
            m.symbols["css:" + r.selector] = Value::dict(std::move(d));
        }
        for (auto& i : imports) m.imports.insert(i);
        trace("css", "load " + mod + " rules=" + std::to_string(rules.size()) +
              " imports=" + std::to_string(imports.size()));
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_css_rule_add(const vapor_css_rule_t* r) {
    if (!r || !r->selector[0]) return VAPOR_ERR_INVALID_ARG;
    if (r->struct_size < sizeof(vapor_css_rule_t) || r->abi_version != VAPOR_ABI_VERSION)
        return VAPOR_ERR_BAD_VERSION;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        std::string sel = ".", txt;
        /* 用 css 文本解析器统一走一遍，保证 selector 拆解一致 */
        txt = std::string(r->selector) + " {\n";
        for (auto& kv : split_any(r->props, ";")) {
            std::string t = trim(kv);
            if (t.empty()) continue;
            size_t c = t.find('=');
            if (c == std::string::npos) c = t.find(':');
            if (c != std::string::npos) txt += trim(t.substr(0,c)) + "=" + trim(t.substr(c+1)) + ";\n";
            else txt += t + "=1;\n";
        }
        txt += "}\n";
        return vapor_css_load(r->module[0] ? r->module : "default", txt.c_str());
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_css_query(
        const char* selector, const char* state, char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        std::lock_guard<std::mutex> lk(g_mu);
        ++g_css_queries;
        std::string s = selector ? selector : "", st = state ? state : "";
        /* 拆请求里的 .class / [attr] / :state */
        std::string cls, attr, stq;
        size_t p = 0;
        while (p < s.size()) {
            char c = s[p];
            if (c == '.' || c == '#' || c == '[' || c == ':') {
                size_t e = s.find_first_of("[:.#", p+1);
                std::string part = s.substr(p+1, e == std::string::npos ? e : e-p-1);
                if (c == '.') cls = part; else if (c == '#') cls = "#" + part;
                else if (c == '[') attr = part; else stq = part;
                if (!attr.empty() && attr.back() == ']') attr.pop_back();
                if (e == std::string::npos) break;
                p = e;
            } else ++p;
        }
        if (stq.empty()) stq = st;
        std::map<std::string, std::string> props;
        int32_t matched = 0;
        for (auto& r : g_rules) {
            if (!cls.empty() && r.cls != cls) continue;
            if (!attr.empty() && r.attr != attr) continue;
            if (!r.state.empty() && r.state != stq) continue;
            ++matched;
            for (auto& kv : r.props) props[kv.first] = kv.second;
        }
        VDict pd; for (auto& kv : props) pd[kv.first] = Value(kv.second);
        std::string fallback = props.count("fallback") ? props["fallback"] : "halfblock";
        return jput(Value::dict({
            {"selector", Value(s)}, {"state", Value(stq)}, {"rules", Value((long long)matched)},
            {"props", Value::dict(std::move(pd))},
            {"bits", Value((long long)bits_of_props(props))},
            {"fg", Value((long long)(props.count("color") ? color_of(props["color"]) : -1))},
            {"bg", Value((long long)(props.count("bg") ? color_of(props["bg"]) : -1))},
            {"fallback", Value(fallback)}, {"theme", Value(g_theme)}}), buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_css_theme(const char* name) {
    if (!name) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        std::lock_guard<std::mutex> lk(g_mu);
        g_theme = name;
        trace("css", "theme " + std::string(name));
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_css_classes(
        const char* module, char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        std::lock_guard<std::mutex> lk(g_mu);
        std::set<std::string> out;
        for (auto& r : g_rules)
            if (!module || !module[0] || r.module == module) out.insert(r.selector);
        VList l; for (auto& x : out) l.push_back(Value(x));
        return jput(Value::list(std::move(l)), buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_css_view(char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        std::lock_guard<std::mutex> lk(g_mu);
        return jput(Value::dict({
            {"rules", Value((long long)g_rules.size())}, {"theme", Value(g_theme)},
            {"queries", Value((long long)g_css_queries)}, {"extends", Value((long long)g_css_extends)},
            {"vars", Value((long long)g_vars.size())}, {"themes", Value((long long)g_themes.size())}}), buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_css_clear(void) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_rules.clear(); g_vars.clear(); g_themes.clear(); g_theme = "default";
    g_css_queries = 0; g_css_extends = 0;
    return VAPOR_OK;
}

/* ========================================================================== */
/* 模块系统 API                                                                */
/* ========================================================================== */
void ingest_module(const std::string& name, const Value& root) {
    Module& m = g_mods[name];
    m.name = name;
    const Value* p;
    if ((p = field(root, "imports"))) {
        if (p->k == Value::K::List)
            for (auto& v : p->items()) { std::string s = str(v); if (!s.empty()) m.imports.insert(s); }
        else if (p->k == Value::K::Str) for (auto& s : to_set(p->s)) m.imports.insert(s);
    }
    if ((p = field(root, "exports"))) {
        if (p->k == Value::K::List)
            for (auto& v : p->items()) { std::string s = str(v); if (s == "*") m.export_all = true; else m.exports.insert(s); }
        else if (p->k == Value::K::Str) for (auto& s : to_set(p->s)) { if (s=="*") m.export_all=true; else m.exports.insert(s); }
    }
    /* css 文本（跨文件样式） */
    if ((p = field(root, "css")) && p->k == Value::K::Str) {
        std::vector<Rule> rules; std::set<std::string> imports;
        parse_css(name, p->s, rules, imports);
        for (auto& r : rules) g_rules.push_back(r);
        for (auto& r : rules) {
            VDict d; for (auto& kv : r.props) d[kv.first] = Value(kv.second);
            d["module"] = Value(name); d["selector"] = Value(r.selector);
            m.symbols["css:" + r.selector] = Value::dict(std::move(d));
        }
        for (auto& i : imports) m.imports.insert(i);
    }
    /* animations: 跨文件动画配置 */
    if ((p = field(root, "animations")) && p->k == Value::K::List) {
        for (auto& v : p->items()) {
            vapor_anim_t a{}; a.struct_size = sizeof(a); a.abi_version = VAPOR_ABI_VERSION;
            const Value* q;
            auto gs = [&](const char* k, char* dst, size_t cap) {
                const Value* f = field(v, k); if (f) cs(dst, cap, str(*f)); };
            gs("name", a.name, sizeof(a.name)); gs("target", a.target, sizeof(a.target));
            gs("prop", a.prop, sizeof(a.prop)); cs(a.module, sizeof(a.module), name);
            if ((q = field(v,"from"))) a.from = num(*q);
            if ((q = field(v,"to"))) a.to = num(*q, 1);
            if ((q = field(v,"duration_ms"))) a.duration_ms = num(*q, 1000);
            if ((q = field(v,"delay_ms"))) a.delay_ms = num(*q);
            if ((q = field(v,"easing"))) a.easing = (int32_t)num(*q);
            if ((q = field(v,"spring_stiffness"))) a.spring_stiffness = num(*q, 120);
            if ((q = field(v,"spring_damping"))) a.spring_damping = num(*q, 12);
            if ((q = field(v,"repeat"))) a.repeat = (int32_t)num(*q);
            if (a.name[0] && a.target[0]) {
                std::string key = std::string(name) + "::" + a.name;
                Anim an; an.d = a; an.value = a.from; g_anims[key] = an;
                m.symbols["anim:" + std::string(a.name)] = v;
            }
        }
    }
    /* pages / stores / templates / expressions / components */
    if ((p = field(root, "pages")) && p->k == Value::K::List)
        for (auto& v : p->items()) { const Value* q = field(v,"name");
            if (q) m.symbols["page:" + str(*q)] = v; }
    if ((p = field(root, "stores")) && p->k == Value::K::Dict)
        for (auto& kv : p->fields()) { m.symbols["store:" + kv.first] = kv.second;
            VDict st; if (kv.second.k == Value::K::Dict) st = kv.second.fields();
            g_stores[kv.first] = st; }
    auto ingest_map = [&](const char* key, const char* prefix) {
        const Value* q = field(root, key);
        if (!q || q->k != Value::K::Dict) return;
        for (auto& kv : q->fields()) m.symbols[std::string(prefix) + kv.first] = kv.second;
    };
    ingest_map("templates", "tpl:");
    ingest_map("expressions", "expr:");
    ingest_map("components", "component:");
    trace("module", "load " + name + " symbols=" + std::to_string(m.symbols.size()));
}

VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_module_load(
        const char* name, const char* text) {
    if (!name || !text) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        Value root = json_loads(text);
        if (root.k != Value::K::Dict) return VAPOR_ERR_TYPE_MISMATCH;
        std::lock_guard<std::mutex> lk(g_mu);
        ingest_module(name, root);
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_module_load_file(
        const char* path, char* buf, size_t cap) {
    if (!path) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        std::ifstream f(path, std::ios::binary);
        if (!f) { ext::set_error(std::string("cannot open ") + path); return VAPOR_ERR_NOT_FOUND; }
        std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        std::string p = path, base = p;
        size_t sl = p.find_last_of("/\\");
        if (sl != std::string::npos) base = p.substr(sl+1);
        size_t dot = base.find_last_of('.');
        std::string ext = dot == std::string::npos ? "" : base.substr(dot+1);
        std::string name = dot == std::string::npos ? base : base.substr(0, dot);
        std::lock_guard<std::mutex> lk(g_mu);
        Module& m = g_mods[name];
        m.name = name; m.path = p;
        if (ext == "vcss") {
            std::vector<Rule> rules; std::set<std::string> imports;
            parse_css(name, text, rules, imports);
            for (auto& r : rules) { g_rules.push_back(r);
                VDict d; for (auto& kv : r.props) d[kv.first] = Value(kv.second);
                d["module"] = Value(name); d["selector"] = Value(r.selector);
                m.symbols["css:" + r.selector] = Value::dict(std::move(d)); }
            for (auto& i : imports) m.imports.insert(i);
        } else if (ext == "vanim") {
            Value v = json_loads(text);
            Value root = Value::dict({{"animations", v.k == Value::K::List ? v : Value::list(VList{v})}});
            ingest_module(name, root);
        } else if (ext == "vpage") {
            Value v = json_loads(text);
            Value root = Value::dict({{"pages", v.k == Value::K::List ? v : Value::list(VList{v})}});
            ingest_module(name, root);
        } else if (ext == "vstore") {
            Value v = json_loads(text);
            Value root = Value::dict({{"stores", v}});
            ingest_module(name, root);
        } else if (ext == "vtpl") {
            std::map<std::string, Value> tpls;
            std::string ln; std::istringstream in(text);
            while (std::getline(in, ln)) {
                std::string t = trim(ln);
                if (t.empty() || t[0] == '#') continue;
                size_t e = t.find('=');
                if (e != std::string::npos) tpls[trim(t.substr(0,e))] = Value(trim(t.substr(e+1)));
                else tpls["default"] = Value(t);
            }
            for (auto& kv : tpls) m.symbols["tpl:" + kv.first] = kv.second;
            if (!tpls.empty()) m.exports.insert("tpl:*");
        } else {
            Value root = json_loads(text);
            if (root.k != Value::K::Dict) root = Value::dict();
            ingest_module(name, root);
        }
        m.export_all = true;   // 单文件模块默认全导出（跨文件装配由 import 侧授权）
        cs(buf, cap, name);
        trace("module", "load_file " + p + " -> " + name + " ext=" + ext);
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_module_import(
        const char* mod, const char* from, const char* symbols) {
    if (!mod || !from || !symbols) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        std::lock_guard<std::mutex> lk(g_mu);
        auto it = g_mods.find(from);
        if (it == g_mods.end()) return VAPOR_ERR_NOT_FOUND;
        Module& m = g_mods[mod];
        if (m.name.empty()) m.name = mod;
        m.imports.insert(from);
        auto s = to_set(symbols);
        if (s.empty()) s.insert("*");
        for (auto& x : s) m.grants[from].insert(x);
        trace("module", "import " + std::string(mod) + " <- " + from +
              " symbols=" + std::to_string(s.size()));
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_module_export(
        const char* mod, const char* symbols) {
    if (!mod || !symbols) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        std::lock_guard<std::mutex> lk(g_mu);
        Module& m = g_mods[mod];
        if (m.name.empty()) m.name = mod;
        for (auto& s : to_set(symbols)) {
            if (s == "*") m.export_all = true; else m.exports.insert(s);
        }
        return VAPOR_OK;
    });
}
bool visible_locked(const std::string& mod, const std::string& from, const std::string& sym) {
    auto mi = g_mods.find(mod), fi = g_mods.find(from);
    if (mi == g_mods.end() || fi == g_mods.end()) return false;
    if (mod == from) return true;
    if (!mi->second.imports.count(from)) return false;
    auto g = mi->second.grants.find(from);
    bool granted = g != mi->second.grants.end() &&
                   (g->second.count("*") || g->second.count(sym));
    if (!granted) return false;
    const Module& f = fi->second;
    return f.export_all || f.exports.count(sym) || f.exports.count("*");
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_module_resolve(
        const char* mod, const char* symbol, char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        std::lock_guard<std::mutex> lk(g_mu);
        ++g_resolves;
        std::string m = mod ? mod : "", s = symbol ? symbol : "";
        auto it = g_mods.find(m);
        if (it != g_mods.end()) {
            auto f = it->second.symbols.find(s);
            if (f != it->second.symbols.end()) return jput(f->second, buf, cap);
        }
        for (auto& kv : g_mods) {
            if (kv.first == m) continue;
            if (!visible_locked(m, kv.first, s)) continue;
            auto f = kv.second.symbols.find(s);
            if (f != kv.second.symbols.end()) return jput(f->second, buf, cap);
        }
        ++g_denied;
        return jput(Value::dict({{"error", Value("not found or not imported")},
            {"module", Value(m)}, {"symbol", Value(s)}}), buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_module_symbols(
        const char* mod, char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        std::lock_guard<std::mutex> lk(g_mu);
        auto it = g_mods.find(mod ? mod : "");
        if (it == g_mods.end()) return jput(Value::dict({{"error", Value("no such module")}}), buf, cap);
        VList own, visible;
        for (auto& kv : it->second.symbols) own.push_back(Value(kv.first));
        for (auto& other : g_mods) {
            if (other.first == it->first) continue;
            for (auto& kv : other.second.symbols)
                if (visible_locked(it->first, other.first, kv.first)) visible.push_back(Value(kv.first));
        }
        return jput(Value::dict({{"module", Value(it->first)},
            {"own", Value::list(std::move(own))}, {"visible_imports", Value::list(std::move(visible))},
            {"imports", Value((long long)it->second.imports.size())},
            {"exports", Value((long long)it->second.exports.size())}}), buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_module_view(char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        std::lock_guard<std::mutex> lk(g_mu);
        int64_t syms = 0, imports = 0;
        VList ms;
        for (auto& kv : g_mods) {
            syms += (int64_t)kv.second.symbols.size();
            imports += (int64_t)kv.second.imports.size();
            ms.push_back(Value::dict({{"name", Value(kv.first)}, {"path", Value(kv.second.path)},
                {"symbols", Value((long long)kv.second.symbols.size())},
                {"imports", Value((long long)kv.second.imports.size())},
                {"exports", Value((long long)kv.second.exports.size())}}));
        }
        return jput(Value::dict({{"modules", Value((long long)g_mods.size())},
            {"symbols", Value((long long)syms)}, {"imports", Value((long long)imports)},
            {"resolves", Value((long long)g_resolves)}, {"denied", Value((long long)g_denied)},
            {"revision", Value((long long)revision())},
            {"names", Value::list([&]{ VList l; for (auto& n : capability_names()) l.push_back(Value(n)); return l; }())},
            {"list", Value::list(std::move(ms))}}), buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_module_clear(void) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_mods.clear(); g_resolves = 0; g_denied = 0;
    return VAPOR_OK;
}

}  // namespace r14
}  // namespace vapor
