// -*- coding: utf-8 -*-
#include "vapor/sgr.hpp"
#include "vapor/color.hpp"
#include "vapor/util.hpp"
#include <algorithm>
#include <regex>

namespace vapor {

static const std::map<std::string, std::pair<int,int>>& flag_codes() {
    static const std::map<std::string, std::pair<int,int>> m = {
        {"bold",{1,22}}, {"faint",{2,22}}, {"dim",{2,22}}, {"italic",{3,23}},
        {"fraktur",{20,23}}, {"underline",{4,24}}, {"double_underline",{21,24}},
        {"blink",{5,25}}, {"blink_fast",{6,25}}, {"reverse",{7,27}},
        {"hidden",{8,28}}, {"strike",{9,29}}, {"overline",{53,55}}};
    return m;
}

Style Style::clone() const { return Style(name_, codes_, link_); }
Style Style::add(const std::string& c) const {
    Style o = clone();
    if (!c.empty()) o.codes_.push_back(c);
    return o;
}
Style Style::make(const Value& fg, const Value& bg, const Value& link, const VDict& flags) {
    Style o;
    if (!fg.is_none()) o = o.add(color.code_for(fg, true));
    if (!bg.is_none()) o = o.add(color.code_for(bg, false));
    if (!link.is_none()) o.link_ = link.str();
    for (auto& kv : flags) {
        auto it = flag_codes().find(kv.first);
        if (it == flag_codes().end()) continue;
        o = o.add(std::string("\033[") + std::to_string(kv.second.truthy() ? it->second.first : it->second.second) + "m");
    }
    return o;
}
Style Style::fg(const Value& spec) const { return add(color.code_for(spec, true)); }
Style Style::bg(const Value& spec) const { return add(color.code_for(spec, false)); }
Style Style::rgb(int r, int g, int b, bool fg) const { return add(color.rgb(r,g,b,fg)); }
Style Style::x256(int n, bool fg) const { return add(color.x256(n,fg)); }
Style Style::on(const std::string& name, bool value) const {
    auto it = flag_codes().find(lower(name));
    if (it == flag_codes().end()) return clone();
    return add(std::string("\033[") + std::to_string(value ? it->second.first : it->second.second) + "m");
}
Style Style::link(const std::string& url) const { Style o = clone(); o.link_ = url; return o; }
std::string Style::code() const {
    std::string o;
    for (auto& c : codes_) o += c;
    return o;
}
std::string Style::apply(const std::string& text) const {
    std::string c = code();
    if (c.empty() && link_.empty()) return text;
    std::string pre, post;
    if (!link_.empty()) {
        pre += "\033]8;;" + link_ + "\033\\";
        post = "\033]8;;\033\\" + post;
    }
    if (!c.empty()) { pre += c; post = "\033[0m" + post; }
    return pre + text + post;
}
Style Style::operator+(const Style& o) const {
    Style r = clone();
    r.codes_.insert(r.codes_.end(), o.codes_.begin(), o.codes_.end());
    if (!o.link_.empty()) r.link_ = o.link_;
    return r;
}
std::string Style::repr() const {
    return "<Style " + (name_.empty() ? "anonymous" : name_) + " codes=" +
           std::to_string(codes_.size()) + (link_.empty() ? "" : " link='" + link_ + "'") + ">";
}
Style style(const Value& fg, const Value& bg, const Value& link, const VDict& flags) {
    return Style::make(fg, bg, link, flags);
}

static VDict g_fold_stats = {{"calls", Value(0)}, {"bytes_in", Value(0)}, {"bytes_out", Value(0)}};
static bool g_fold_on = true;

namespace sgr {
Value parse(const std::string& seq) {
    static const std::regex re("\x1b\\[([0-9;]*)m");
    std::vector<VList> groups;
    std::sregex_iterator it(seq.begin(), seq.end(), re), end;
    for (; it != end; ++it) {
        VList parts;
        for (auto& x : split((*it)[1].str(), ';')) {
            if (x.empty()) continue;
            try { parts.push_back(Value((long long)std::stoll(x))); } catch (...) {}
        }
        groups.push_back(std::move(parts));
    }
    if (groups.size() == 1) return Value::list(groups[0]);
    VList out;
    for (auto& g : groups) out.push_back(Value::list(g));
    return Value::list(out);
}
std::string strip(const std::string& text) { return strip_ansi(text); }
std::string fold(const std::string& data) {
    if (!g_fold_on) return data;
    g_fold_stats["calls"] = Value(g_fold_stats["calls"].integer() + 1);
    g_fold_stats["bytes_in"] = Value(g_fold_stats["bytes_in"].integer() + (long long)data.size());
    std::string r = fold_sgr(data);
    g_fold_stats["bytes_out"] = Value(g_fold_stats["bytes_out"].integer() + (long long)r.size());
    return r;
}
std::string normalize(const std::string& text) { return normalize_sgr(text); }
std::string diff(const std::string& prev, const std::string& nxt) {
    if (prev == nxt) return "";
    if (!prev.empty() && nxt.rfind(prev, 0) == 0) return nxt.substr(prev.size());
    if (prev.empty()) return nxt;
    return "\033[0m" + nxt;
}
std::string diff(const Style& prev, const Style& nxt) { return diff(prev.code(), nxt.code()); }
std::string hyperlink(const std::string& text, const std::string& url, const Value& spec) {
    Style st = Style().link(url);
    if (!spec.is_none()) st = st.fg(spec);
    return st.apply(text);
}
std::string fg(const Value& spec) { return color.code_for(spec, true); }
std::string bg(const Value& spec) { return color.code_for(spec, false); }
std::string rgb(int r, int g, int b, bool fg) { return color.rgb(r,g,b,fg); }
std::string x256(int n, bool fg) { return color.x256(n,fg); }
VDict stats() { return g_fold_stats; }
bool enable(bool on) { g_fold_on = on; return g_fold_on; }
const std::map<std::string, std::string>& codes() {
    static const std::map<std::string, std::string> m = []{
        std::map<std::string, std::string> x = {
            {"RESET","\033[0m"}, {"BOLD","\033[1m"}, {"FAINT","\033[2m"},
            {"ITALIC","\033[3m"}, {"UNDERLINE","\033[4m"}, {"BLINK","\033[5m"},
            {"BLINK_FAST","\033[6m"}, {"REVERSE","\033[7m"}, {"HIDDEN","\033[8m"},
            {"STRIKE","\033[9m"}, {"FRAKTUR","\033[20m"}, {"UNDERLINE2","\033[21m"},
            {"NO_BOLD","\033[22m"}, {"NO_ITALIC","\033[23m"}, {"NO_UNDERLINE","\033[24m"},
            {"NO_BLINK","\033[25m"}, {"NO_REVERSE","\033[27m"}, {"NO_HIDDEN","\033[28m"},
            {"NO_STRIKE","\033[29m"}, {"FG_DEFAULT","\033[39m"}, {"BG_DEFAULT","\033[49m"},
            {"OVERLINE","\033[53m"}, {"NO_OVERLINE","\033[55m"}};
        const char* names[8] = {"BLACK","RED","GREEN","YELLOW","BLUE","MAGENTA","CYAN","WHITE"};
        for (int i = 0; i < 8; ++i) {
            x[names[i]] = "\033[" + std::to_string(30+i) + "m";
            x["BG_"+std::string(names[i])] = "\033[" + std::to_string(40+i) + "m";
            x["BRIGHT_"+std::string(names[i])] = "\033[" + std::to_string(90+i) + "m";
            x["BG_BRIGHT_"+std::string(names[i])] = "\033[" + std::to_string(100+i) + "m";
        }
        return x;
    }();
    return m;
}
}  // namespace sgr

Value sgr_parse(const std::string& seq) { return sgr::parse(seq); }
std::string sgr_parse_str(const std::string& seq) { return sgr::parse(seq).str(); }
std::string sgr_strip(const std::string& text) { return sgr::strip(text); }
std::string sgr_fold(const std::string& data) { return sgr::fold(data); }
std::string sgr_normalize(const std::string& text) { return sgr::normalize(text); }
std::string sgr_diff(const std::string& prev, const std::string& nxt) { return sgr::diff(prev, nxt); }
std::string sgr_hyperlink(const std::string& text, const std::string& url) { return sgr::hyperlink(text, url); }
std::string sgr_fg(const Value& spec) { return sgr::fg(spec); }
std::string sgr_bg(const Value& spec) { return sgr::bg(spec); }
std::string sgr_rgb(int r, int g, int b, bool fg) { return sgr::rgb(r,g,b,fg); }
std::string sgr_x256(int n, bool fg) { return sgr::x256(n,fg); }
VDict sgr_stats() { return sgr::stats(); }
bool sgr_enable(bool on) { return sgr::enable(on); }

}  // namespace vapor
