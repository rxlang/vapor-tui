// -*- coding: utf-8 -*-
#include "vapor/vnode.hpp"
#include "vapor/app_ext.hpp"
#include "vapor/app.hpp"
#include "vapor/color.hpp"
#include "vapor/components.hpp"
#include "vapor/expr.hpp"
#include "vapor/tty.hpp"
#include "vapor/util.hpp"
#include <algorithm>
#include <numeric>
#include <set>

namespace vapor {

// ---- shlex 等价拆分 --------------------------------------------------------
static std::vector<std::string> shlex_split(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    char quote = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (quote) {
            if (c == quote) quote = 0;
            else cur += c;
            continue;
        }
        if (c == '\'' || c == '"') { quote = c; continue; }
        if (c == ' ' || c == '\t') {
            if (!cur.empty()) { out.push_back(cur); cur.clear(); }
            continue;
        }
        cur += c;
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

std::pair<std::string, VDict> parse_attrs(const std::string& s) {
    VDict out;
    std::vector<std::string> txt;
    for (auto& tok : shlex_split(s)) {
        bool special = tok.rfind("v-", 0) == 0 || tok.rfind(":", 0) == 0 || tok.rfind("@", 0) == 0;
        if (special) {
            size_t eq = tok.find('=');
            if (eq != std::string::npos) { out[tok.substr(0, eq)] = Value(tok.substr(eq+1)); continue; }
            if (tok.rfind("v-", 0) == 0) { out[tok] = Value("1"); continue; }
        }
        txt.push_back(tok);
    }
    std::string text;
    for (size_t i = 0; i < txt.size(); ++i) { if (i) text += " "; text += txt[i]; }
    return {text, out};
}

// ---- 插值 ------------------------------------------------------------------
std::string interp(const std::string& text, Ctx& ctx) {
    if (text.find("{{") == std::string::npos) return text;
    std::string out;
    size_t i = 0;
    while (true) {
        size_t a = text.find("{{", i);
        if (a == std::string::npos) { out += text.substr(i); break; }
        size_t b = text.find("}}", a + 2);
        if (b == std::string::npos) { out += text.substr(i); break; }
        out += text.substr(i, a - i);
        out += eval(trim(text.substr(a + 2, b - a - 2)), ctx).str();
        i = b + 2;
    }
    return out;
}

Value prop_value(const std::string& k, const Value& v, State& st, App* app, const VDict& extra) {
    (void)k;
    Value x = v;
    if (x.k == Value::K::Callable && x.f) {
        std::vector<Value> args;
        args.push_back(st.ctx(extra)["state"]);
        x = (*x.f)(args);
    }
    if (x.k == Value::K::Str && x.s.find("{{") != std::string::npos) {
        Ctx c = st.ctx(extra);
        return Value(interp(x.s, c));
    }
    return x;
}

bool cond_ok(const Value& cond, State& st, Ctx& ctx) {
    if (cond.k == Value::K::Callable && cond.f) return (*cond.f)({st.ctx()["state"]}).truthy();
    if (cond.k == Value::K::Str) return eval(cond.s, ctx).truthy();
    return cond.truthy();
}

std::string paint_text(const std::string& s, const Value& code, const VDict& p) {
    if (color_mode() == "none") return s;
    std::string codes;
    if (!code.is_none() && !(code.k == Value::K::Str && code.s.empty())) codes += color.code_for(code, true);
    auto bg = p.find("bg");
    if (bg != p.end() && !bg->second.is_none()) codes += color.code_for(bg->second, false);
    const std::pair<const char*, const char*> flags[] = {
        {"bold","\033[1m"}, {"dim","\033[2m"}, {"italic","\033[3m"},
        {"underline","\033[4m"}, {"reverse","\033[7m"}};
    for (auto& f : flags) {
        auto it = p.find(f.first);
        if (it != p.end() && it->second.truthy()) codes += f.second;
    }
    if (codes.empty()) return s;
    return codes + s + C::RESET;
}

// ---- AutoTable -------------------------------------------------------------
std::vector<std::string> auto_table(const Value& rows, const Value& headers,
                                    int max_width, int gap, int min_col,
                                    const Value& align, bool border) {
    std::vector<std::vector<std::string>> data;
    std::vector<std::string> heads;
    for (auto& h : headers.iterable()) heads.push_back(h.str());
    size_t ncol = heads.size();
    for (auto& r : rows.iterable()) {
        std::vector<std::string> row;
        for (auto& c : r.iterable()) row.push_back(c.is_none() ? "" : c.str());
        ncol = std::max(ncol, row.size());
        data.push_back(std::move(row));
    }
    if (ncol == 0) return {"(empty table)"};
    heads.resize(ncol, "");
    for (auto& r : data) r.resize(ncol, "");
    data.insert(data.begin(), heads);
    std::vector<int> widths(ncol, min_col);
    for (size_t i = 0; i < ncol; ++i)
        for (auto& r : data) widths[i] = std::max(widths[i], disp_width(r[i]));
    int budget = std::max(20, max_width) - gap * (int)(ncol - 1) - (border ? 4 : 0);
    while (std::accumulate(widths.begin(), widths.end(), 0) > budget &&
           *std::max_element(widths.begin(), widths.end()) > min_col) {
        auto it = std::max_element(widths.begin(), widths.end());
        --*it;
    }
    int sum = std::accumulate(widths.begin(), widths.end(), 0);
    if (sum > budget) {
        double k = (double)budget / sum;
        for (auto& w : widths) w = std::max(1, (int)(w * k));
    }
    auto cell = [&](const std::string& x, size_t i) {
        std::string v = clip(x, widths[i]);
        std::string a = align.k == Value::K::Dict ? align.fields().count(std::to_string(i)) ? align.fields().at(std::to_string(i)).str() : "" : align.str();
        int padn = std::max(0, widths[i] - disp_width(v));
        if (a == "right") return std::string(padn, ' ') + v;
        if (a == "center") { int l = padn / 2; return std::string(l, ' ') + v + std::string(padn - l, ' '); }
        return v + std::string(padn, ' ');
    };
    auto line = [&](const std::vector<std::string>& cells) {
        std::string o;
        for (size_t i = 0; i < cells.size(); ++i) { if (i) o += std::string(gap, ' '); o += cell(cells[i], i); }
        return o;
    };
    std::string rule = repeat("─", std::accumulate(widths.begin(), widths.end(), 0) + gap * (ncol - 1));
    std::vector<std::string> out;
    if (border) out.push_back(rule);
    out.push_back(line(heads));
    out.push_back(rule);
    for (size_t j = 1; j < data.size(); ++j) out.push_back(line(data[j]));
    return out;
}

// ---- text_node / template_node --------------------------------------------
Value text_node(const std::string& text, const VDict& attrs, State& st, App* app,
                const VDict& extra) {
    VDict props;
    VDict evs;
    for (auto& kv : attrs) {
        if (!kv.first.empty() && kv.first[0] == '@') {
            std::string expr = kv.second.str();
            evs[kv.first.substr(1)] = Value::fn([&st, app, extra, expr](std::vector<Value> a) -> Value {
                VDict ex = extra;
                ex["args"] = Value::list(a);
                Ctx c = st.ctx(ex);
                return eval(expr, c);
            });
        }
    }
    props["text"] = Value(text);
    props["_extra"] = Value::dict(extra);
    auto ik = attrs.find(":key");
    if (ik != attrs.end()) props["key"] = ik->second;
    for (auto& kv : attrs) {
        if (!kv.first.empty() && kv.first[0] == ':' && kv.first != ":key")
            props[kv.first.substr(1)] = kv.second;   // 经典路径 :bind 不求值，照抄
    }
    if (!evs.empty()) { props["on"] = Value::dict(evs); return h("button", props); }
    auto im = attrs.find("v-model");
    if (im != attrs.end()) { props["v-model"] = im->second; return h("input", props); }
    (void)app;
    return h("text", props);
}

Value template_node(const std::string& tpl, State& st, App* app) {
    Ctx ctx = st.ctx();
    std::string s = rstrip(tpl, "\n");
    auto lines = split_lines(s);
    VList nodes;
    bool last_cond = true;
    for (auto& raw : lines) {
        std::string line = trim(raw);
        if (line.empty()) { nodes.push_back(h("spacer", {{"n", Value(1)}})); continue; }
        auto [text, attrs] = parse_attrs(line);
        if (attrs.count("v-else")) { if (last_cond) continue; }
        auto ic = attrs.find("v-if");
        if (ic != attrs.end()) {
            last_cond = eval(ic->second.str(), ctx).truthy();
            if (!last_cond) continue;
        } else last_cond = false;
        auto iv = attrs.find("v-for");
        if (iv != attrs.end()) {
            std::string vf = iv->second.str();
            size_t sep = vf.find(" in ");
            if (sep != std::string::npos) {
                auto names = split(vf.substr(0, sep), ',');
                for (auto& n : names) n = trim(n);
                VList items = eval(trim(vf.substr(sep + 4)), ctx).iterable();
                for (auto& it : items) {
                    VDict ex;
                    if (names.size() == 1) ex[names[0]] = it;
                    else {
                        auto parts = it.iterable();
                        for (size_t j = 0; j < names.size() && j < parts.size(); ++j) ex[names[j]] = parts[j];
                        if (parts.empty()) ex[names[0]] = it;
                    }
                    nodes.push_back(text_node(text, attrs, st, app, ex));
                }
                continue;
            }
        }
        nodes.push_back(text_node(text, attrs, st, app, {}));
    }
    return h("vbox", {}, nodes);
}

// ---- _render_node ----------------------------------------------------------
std::vector<std::string> render_node(const Value& node0, State& st, App* app,
                                     int width, const VDict& extra0) {
    VDict extra = extra0;
    if (is_vnode(node0)) {
        auto& np = vnode_props(node0);
        auto ie = np.find("_extra");
        if (ie != np.end() && ie->second.k == Value::K::Dict)
            for (auto& kv : ie->second.fields()) extra[kv.first] = kv.second;
    }
    Ctx ctx = st.ctx(extra);
    if (node0.k == Value::K::Str) return split_lines(interp(node0.s, ctx));
    if (!is_vnode(node0)) return {interp(node0.str(), ctx)};

    const VDict& raw = vnode_props(node0);
    auto tagv = node0.fields().find("tag");
    std::string tag = tagv == node0.fields().end() ? "" : tagv->second.str();

    VDict p;
    for (auto& kv : raw) {
        if (kv.first == "_extra") continue;
        p[kv.first] = prop_value(kv.first, kv.second, st, app, extra);
    }

    // v-else / v-if
    if (raw.count("v-else") && extra.count("_last_if_true") && extra["_last_if_true"].truthy()) return {};
    auto ic = raw.find("v-if");
    if (ic != raw.end() && !cond_ok(ic->second, st, ctx)) return {};

    // v-for 展开
    Value vfval;
    auto iv = raw.find("v-for");
    if (iv != raw.end()) vfval = iv->second;
    else { auto pv = p.find("v-for"); if (pv != p.end()) vfval = pv->second; }
    if (!vfval.is_none()) {
        std::string vf = vfval.str();
        size_t sep = vf.find(" in ");
        if (sep != std::string::npos) {
            auto names = split(vf.substr(0, sep), ',');
            for (auto& n : names) n = trim(n);
            VList items = eval(trim(vf.substr(sep + 4)), ctx).iterable();
            std::vector<std::string> out;
            for (auto& it : items) {
                VDict ex = extra;
                if (names.size() == 1) ex[names[0]] = it;
                else {
                    auto parts = it.iterable();
                    for (size_t j = 0; j < names.size() && j < parts.size(); ++j) ex[names[j]] = parts[j];
                    if (parts.empty()) ex[names[0]] = it;
                }
                Value clone = node0;
                vnode_props(clone).erase("v-for");
                auto r = render_node(clone, st, app, width, ex);
                out.insert(out.end(), r.begin(), r.end());
            }
            return out;
        }
    }

    // 事件注册
    auto ion = node0.fields().find("on");
    VDict on;
    if (ion != node0.fields().end() && ion->second.k == Value::K::Dict) on = ion->second.fields();
    if (!on.empty()) {
        Value keyv = p.count("key") ? p["key"] : node0.fields().count("key") ? node0.fields().at("key") : Value();
        std::string key = keyv.is_none() || keyv.str().empty() ? ("n" + std::to_string(app ? (int)app->events.size() + 1 : 1)) : keyv.str();
        for (auto& ev : on) {
            if (ev.second.k == Value::K::Callable && ev.second.f && app)
                app_register_event(app, key, ev.first, *ev.second.f, &st, extra);
        }
    }

    std::vector<std::vector<std::string>> kids;
    VDict child_extra = extra;
    for (auto& c : vnode_children(node0)) {
        if (is_vnode(c)) {
            auto& cp = vnode_props(c);
            auto ci = cp.find("v-if");
            if (ci != cp.end()) {
                Ctx cc = st.ctx(child_extra);
                child_extra["_last_if_true"] = Value(cond_ok(ci->second, st, cc));
            } else if (!cp.count("v-else")) child_extra["_last_if_true"] = Value(false);
        }
        kids.push_back(render_node(c, st, app, width, child_extra));
    }

    auto it = p.find("text");
    std::string t = it != p.end() ? it->second.str() : vnode_text(node0).str();
    if (!t.empty() && t.find("{{") != std::string::npos) t = interp(t, ctx);
    Value cc;
    auto icc = p.find("color");
    if (icc != p.end() && !icc->second.str().empty()) cc = icc->second;
    else { auto icl = p.find("class"); if (icl != p.end()) cc = icl->second; }
    auto paint = [&](const std::string& s, Value c = Value()) -> std::string {
        if (c.is_none() || (c.k == Value::K::Str && c.s.empty())) c = cc;
        return paint_text(s, c, p);
    };
    auto pint = [&](const char* k, int d) { auto x = p.find(k); return x == p.end() ? d : (int)x->second.integer(); };

    // R3：C ABI 注册的组件优先于下方硬编码 tag 分支（可覆盖内置 tag 渲染）
    if (appabi::is_abi_component(tag)) {
        RenderContext rc;
        rc.node = node0; rc.p = p; rc.kids = kids; rc.text = t;
        rc.color = cc.str(); rc.st = &st; rc.app = app; rc.width = width;
        rc.extra = extra; rc.tag = tag;
        return render_component(tag, rc);
    }
    if (tag == "text" || tag == "span" || tag == "p") {
        std::string s = t;
        auto ig = p.find("gradient");
        if (ig != p.end() && !ig->second.is_none()) {
            VList g = ig->second.iterable();
            Value a = g.size() >= 1 ? g[0] : Value("#ff5f5f");
            Value b = g.size() >= 2 ? g[1] : Value("#5fffd7");
            s = color.gradient(s, a, b, p.count("bold") && p["bold"].truthy());
            if (p.count("width")) s = vapor::pad(s, pint("width", 0));
            return {s};
        }
        if (p.count("width")) s = vapor::pad(s, pint("width", 0));
        return {paint(s)};
    }
    if (tag == "spacer" || tag == "br") {
        int n = std::max(1, pint("n", 1));
        return std::vector<std::string>(n, "");
    }
    if (tag == "divider") {
        auto ih = p.find("char");
        std::string ch = ih == p.end() ? "─" : ih->second.str().substr(0, 3);
        if (ch.empty()) ch = "─";
        int n = std::max(1, pint("width", width));
        return {paint(repeat(ch, n), cc.is_none() ? Value(C::DIM) : Value())};
    }
    if (tag == "button") {
        std::string label = t.empty() ? p.count("label") ? p["label"].str() : "button" : t;
        std::string hint = p.count("key") && !p["key"].str().empty() ? " <" + p["key"].str() + ">" : "";
        return {paint("[ " + label + " ]" + hint, cc.is_none() ? Value(std::string(C::GREEN) + C::BOLD) : Value())};
    }
    if (tag == "input") {
        Value val = p.count("value") ? p["value"] : Value("");
        auto im = p.find("v-model");
        if (im == p.end()) im = p.find("model");
        if (im != p.end()) val = eval(im->second.str(), ctx);
        std::string label = p.count("label") ? p["label"].str() : "";
        return {paint(label + "[ " + val.str() + " ]", cc.is_none() ? Value(C::CYAN) : Value())};
    }
    if (tag == "progress") {
        std::string s = tty.progress(p.count("value") ? p["value"].num() : 0,
                                     p.count("total") ? p["total"].num() : 100,
                                     p.count("label") ? p["label"].str() : "",
                                     pint("bar_width", 28));
        if (!s.empty() && s[0] == '\r') s.erase(0, 1);
        return {paint(s)};
    }
    if (tag == "autotable" || tag == "auto_table") {
        std::vector<std::string> out;
        for (auto& x : auto_table(p.count("rows") ? p["rows"] : Value(),
                                  p.count("headers") ? p["headers"] : Value(),
                                  pint("max_width", 0) ? pint("max_width", 0) : width,
                                  pint("gap", 2), pint("min_col", 3),
                                  p.count("align") ? p["align"] : Value(),
                                  !p.count("border") || p["border"].truthy()))
            out.push_back(paint(x));
        return out;
    }
    if (tag == "table") {
        std::string s = tty.table(p.count("rows") ? p["rows"] : Value(), p.count("headers") ? p["headers"] : Value());
        std::vector<std::string> out;
        for (auto& x : split_lines(rstrip(s, "\n"))) out.push_back(paint(x));
        return out;
    }
    if (tag == "list") {
        VList items = p.count("items") ? p["items"].iterable() : VList{};
        if (items.empty()) for (auto& k : kids) items.push_back(Value(k.empty() ? "" : k[0]));
        bool ordered = p.count("ordered") && p["ordered"].truthy();
        std::vector<std::string> out;
        for (size_t i = 0; i < items.size(); ++i)
            out.push_back(paint("  " + (ordered ? std::to_string(i+1) + "." : "•") + " " + items[i].str()));
        return out;
    }
    if (tag == "tabs") {
        VList items = p.count("items") ? p["items"].iterable() : VList{};
        int active = pint("active", 0);
        std::string cells;
        for (int i = 0; i < (int)items.size(); ++i) {
            if (i) cells += " ";
            cells += i == active ? "[ " + items[i].str() + " ]" : "  " + items[i].str() + "  ";
        }
        return {paint(cells, cc.is_none() ? Value(C::CYAN) : Value())};
    }
    if (tag == "box") {
        std::vector<std::string> body;
        for (auto& k : kids) for (auto& l : k) body.push_back(l);
        if (!t.empty()) {
            auto tl = split_lines(t);
            body.insert(body.begin(), tl.begin(), tl.end());
        }
        std::string title = p.count("title") ? p["title"].str() : "";
        std::string just = lower(p.count("justify_content") ? p["justify_content"].str() :
                                 (p.count("justify") ? p["justify"].str() : "start"));
        std::string align = lower(p.count("align_items") ? p["align_items"].str() :
                                  (p.count("align") ? p["align"].str() : "start"));
        int pad = std::max(0, pint("padding", 0));
        int inner = std::max({title.empty() ? 0 : disp_width(title) + 2, pint("min_width", 0), 0});
        for (auto& x : body) inner = std::max(inner, disp_width(x));
        int bw = p.count("width") && p["width"].truthy() ? std::max(8, pint("width", 0)) :
                 std::min(std::max(inner + 2 + pad*2, 8), width);
        int avail = std::max(1, bw - 2 - pad*2);
        if ((just == "center" || just == "end" || just.rfind("space-", 0) == 0) && kids.size() > 1) {
            std::vector<std::string> cells;
            for (auto& k : kids) cells.push_back(k.empty() ? "" : k[0]);
            int used = 0; for (auto& c : cells) used += disp_width(c);
            int free = std::max(0, avail - used);
            int left = 0, gaps = 0, right = 0;
            if (just == "center") { left = free/2; right = free - left; }
            else if (just == "end") left = free;
            else if (just == "space-between") gaps = cells.size() > 1 ? free / (cells.size()-1) : 0;
            else if (just == "space-around") { gaps = free / (cells.size()*2); left = right = gaps; }
            else { gaps = free / (cells.size()+1); left = right = gaps; }
            body = {std::string(left, ' ') + [&]{ std::string o; for (size_t i=0;i<cells.size();++i){ if(i) o += std::string(gaps,' '); o += cells[i]; } return o; }() + std::string(right, ' ')};
        } else if (just == "center" || just == "end") {
            for (auto& x : body) {
                int sp = just == "center" ? (avail - disp_width(x))/2 : std::max(0, avail - disp_width(x));
                x = std::max(0, sp) > 0 ? std::string(std::max(0, sp), ' ') + x : x;
            }
        }
        if (p.count("height") || p.count("length")) {
            int nh = std::max(1, pint(p.count("height") ? "height" : "length", 0) - 2);
            if ((int)body.size() < nh) {
                int blank = nh - (int)body.size();
                if (align == "end") body.insert(body.begin(), blank, "");
                else if (align == "center") { body.insert(body.begin(), blank/2, ""); body.insert(body.end(), blank - blank/2, ""); }
                else body.insert(body.end(), blank, "");
            }
        }
        Value bc = cc.is_none() ? Value(C::CYAN) : cc;
        std::string top = "┌" + repeat("─", bw-2) + "┐";
        if (!title.empty()) top = "┌ " + title + " " + repeat("─", std::max(0, bw-4-disp_width(title))) + "┐";
        std::vector<std::string> lines;
        lines.push_back(paint(top, bc));
        for (auto& x : body)
            lines.push_back(paint("│", bc) + std::string(pad, ' ') + vapor::pad(x, avail) +
                            std::string(pad, ' ') + paint("│", bc));
        lines.push_back(paint("└" + repeat("─", bw-2) + "┘", bc));
        return lines;
    }
    if (tag == "modal") {
        std::vector<std::string> body;
        for (auto& k : kids) for (auto& l : k) body.push_back(l);
        if (!t.empty()) { auto tl = split_lines(t); body.insert(body.begin(), tl.begin(), tl.end()); }
        int inner = std::max(pint("min_width", 20), 0);
        for (auto& x : body) inner = std::max(inner, disp_width(x));
        int bw = std::min(inner + 4, pint("width", width));
        std::string title = p.count("title") ? p["title"].str() : " dialog ";
        Value mc = cc.is_none() ? Value(C::YELLOW) : cc;
        std::string off((std::max(0, width - bw) / 2), ' ');
        std::string top = "┌ " + title + " " + repeat("─", std::max(0, bw-4-disp_width(title))) + "┐";
        std::vector<std::string> lines = {paint(off + top, mc)};
        for (auto& x : body) lines.push_back(paint(off + "│" + vapor::pad(x, bw-2) + "│", mc));
        lines.push_back(paint(off + "└" + repeat("─", bw-2) + "┘", mc));
        return lines;
    }
    if (tag == "badge" || tag == "chip") {
        std::string label = t.empty() ? (p.count("label") ? p["label"].str() : "") : t;
        Value fg = p.count("fg") ? p["fg"] : Value("#08121a");
        Value bg = p.count("bg") ? p["bg"] : (cc.is_none() ? Value("#60dcd2") : cc);
        return {color.paint(Value(" " + label + " "), fg, bg, p.count("bold") && p["bold"].truthy())};
    }
    if (tag == "sparkline" || tag == "spark") {
        VList vals = p.count("values") ? p["values"].iterable() : (p.count("items") ? p["items"].iterable() : VList{});
        std::string blocks = "▁▂▃▄▅▆▇█";
        std::string s;
        if (vals.empty()) s = "(no data)";
        else {
            double lo = vals[0].num(), hi = lo;
            for (auto& v : vals) { lo = std::min(lo, v.num()); hi = std::max(hi, v.num()); }
            double span = (hi - lo) ? hi - lo : 1;
            for (auto& v : vals) {
                int k = std::min(7, (int)((v.num()-lo)/span*7));
                s += Value(blocks).iterable()[k].s;
            }
        }
        return {paint(s, cc.is_none() ? Value("#5fd7af") : Value())};
    }
    if (tag == "gauge") {
        double total = p.count("total") ? p["total"].num() : 100;
        double val = p.count("value") ? p["value"].num() : 0;
        int bw = std::max(4, pint("bar_width", 24));
        int n = (int)std::max(0.0, std::min((double)bw, bw * val / (total ? total : 1)));
        std::string s = (p.count("label") ? p["label"].str() : "") + " [" + repeat("█", n) +
                        repeat("░", bw-n) + "] " + std::to_string((int)(100*val/(total?total:1))) + "%";
        return {paint(s, cc.is_none() ? Value("#60dcd2") : Value())};
    }
    if (tag == "center" || tag == "align") {
        std::vector<std::string> lines;
        for (auto& k : kids) for (auto& l : k) lines.push_back(l);
        if (!t.empty() && lines.empty()) lines = split_lines(t);
        std::string align = lower(p.count("align") ? p["align"].str() : "center");
        int wid = pint("width", width);
        std::vector<std::string> out;
        for (auto& x : lines) {
            int sp = std::max(0, wid - disp_width(x));
            if (align == "right") out.push_back(std::string(sp, ' ') + x);
            else if (align == "center") out.push_back(std::string(sp/2, ' ') + x);
            else out.push_back(x);
        }
        return out.empty() ? std::vector<std::string>{""} : out;
    }
    if (tag == "keyhint") {
        VList items = p.count("items") ? p["items"].iterable() : VList{};
        std::string s;
        for (size_t i = 0; i < items.size(); ++i) { if (i) s += "   "; s += items[i].str(); }
        if (s.empty()) s = t;
        return {paint(s, cc.is_none() ? Value(C::DIM) : Value())};
    }
    if (tag == "vbox" || tag == "fragment" || tag == "div") {
        std::vector<std::string> out;
        int gap = pint("gap", 0);
        for (size_t i = 0; i < kids.size(); ++i) {
            out.insert(out.end(), kids[i].begin(), kids[i].end());
            if (gap && i + 1 < kids.size()) out.insert(out.end(), gap, "");
        }
        if (!t.empty() && kids.empty()) out.push_back(t);
        return out.empty() ? std::vector<std::string>{""} : out;
    }
    if (tag == "hbox" || tag == "grid") {
        int cols = tag == "grid" ? pint("cols", 0) : 0;
        std::vector<std::vector<std::vector<std::string>>> groups;
        if (cols) { for (size_t i = 0; i < kids.size(); i += cols) groups.push_back(std::vector<std::vector<std::string>>(kids.begin()+i, kids.begin()+std::min(kids.size(), i+cols))); }
        else groups.push_back(kids);
        std::vector<std::string> out;
        for (auto& grp : groups) {
            size_t heights = 1;
            for (auto& b : grp) heights = std::max(heights, b.size());
            for (size_t r = 0; r < heights; ++r) {
                std::string line;
                for (size_t j = 0; j < grp.size(); ++j) {
                    auto& b = grp[j];
                    std::string x = r < b.size() ? b[r] : "";
                    int cw = 0; for (auto& y : b) cw = std::max(cw, disp_width(y));
                    line += vapor::pad(x, cw) + (j + 1 < grp.size() ? "  " : "");
                }
                out.push_back(rstrip(line));
            }
        }
        return out.empty() ? std::vector<std::string>{""} : out;
    }
    if (has_component(tag)) {
        RenderContext rc;
        rc.node = node0; rc.p = p; rc.kids = kids; rc.text = t;
        rc.color = cc.str(); rc.st = &st; rc.app = app; rc.width = width;
        rc.extra = extra; rc.tag = tag;
        return render_component(tag, rc);
    }
    return {paint(t.empty() ? tag : t)};
}

}  // namespace vapor
