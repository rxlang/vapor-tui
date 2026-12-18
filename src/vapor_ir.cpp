// -*- coding: utf-8 -*-
#include "vapor/vapor_ir.hpp"
#include "vapor/graphic_ext.hpp"
#include "vapor/app.hpp"
#include "vapor/color.hpp"
#include "vapor/expr.hpp"
#include "vapor/util.hpp"
#include "vapor/vnode.hpp"
#include <algorithm>
#include <set>

namespace vapor {

// ---------------------------------------------------------------------------
// 编译期
// ---------------------------------------------------------------------------
static std::vector<std::pair<bool, std::string>> vapor_parts(const std::string& s) {
    std::vector<std::pair<bool, std::string>> out;
    if (s.find("{{") == std::string::npos) { out.push_back({false, s}); return out; }
    size_t i = 0;
    while (true) {
        size_t a = s.find("{{", i);
        if (a == std::string::npos) { out.push_back({false, s.substr(i)}); break; }
        size_t b = s.find("}}", a + 2);
        if (b == std::string::npos) { out.push_back({false, s.substr(i)}); break; }
        if (a > i) out.push_back({false, s.substr(i, a - i)});
        out.push_back({true, trim(s.substr(a + 2, b - a - 2))});
        i = b + 2;
    }
    return out;
}

static std::string interp_parts(const std::vector<std::pair<bool, std::string>>& parts, Ctx& ctx) {
    if (parts.size() == 1 && !parts[0].first) return parts[0].second;
    std::string out;
    for (auto& kv : parts) out += kv.first ? eval(kv.second, ctx).str() : kv.second;
    return out;
}

// R4：识别 <Image ...> 行，编译成 Op::Graphic（旁路意图，不产行）
static bool image_line(const std::string& text, Op& g) {
    std::string s = trim(text);
    if (s.rfind("<Image", 0) != 0 && s.rfind("<image", 0) != 0) return false;
    g.kind = OpKind::Graphic;
    std::vector<std::string> toks;
    for (auto& t : split(s, ' ')) { std::string u = trim(t); if (!u.empty()) toks.push_back(u); }
    std::string src = "img";
    for (size_t i = 1; i < toks.size(); ++i) {
        size_t eq = toks[i].find('=');
        if (eq == std::string::npos) continue;
        std::string k = toks[i].substr(0, eq);
        std::string v = toks[i].substr(eq + 1);
        if (k == "src" || k == ":src") src = v;
        else if (k == "w") g.p["w"] = Value((long long)std::atoi(v.c_str()));
        else if (k == "h") g.p["h"] = Value((long long)std::atoi(v.c_str()));
        else if (k == "row") g.p["row"] = Value((long long)std::atoi(v.c_str()));
        else if (k == "col") g.p["col"] = Value((long long)std::atoi(v.c_str()));
    }
    g.text = src;
    return true;
}

static Op line_op(const std::string& text, const VDict& attrs) {
    Op g;
    if (image_line(text, g)) return g;   // R4：编译期图形节点
    Op o;
    o.kind = OpKind::Line;
    o.text = text;
    o.parts = vapor_parts(text);
    auto ik = attrs.find(":key");
    if (ik != attrs.end()) o.p["key"] = ik->second;
    for (auto& kv : attrs) {
        if (!kv.first.empty() && kv.first[0] == ':' && kv.first != ":key")
            o.p[kv.first.substr(1)] = kv.second;      // 经典路径 :bind 不求值，照抄
        if (!kv.first.empty() && kv.first[0] == '@')
            o.evs.push_back({kv.first.substr(1), kv.second.str()});
    }
    if (!o.evs.empty()) o.line_kind = "button";
    else if (attrs.count("v-model")) { o.line_kind = "input"; o.p["v-model"] = attrs.at("v-model"); }
    else o.line_kind = "text";
    auto iv = attrs.find("v-for");
    if (iv != attrs.end()) {
        std::string vf = iv->second.str();
        size_t sep = vf.find(" in ");
        Op f;
        f.kind = OpKind::For;
        f.src = sep == std::string::npos ? vf : trim(vf.substr(sep + 4));
        if (sep != std::string::npos) {
            for (auto& n : split(vf.substr(0, sep), ',')) f.names.push_back(trim(n));
        } else f.names.push_back("x");
        f.body.push_back(o);
        return f;
    }
    return o;
}

std::vector<Op> compile_segment(const std::vector<std::string>& raw_lines) {
    std::vector<Op> ops;
    size_t i = 0;
    while (i < raw_lines.size()) {
        std::string s = trim(raw_lines[i]);
        if (s.empty()) {
            Op o; o.kind = OpKind::Spacer; o.count = 1; ops.push_back(o); ++i; continue;
        }
        auto [text, attrs] = parse_attrs(s);
        auto ic = attrs.find("v-if");
        if (ic != attrs.end()) {
            Op c; c.kind = OpKind::Cond; c.text = ic->second.str();
            c.then_ops.push_back(line_op(text, attrs));
            if (i + 1 < raw_lines.size()) {
                std::string s2 = trim(raw_lines[i+1]);
                if (!s2.empty()) {
                    auto [t2, a2] = parse_attrs(s2);
                    if (a2.count("v-else")) { c.else_ops.push_back(line_op(t2, a2)); ++i; }
                }
            }
            ops.push_back(c); ++i; continue;
        }
        ops.push_back(line_op(text, attrs));
        ++i;
    }
    return ops;
}

static std::vector<std::vector<std::string>> vapor_segments(const std::string& tpl) {
    std::vector<std::vector<std::string>> segs;
    bool prev_is_if = false;
    for (auto& raw : split_lines(rstrip(tpl, "\n"))) {
        std::string s = trim(raw);
        bool is_else = false, is_if = false;
        if (!s.empty()) {
            auto [_, attrs] = parse_attrs(s);
            is_else = attrs.count("v-else") > 0;
            is_if = attrs.count("v-if") > 0;
        }
        if (is_else && prev_is_if && !segs.empty()) {
            segs.back().push_back(raw);
            prev_is_if = false;
            continue;
        }
        segs.push_back({raw});
        prev_is_if = is_if;
    }
    return segs;
}

static void collect_deps(const std::vector<Op>& ops, std::set<std::string>& out) {
    for (auto& o : ops) {
        if (o.kind == OpKind::Cond) {
            for (auto& d : expr_deps(o.text)) out.insert(d);
            collect_deps(o.then_ops, out); collect_deps(o.else_ops, out);
        } else if (o.kind == OpKind::For) {
            for (auto& d : expr_deps(o.src)) out.insert(d);
            collect_deps(o.body, out);
        } else if (o.kind == OpKind::Line) {
            for (auto& kv : o.parts) if (kv.first) for (auto& d : expr_deps(kv.second)) out.insert(d);
            for (auto& kv : o.p) if (kv.second.k == Value::K::Str && kv.second.s.find("{{") != std::string::npos)
                out.insert("*");
            for (auto& ev : o.evs) for (auto& d : expr_deps(ev.second)) out.insert(d);
        }
    }
}

std::shared_ptr<VaporProgram> vapor_compile(const std::string& tpl,
                                            std::shared_ptr<ComponentDef> comp) {
    static std::map<std::string, std::shared_ptr<VaporProgram>> cache;
    std::string key = tpl + "|" + (comp ? comp->name : "");
    auto hit = cache.find(key);
    if (hit != cache.end()) return hit->second;
    auto prog = std::make_shared<VaporProgram>();
    prog->template_ = tpl;
    prog->comp_name = comp ? comp->name : "App";
    int idx = 0;
    for (auto& seg : vapor_segments(tpl)) {
        VaporBlock b;
        b.index = idx++;
        b.raw_lines = seg;
        b.segment = join_lines(seg);
        b.ops = compile_segment(seg);
        std::set<std::string> deps;
        collect_deps(b.ops, deps);
        for (auto& d : deps) b.deps.push_back(d);
        bool dynamic = false, structural = false;
        for (auto& o : b.ops) {
            if (o.kind == OpKind::Cond || o.kind == OpKind::For || o.kind == OpKind::Reuse) {
                structural = true; dynamic = true;
            }
            if (!o.evs.empty()) { b.has_event = true; dynamic = true; }
            if (o.p.count("v-model") || o.p.count("model")) { b.has_model = true; dynamic = true; }
            if (o.kind == OpKind::Line) {
                for (auto& kv : o.parts) if (kv.first) dynamic = true;
                for (auto& kv : o.p)
                    if (kv.second.k == Value::K::Str && kv.second.s.find("{{") != std::string::npos) dynamic = true;
            }
        }
        b.has_struct = structural;
        b.kind = (dynamic || deps.count("*")) ? "dynamic" : "static";
        // 静态段仍走一次行指令以保留 color/bg/bold 等样式产出，
        // 之后由 VaporRuntime 的段级缓存固化，运行期不再重复计算。
        prog->blocks.push_back(b);
    }
    if (cache.size() > 128) cache.clear();
    cache[key] = prog;
    return prog;
}

Value VaporBlock::info() const {
    return Value::dict({{"index", Value(index)}, {"kind", Value(kind)},
        {"lines", Value((long long)raw_lines.size())}, {"ops", Value((long long)ops.size())},
        {"deps", Value::list([&]{ VList x; for (auto& d : deps) x.push_back(Value(d)); return x; }())},
        {"has_struct", Value(has_struct)}, {"has_event", Value(has_event)},
        {"has_model", Value(has_model)}, {"cached", Value(has_cache)},
        {"segment", Value(segment)}});
}
Value VaporProgram::info() const {
    VList bs;
    for (auto& b : blocks) bs.push_back(b.info());
    return Value::dict({{"template", Value(template_)}, {"comp", Value(comp_name)},
        {"blocks", Value::list(bs)}, {"static_blocks", Value((long long)std::count_if(blocks.begin(), blocks.end(), [](const VaporBlock& b){ return b.kind=="static"; }))}});
}

// ---------------------------------------------------------------------------
// 运行期：解释指令直接产行（0 次 h() / VNode 分配）
// ---------------------------------------------------------------------------
static bool paint_off() { return color_mode() == "none"; }

static void exec_line(const Op& op, State& st, App* app, int width, Ctx& ctx,
                      const VDict& extra, std::vector<std::string>& out, VaporRuntime* rt = nullptr) {
    (void)rt; (void)width;
    std::string t = interp_parts(op.parts, ctx);
    Value cc;
    auto ic = op.p.find("color");
    if (ic != op.p.end() && !ic->second.str().empty()) cc = ic->second;
    else { auto icl = op.p.find("class"); if (icl != op.p.end()) cc = icl->second; }
    auto paint = [&](const std::string& s, Value code) {
        return paint_off() ? s : paint_text(s, code, op.p);
    };
    if (op.line_kind == "text") {
        std::string s = t;
        auto ig = op.p.find("gradient");
        if (ig != op.p.end() && !ig->second.is_none()) {
            VList g = ig->second.iterable();
            Value a = g.size() >= 1 ? g[0] : Value("#ff5f5f");
            Value b = g.size() >= 2 ? g[1] : Value("#5fffd7");
            s = color.gradient(s, a, b, op.p.count("bold") && op.p.at("bold").truthy());
            if (op.p.count("width")) s = pad(s, (int)op.p.at("width").integer());
            out.push_back(s);
            return;
        }
        if (op.p.count("width")) s = pad(s, (int)op.p.at("width").integer());
        out.push_back(paint_off() ? s : paint_text(s, cc, op.p));
        return;
    }
    // 事件注册（编译期已确定表达式，运行期只做绑定）
    for (auto& ev : op.evs) {
        std::string expr = ev.second;
        std::string key = op.p.count("key") ? op.p.at("key").str() :
                          ("n" + std::to_string(app ? (int)app->events.size() + 1 : 1));
        if (key.empty()) key = "n" + std::to_string(app ? (int)app->events.size() + 1 : 1);
        VFn fn = [&st, app, extra, expr](std::vector<Value> a) -> Value {
            VDict ex = extra; ex["args"] = Value::list(a);
            Ctx c = st.ctx(ex);
            return eval(expr, c);
        };
        if (app) app_register_event(app, key, ev.first, fn, &st, extra);
    }
    if (op.line_kind == "button") {
        std::string label = t.empty() ? (op.p.count("label") ? op.p.at("label").str() : "button") : t;
        std::string hint = op.p.count("key") ? " <" + op.p.at("key").str() + ">" : "";
        std::string line = "[ " + label + " ]" + hint;
        out.push_back(paint_off() ? line : paint_text(line, cc.is_none() ? Value(std::string(C::GREEN)+C::BOLD) : cc, op.p));
        return;
    }
    Value val = op.p.count("value") ? op.p.at("value") : Value("");
    auto im = op.p.find("v-model");
    if (im == op.p.end()) im = op.p.find("model");
    if (im != op.p.end()) val = eval(im->second.str(), ctx);
    std::string label = op.p.count("label") ? op.p.at("label").str() : "";
    std::string line = label + "[ " + val.str() + " ]";
    out.push_back(paint_off() ? line : paint_text(line, cc.is_none() ? Value(C::CYAN) : cc, op.p));
    (void)paint;
}

std::vector<std::string> exec_ops(const std::vector<Op>& ops, State& st, App* app,
                                  int width, Ctx& ctx, const VDict& extra) {
    std::vector<std::string> out;
    for (auto& op : ops) {
        switch (op.kind) {
            case OpKind::Const: out.push_back(op.text); break;
            case OpKind::Spacer: for (int j = 0; j < op.count; ++j) out.push_back(""); break;
            case OpKind::Line: exec_line(op, st, app, width, ctx, extra, out); break;
            case OpKind::Cond: {
                bool ok = eval(op.text, ctx).truthy();
                auto r = exec_ops(ok ? op.then_ops : op.else_ops, st, app, width, ctx, extra);
                out.insert(out.end(), r.begin(), r.end());
                break;
            }
            case OpKind::For: {
                VList items = eval(op.src, ctx).iterable();
                for (auto& it : items) {
                    Ctx ctx2 = ctx;
                    VDict ex;
                    if (op.names.size() == 1) ex[op.names[0]] = it;
                    else {
                        auto parts = it.iterable();
                        for (size_t j = 0; j < op.names.size() && j < parts.size(); ++j) ex[op.names[j]] = parts[j];
                        if (parts.empty() && !op.names.empty()) ex[op.names[0]] = it;
                    }
                    for (auto& kv : ex) ctx2[kv.first] = kv.second;
                    auto r = exec_ops(op.body, st, app, width, ctx2, ex);
                    out.insert(out.end(), r.begin(), r.end());
                }
                break;
            }
            case OpKind::Reuse: {
                auto r = render_node(op.reuse_node, st, app, width, {});
                out.insert(out.end(), r.begin(), r.end());
                break;
            }
            case OpKind::Graphic: {
                // 编译期产物 → 运行期副作用：产 intent，绝不汇入 out/join_lines
                if (!vapor::graphic::caps_installed()) break;
                vapor::graphic::Intent it;
                it.id = vapor::graphic::key_id("op:" + op.text);
                it.source = op.text;
                auto gi = [&](const char* k, int d) -> int {
                    auto x = op.p.find(k); return x == op.p.end() ? d : (int)x->second.integer();
                };
                it.w = gi("w", 4); it.h = gi("h", 2);
                it.row = gi("row", 1); it.col = gi("col", 1);
                it.tag = "Image";
                vapor::graphic::place_intent(it);
                break;
            }
        }
    }
    return out;
}

VaporRuntime::VaporRuntime(std::shared_ptr<VaporProgram> prog, App* app, int width)
    : prog_(std::move(prog)), app_(app), width_(width) {}

std::string VaporRuntime::render(State& st, int width) {
    width_ = width;
    if (app_) app_->events.clear();        // Vapor 由 runtime 按段维护事件表
    ++renders_;
    std::vector<std::string> out;
    for (auto& b : prog_->blocks) {
        bool reuse = false;
        if (b.kind == "static" && b.has_cache) reuse = true;
        if (!reuse && b.has_cache && !b.deps.empty()) {
            bool wildcard = std::find(b.deps.begin(), b.deps.end(), "*") != b.deps.end();
            bool same = !wildcard;
            if (!wildcard) for (auto& d : b.deps) {
                Value now = st.get(d), old = last_state_.count(d) ? last_state_[d] : Value();
                if (!now.eq(old)) { same = false; break; }
            }
            if (same) reuse = true;
        }
        if (reuse) { cache_hits_++; out.insert(out.end(), b.cached.begin(), b.cached.end()); continue; }
        Ctx ctx = st.ctx();
        auto lines = exec_ops(b.ops, st, app_, width_, ctx, {});
        b.cached = lines;
        b.has_cache = true;
        out.insert(out.end(), lines.begin(), lines.end());
    }
    for (auto& k : st.keys()) last_state_[k] = st.get(k);
    event_count_ = app_ ? (long long)app_->events.size() : 0;
    last_ = join_lines(out);
    return last_;
}
std::string VaporRuntime::patch(State& st, int width) {
    std::string prev = last_;
    std::string next = render(st, width);
    return merge_window(prev, next);
}
std::vector<std::string> VaporRuntime::patch_spans(State& st, int width) {
    std::string prev = last_;
    std::string next = render(st, width);
    auto a = split_lines(prev), b = split_lines(next);
    std::vector<std::string> spans;
    size_t n = std::max(a.size(), b.size());
    for (size_t i = 0; i < n; ++i) {
        std::string x = i < a.size() ? a[i] : "", y = i < b.size() ? b[i] : "";
        if (x != y) spans.push_back(std::to_string(i + 1));
    }
    return spans;
}
Value VaporRuntime::stats_view() const {
    return Value::dict({{"renders", Value(renders_)}, {"cache_hits", Value(cache_hits_)},
        {"events", Value(event_count_)}, {"blocks", Value((long long)prog_->blocks.size())},
        {"static_blocks", Value((long long)std::count_if(prog_->blocks.begin(), prog_->blocks.end(),
            [](const VaporBlock& b){ return b.kind == "static"; }))}});
}

namespace { bool g_interop = true; }
void vapor_interop(bool enable) { g_interop = enable; }
Value vapor_cache_info() {
    return Value::dict({{"interop", Value(g_interop)}});
}
Value vapor_stats(const App* app) {
    return app && app->vapor_rt ? app->vapor_rt->stats_view() :
           Value::dict({{"vapor", Value(false)}});
}
std::shared_ptr<ComponentDef> define_vapor_component(const std::string& tpl) {
    ComponentSpec s; s.template_ = tpl; s.vapor = true; return define_component(s);
}
std::shared_ptr<ComponentDef> vapor(const std::string& tpl) { return define_vapor_component(tpl); }
std::shared_ptr<App> create_vapor_app(const Value& root, int width) {
    return create_app(root, {}, width, "", true);
}

}  // namespace vapor
