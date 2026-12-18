// -*- coding: utf-8 -*-
#include "vapor/md_doc.hpp"
#include "vapor/color.hpp"
#include "vapor/host.hpp"
#include "vapor/util.hpp"
#include "vapor/vnode.hpp"
#include <algorithm>
#include <map>

namespace vapor {

static std::string highlight_line(const std::string& line, const std::string& q, bool use_color) {
    if (q.empty() || !use_color || color_mode() == "none") return line;
    std::string out;
    size_t p = 0;
    while (true) {
        size_t a = line.find(q, p);
        if (a == std::string::npos) { out += line.substr(p); break; }
        out += line.substr(p, a - p);
        out += color.paint(Value(q), Value::list({Value(0),Value(0),Value(0)}), Value("#ffe066"), true);
        p = a + q.size();
    }
    return out;
}
static std::string md_inline(const std::string& s, bool use_color) {
    std::string out = s;
    out = replace_all(out, "**", "");
    out = replace_all(out, "`", "");
    if (use_color && color_mode() != "none") {
        if (out.rfind("# ", 0) == 0) out = col(Value(out), Value(std::string(C::BOLD) + C::CYAN));
    }
    return out;
}
static std::vector<std::string> wrap_text(const std::string& s, int n) {
    std::vector<std::string> out;
    std::string cur;
    int cw = 0;
    for (auto& ch : Value(s).iterable()) {
        int w = disp_width(ch.s);
        if (cw + w > n && !cur.empty()) { out.push_back(rstrip(cur)); cur.clear(); cw = 0; }
        cur += ch.s; cw += w;
    }
    if (!cur.empty()) out.push_back(rstrip(cur));
    return out;
}

void Doc::parse() { lines_ = split_lines(rstrip(text, "\n")); }
std::vector<std::string> Doc::lines(int width, bool color, const std::string& query, bool numbers) {
    std::vector<std::string> out;
    bool in_code = false;
    int n = 0;
    for (auto& raw : lines_) {
        std::string s = raw;
        if (s.rfind("```", 0) == 0) { in_code = !in_code; continue; }
        std::string prefix;
        if (s.rfind("# ", 0) == 0) prefix = "";
        else if (s.rfind("- ", 0) == 0 || s.rfind("* ", 0) == 0) prefix = "  ";
        std::string body = md_inline(s, color);
        if (in_code) body = "  " + body;
        auto wrapped = wrap_text(prefix + body, width);
        for (auto& l : wrapped) {
            std::string x = highlight_line(l, query, color);
            if (numbers) x = std::to_string(++n) + " │ " + x;
            out.push_back(x);
        }
    }
    return out;
}
std::string Doc::render(int width, bool color, const std::string& query, bool numbers) {
    return join_lines(lines(width, color, query, numbers));
}
int Doc::count() const { return (int)lines_.size(); }
Value Doc::toc() const {
    VList out;
    for (auto& l : lines_) if (l.rfind("#", 0) == 0) out.push_back(Value(trim(l.substr(l.find(' ')))));
    return Value::list(out);
}
Value Doc::search(const std::string& q) const {
    VList out;
    for (size_t i = 0; i < lines_.size(); ++i)
        if (lines_[i].find(q) != std::string::npos)
            out.push_back(Value::dict({{"line", Value((long long)i+1)}, {"text", Value(lines_[i])}}));
    return Value::list(out);
}

namespace md {
Doc parse(const std::string& text) { return Doc(text); }
std::vector<std::string> render_lines(const std::string& text, int width, bool color,
                                      const std::string& query, bool numbers) {
    return Doc(text).lines(width, color, query, numbers);
}
std::string render(const std::string& text, int width, bool color,
                   const std::string& query, bool numbers) {
    return Doc(text).render(width, color, query, numbers);
}
Value toc(const std::string& text) { return Doc(text).toc(); }
Value headings(const std::string& text) {
    VList out;
    for (auto& l : split_lines(text)) if (l.rfind("#", 0) == 0) out.push_back(Value(trim(l)));
    return Value::list(out);
}
Value search(const std::string& text, const std::string& q) { return Doc(text).search(q); }
std::vector<std::string> wrap(const std::string& s, int n) { return wrap_text(s, n); }
std::string strip(const std::string& s) { return strip_ansi(replace_all(replace_all(s, "**", ""), "`", "")); }
std::string highlight(const std::string& line, const std::string& query) { return highlight_line(line, query, true); }
}  // namespace md

namespace doc {
static const std::map<std::string, std::string>& docs() {
    static const std::map<std::string, std::string> d = {
        {"README", "# Vapor\n\nIndependent terminal UI engine.\n\n## Quick start\n\n- ui.define_component\n- ui.create_app\n- app.render()\n"},
        {"vapor", "# Vapor IR\n\nCompile-time template to line ops; zero runtime VNode.\n\n## Segments\n\n- static / dynamic / vnode\n"},
        {"sgr", "# SGR\n\nStyle, parse, strip, fold, diff and OSC8 hyperlinks.\n"},
        {"i18n", "# i18n\n\nzh / en / ru bundles with en fallback.\n"}
    };
    return d;
}
Value doc_list() {
    VList o;
    for (auto& kv : docs()) o.push_back(Value(kv.first));
    return Value::list(o);
}
std::string doc_resolve(const std::string& name) {
    auto& d = docs();
    return d.count(name) ? name : (d.count(upper(name)) ? upper(name) : "");
}
std::string doc_read(const std::string& name) {
    std::string v = host::vfs_read("/docs/" + name + ".md");
    if (!v.empty()) return v;                 // 宿主 VFS 优先
    auto key = doc_resolve(name);
    auto& d = docs();
    return key.empty() ? "" : d.at(key);
}
bool doc_exists(const std::string& name) {
    return !doc_resolve(name).empty() || host::vfs_exists("/docs/" + name + ".md");
}
Value doc_toc(const std::string& name) { return md::toc(doc_read(name)); }
Value doc_headings(const std::string& name) { return md::headings(doc_read(name)); }
Value doc_search(const std::string& q) {
    VList o;
    for (auto& kv : docs()) {
        Value r = Doc(kv.second).search(q);
        for (auto& x : r.items()) {
            VDict d = x.fields();
            d["doc"] = Value(kv.first);
            o.push_back(Value::dict(d));
        }
    }
    return Value::list(o);
}
std::string doc_render(const std::string& name, int width, bool color, const std::string& query) {
    return md::render(doc_read(name), width, color, query);
}
std::vector<std::string> doc_lines(const std::string& name, int width, bool color, const std::string& query) {
    return md::render_lines(doc_read(name), width, color, query);
}
}  // namespace doc

std::vector<std::string> md_render_node(const Value& node, State& st, App* app, int width) {
    (void)app;
    VDict p;
    if (is_vnode(node)) p = vnode_props(node);
    std::string text = p.count("text") ? p["text"].str() : (is_vnode(node) ? vnode_text(node).str() : node.str());
    if (text.find("{{") != std::string::npos) {
        Ctx c = st.ctx();
        text = interp(text, c);
    }
    return md::render_lines(text, width, true);
}

}  // namespace vapor
