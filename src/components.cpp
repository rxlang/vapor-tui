// -*- coding: utf-8 -*-
#include "vapor/components.hpp"
#include "vapor/app.hpp"
#include "vapor/color.hpp"
#include "vapor/expr.hpp"
#include "vapor/util.hpp"
#include "vapor/vnode.hpp"
#include "vapor/graphic_ext.hpp"
#include <algorithm>
#include <set>

namespace vapor {

// ---------------------------------------------------------------------------
// RenderContext
// ---------------------------------------------------------------------------
std::string RenderContext::line(const std::string& s) const { return s; }
std::vector<std::string> RenderContext::lines(const Value& v) const {
    std::vector<std::string> out;
    if (v.k == Value::K::Str) { for (auto& l : split_lines(v.s)) out.push_back(l); return out; }
    for (auto& x : v.iterable()) out.push_back(x.str());
    return out;
}
std::vector<std::string> RenderContext::child(int i) const {
    if (i >= 0 && i < (int)kids.size()) return kids[i];
    return {};
}
int RenderContext::measure(const std::string& s) const { return disp_width(s); }
std::string RenderContext::pad(const std::string& s, int n) const { return vapor::pad(s, n); }
std::string RenderContext::clip(const std::string& s, int n) const { return vapor::clip(s, n); }
std::vector<std::string> RenderContext::wrap(const std::string& s, int n) const {
    std::vector<std::string> out;
    std::string cur;
    int cw = 0;
    for (auto& ch : Value(s).iterable()) {
        int w = disp_width(ch.s);
        if (cw + w > n && !cur.empty()) { out.push_back(cur); cur.clear(); cw = 0; }
        cur += ch.s; cw += w;
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}
Value RenderContext::eval(const Value& expr) const {
    std::string s = expr.str();
    Ctx c = st ? st->ctx(extra) : Ctx{};
    install_builtins(c);
    return vapor::eval(s, c);
}
std::string RenderContext::interp(const Value& s) const {
    Ctx c = st ? st->ctx(extra) : Ctx{};
    install_builtins(c);
    return vapor::interp(s.str(), c);
}
VList RenderContext::as_list(const Value& v) const { return v.iterable(); }
int RenderContext::as_int(const Value& v, int dflt) const { return v.is_none() ? dflt : (int)v.integer(); }
std::vector<std::string> RenderContext::render(const Value& node) const {
    (void)node;
    return {};   // 由 vnode::render_node 提供，见 vnode.cpp 的降级回调
}
std::string RenderContext::event(const std::string& ev, const std::string& expr) const {
    return "@" + ev + (expr.empty() ? "" : "=" + expr);
}
std::vector<int> RenderContext::region() const { return {1, 1, width, (int)kids.size()}; }
std::string RenderContext::repr() const { return "<RenderContext " + tag + ">"; }

// ---------------------------------------------------------------------------
// 注册表
// ---------------------------------------------------------------------------
namespace {
std::map<std::string, ComponentRenderer>& registry() {
    static std::map<std::string, ComponentRenderer> r;
    return r;
}
std::set<std::string>& builtin_set() { static std::set<std::string> s; return s; }

Value fld(const RenderContext& rc, const std::string& k) {
    auto it = rc.p.find(k);
    return it == rc.p.end() ? Value() : it->second;
}
std::string fs(const RenderContext& rc, const std::string& k, const std::string& d = "") {
    Value v = fld(rc, k);
    return v.is_none() ? d : rc.interp(v);
}
int fi(const RenderContext& rc, const std::string& k, int d = 0) {
    Value v = fld(rc, k);
    if (v.is_none()) return d;
    if (v.is_num()) return (int)v.integer();
    return (int)rc.eval(v).integer();
}
std::string paint(const std::string& s, const std::string& code) {
    return code.empty() ? s : col(Value(s), Value(code));
}

}  // namespace

static void ensure_builtins() {
    static bool once = [] { register_builtins(); return true; }();
    (void)once;
}
void register_component(const std::string& name, ComponentRenderer fn) { registry()[name] = std::move(fn); }
bool unregister_component(const std::string& name) { return registry().erase(name) > 0; }
std::vector<std::string> components(bool builtin_only) {
    ensure_builtins();
    std::vector<std::string> out;
    for (auto& kv : registry()) if (!builtin_only || builtin_set().count(kv.first)) out.push_back(kv.first);
    return out;
}
Value component_info(const std::string& name) {
    ensure_builtins();
    VDict d;
    for (auto& kv : registry()) {
        if (!name.empty() && name != kv.first) continue;
        d[kv.first] = Value::dict({{"builtin", Value(builtin_set().count(kv.first) > 0)}});
    }
    return name.empty() ? Value::dict(d) : (d.count(name) ? d[name] : Value());
}
void use(const Value& plugin) {
    if (plugin.k == Value::K::Dict) {
        auto& f = plugin.fields();
        auto it = f.find("install");
        if (it != f.end() && it->second.k == Value::K::Callable && it->second.f) (*it->second.f)({});
    } else if (plugin.k == Value::K::Callable && plugin.f) (*plugin.f)({});
}
bool has_component(const std::string& name) { ensure_builtins(); return registry().count(name) > 0; }

// ---------------------------------------------------------------------------
// 23 个内置组件（与 parts/90_components.py 同名同职责，排版为核心等价实现）
// ---------------------------------------------------------------------------
void register_builtins() {
    auto add = [](const char* n, ComponentRenderer f) {
        if (!registry().count(n)) registry()[n] = std::move(f);
        builtin_set().insert(n);
    };
    add("checkbox", [](RenderContext& rc) -> Value {
        bool on = fld(rc,"checked").truthy();
        return Value("[ " + std::string(on ? "x" : " ") + " ] " + fs(rc,"label"));
    });
    add("toggle", [](RenderContext& rc) -> Value {
        bool on = fld(rc,"value").truthy();
        return Value(fs(rc,"label") + "  " + (on ? "● ON " : "○ OFF"));
    });
    add("radio", [](RenderContext& rc) -> Value {
        VList opts = fld(rc,"options").iterable(); int active = fi(rc,"active",0);
        std::vector<std::string> o;
        for (int i = 0; i < (int)opts.size(); ++i) o.push_back(std::string(i==active?"(•) ":"( ) ") + opts[i].str());
        return Value::list(o.empty() ? VList{} : VList{Value(join_lines(o))});
    });
    add("select", [](RenderContext& rc) -> Value {
        VList opts = fld(rc,"options").iterable(); int active = fi(rc,"active",0);
        if (opts.empty()) return Value("< select >");
        active = std::max(0, std::min((int)opts.size()-1, active));
        return Value("< " + opts[active].str() + " ▾ >");
    });
    add("slider", [](RenderContext& rc) -> Value {
        int total = std::max(1, fi(rc,"total",100));
        int val = std::max(0, std::min(total, fi(rc,"value",0)));
        int w = std::max(4, fi(rc,"width",20));
        int pos = (int)((double)val / total * (w-1));
        return Value(fs(rc,"label") + "[" + repeat("─", pos) + "●" + repeat("─", w-pos-1) + "]");
    });
    add("sparkline", [](RenderContext& rc) -> Value {
        VList vals = fld(rc,"values").iterable();
        std::string blocks = "▁▂▃▄▅▆▇█";
        if (vals.empty()) return Value("(no data)");
        double lo = 1e18, hi = -1e18;
        for (auto& v : vals) { double x = v.num(); lo = std::min(lo,x); hi = std::max(hi,x); }
        double span = (hi-lo) ? hi-lo : 1;
        std::string s;
        for (auto& v : vals) { int k = std::min(7, (int)((v.num()-lo)/span*7)); s += Value(blocks).iterable()[k].s; }
        return Value(paint(s, fs(rc,"color")));
    });
    add("barchart", [](RenderContext& rc) -> Value {
        VList vals = fld(rc,"values").iterable();
        double hi = 1; for (auto& v : vals) hi = std::max(hi, v.num());
        int w = std::max(4, fi(rc,"width",20));
        std::vector<std::string> o;
        for (auto& v : vals) { int n = (int)(v.num()/hi*w); o.push_back(v.str() + " │" + repeat("█", n)); }
        return Value::list([&]{ VList x; for (auto& s : o) x.push_back(Value(s)); return x; }());
    });
    add("heatmap", [](RenderContext& rc) -> Value {
        VList rows = fld(rc,"rows").iterable();
        std::string ramp = " ·░▒▓█";
        std::vector<std::string> o;
        for (auto& r : rows) {
            std::string line;
            for (auto& c : r.iterable()) { int n = std::max(0, std::min(5, (int)c.num())); line += Value(ramp).iterable()[n].s; }
            o.push_back(line);
        }
        VList x; for (auto& s : o) x.push_back(Value(s));
        return Value::list(x);
    });
    add("tree", [](RenderContext& rc) -> Value {
        VList items = fld(rc,"items").iterable();
        std::vector<std::string> o;
        for (size_t i = 0; i < items.size(); ++i)
            o.push_back((i+1==items.size()?"└─ ":"├─ ") + items[i].str());
        VList x; for (auto& s : o) x.push_back(Value(s));
        return Value::list(x);
    });
    add("menu", [](RenderContext& rc) -> Value {
        VList items = fld(rc,"items").iterable(); int active = fi(rc,"active",0);
        std::vector<std::string> o;
        for (int i = 0; i < (int)items.size(); ++i)
            o.push_back(std::string(i==active?"> ":"  ") + items[i].str());
        VList x; for (auto& s : o) x.push_back(Value(s));
        return Value::list(x);
    });
    add("statusbar", [](RenderContext& rc) -> Value {
        std::string left = fs(rc,"left"), right = fs(rc,"right");
        int w = std::max(10, fi(rc,"width",rc.width));
        int gap = std::max(1, w - (int)disp_width(left) - (int)disp_width(right));
        return Value(paint(left + std::string(gap,' ') + right, fs(rc,"color")));
    });
    add("alert", [](RenderContext& rc) -> Value {
        std::string kind = fs(rc,"kind","info");
        std::string icon = kind == "error" ? "✖" : (kind == "warn" ? "⚠" : "ℹ");
        return Value(icon + " " + fs(rc,"text") + "  " + fs(rc,"label"));
    });
    add("code", [](RenderContext& rc) -> Value {
        std::vector<std::string> o;
        int n = 0;
        for (auto& l : split_lines(fs(rc,"text"))) o.push_back(std::string(fi(rc,"numbers",0) ? std::to_string(++n)+" │ " : "") + l);
        VList x; for (auto& s : o) x.push_back(Value(s));
        return Value::list(x);
    });
    add("spinner", [](RenderContext& rc) -> Value {
        std::string frames = "⠋⠙⠹⠸⠼⠴⠦⠧⠇⠏";
        VList f = Value(frames).iterable(); int n = fi(rc,"frame",0);
        return Value((f.empty() ? "*" : f[n % f.size()].s) + " " + fs(rc,"label"));
    });
    add("steps", [](RenderContext& rc) -> Value {
        VList items = fld(rc,"items").iterable(); int cur = fi(rc,"active",0);
        std::string o;
        for (int i = 0; i < (int)items.size(); ++i) {
            if (i) o += " ── ";
            o += std::string(i < cur ? "●" : (i == cur ? "◉" : "○")) + " " + items[i].str();
        }
        return Value(o);
    });
    add("breadcrumb", [](RenderContext& rc) -> Value {
        VList items = fld(rc,"items").iterable();
        std::string o;
        for (size_t i = 0; i < items.size(); ++i) { if (i) o += " › "; o += items[i].str(); }
        return Value(o);
    });
    add("card", [](RenderContext& rc) -> Value {
        std::vector<std::string> body;
        for (auto& k : rc.kids) for (auto& l : k) body.push_back(l);
        if (body.empty()) body.push_back(fs(rc,"text"));
        int w = std::max(8, fi(rc,"width",rc.width));
        std::string title = fs(rc,"title");
        std::vector<std::string> o;
        o.push_back("┌─ " + title + " " + repeat("─", std::max(0, w-4-(int)disp_width(title))) + "┐");
        for (auto& l : body) o.push_back("│ " + pad(clip(l, w-4), w-4) + " │");
        o.push_back("└" + repeat("─", w-2) + "┘");
        VList x; for (auto& s : o) x.push_back(Value(s));
        return Value::list(x);
    });
    add("accordion", [](RenderContext& rc) -> Value {
        VList items = fld(rc,"items").iterable(); int open = fi(rc,"open",0);
        std::vector<std::string> o;
        for (int i = 0; i < (int)items.size(); ++i) {
            o.push_back(std::string(i==open?"▼ ":"▶ ") + items[i].str());
            if (i == open && !rc.text.empty()) o.push_back("   " + rc.text);
        }
        VList x; for (auto& s : o) x.push_back(Value(s));
        return Value::list(x);
    });
    add("keyvalue", [](RenderContext& rc) -> Value {
        Value v = fld(rc,"data");
        std::vector<std::string> o;
        for (auto& kv : v.fields()) o.push_back(pad(kv.first, fi(rc,"gap",12)) + ": " + kv.second.str());
        VList x; for (auto& s : o) x.push_back(Value(s));
        return Value::list(x);
    });
    add("diff", [](RenderContext& rc) -> Value {
        std::string a = fs(rc,"a"), b = fs(rc,"b");
        std::vector<std::string> o;
        auto la = split_lines(a), lb = split_lines(b);
        size_t n = std::max(la.size(), lb.size());
        for (size_t i = 0; i < n; ++i) {
            std::string x = i < la.size() ? la[i] : "", y = i < lb.size() ? lb[i] : "";
            o.push_back(x == y ? "  " + x : "- " + x);
            if (x != y) o.push_back("+ " + y);
        }
        VList z; for (auto& s : o) z.push_back(Value(s));
        return Value::list(z);
    });
    add("tooltip", [](RenderContext& rc) -> Value {
        return Value(fs(rc,"label") + " ⓘ " + fs(rc,"text"));
    });
    // R4：<Image> —— 读 inject 的 caps，组件只读、不自己发查询
    auto image_renderer = [](RenderContext& rc) -> Value {
        Value caps = rc.app ? rc.app->inject("caps") : Value();
        int backend = 0;
        if (caps.k == Value::K::Dict) {
            auto it = caps.fields().find("backend_id");
            if (it != caps.fields().end()) backend = (int)it->second.integer();
        }
        std::string src = fs(rc, "src", "img");
        int w = fi(rc, "w", 4), h = fi(rc, "h", 2);
        int row = fi(rc, "row", 1), col = fi(rc, "col", 1);
        if (backend == VAPOR_GB_NONE || backend == VAPOR_GB_HALFBLOCK ||
            caps.k != Value::K::Dict) {
            // 默认 halfblock：▀ + 24 位色 + disp_width/clip/pad，走原 rc.lines() 路径
            auto lines = graphic::halfblock_lines(src, w, h, rc.width);
            VList l;
            for (auto& s : lines) l.push_back(Value(s));
            return Value::list(std::move(l));
        }
        // 有能力：产 vapor_graphic_intent 旁路，不进 rc.lines()（组件 ABI 返回值形状不变）
        graphic::Intent it;
        it.id = graphic::key_id("image:" + src);
        it.source = src; it.w = w; it.h = h;
        it.row = row; it.col = col; it.tag = rc.tag;
        graphic::place_intent(it);
        return Value::list(VList{});
    };
    add("image", image_renderer);
    add("Image", image_renderer);
    add("columns", [](RenderContext& rc) -> Value {
        int cols = std::max(1, fi(rc,"cols",2));
        std::vector<std::string> body;
        for (auto& k : rc.kids) for (auto& l : k) body.push_back(l);
        int cw = std::max(4, (rc.width - (cols-1)*2) / cols);
        std::vector<std::string> o;
        for (size_t i = 0; i < body.size(); i += cols) {
            std::string line;
            for (int c = 0; c < cols; ++c) {
                if (c) line += "  ";
                line += pad(clip(i+c < body.size() ? body[i+c] : "", cw), cw);
            }
            o.push_back(rstrip(line));
        }
        VList x; for (auto& s : o) x.push_back(Value(s));
        return Value::list(x);
    });
}

std::vector<std::string> render_component(const std::string& tag, RenderContext& rc) {
    ensure_builtins();
    auto it = registry().find(tag);
    if (it == registry().end()) return {"<component " + tag + ">"};
    try {
        Value out = it->second(rc);
        return rc.lines(out);
    } catch (const std::exception& e) {
        return {paint("<component " + tag + ": " + e.what() + ">", C::RED)};
    }
}

}  // namespace vapor
