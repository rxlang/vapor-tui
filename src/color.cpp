// -*- coding: utf-8 -*-
#include "vapor/color.hpp"
#include "vapor/util.hpp"
#include "vapor/tty.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <regex>
#include <stdexcept>

namespace vapor {

Color color;

static std::string g_mode_override;
static const std::vector<std::string> kModes = {"none", "basic", "256", "truecolor"};
const std::vector<std::string>& Color::MODES() { return kModes; }

static const std::map<std::string, RGB>& color_names() {
    static const std::map<std::string, RGB> m = {
        {"black",{0,0,0}}, {"red",{205,49,49}}, {"green",{46,160,67}},
        {"yellow",{214,168,46}}, {"blue",{56,114,214}}, {"magenta",{176,88,176}},
        {"cyan",{48,164,176}}, {"white",{220,220,220}}, {"grey",{128,128,128}},
        {"gray",{128,128,128}}, {"orange",{230,126,34}}, {"purple",{142,92,205}},
        {"pink",{232,106,156}}, {"teal",{32,168,152}}, {"gold",{232,190,72}},
        {"lime",{150,205,60}}, {"brand",{96,220,210}}, {"mozg",{96,220,210}},
        {"crimson",{220,40,70}}, {"sky",{96,176,240}}, {"slate",{108,122,140}},
    };
    return m;
}
bool color_name_exists(const std::string& s) { return color_names().count(lower(s)) > 0; }

static std::string env(const char* k) {
    const char* v = std::getenv(k);
    return v ? std::string(v) : std::string();
}

std::string color_mode() {
    if (!g_mode_override.empty()) return g_mode_override;
    if (!env("NO_COLOR").empty()) return "none";
    std::string v = lower(trim(env("VAPOR_COLOR_MODE")));
    if (v == "none" || v == "basic" || v == "256" || v == "truecolor") return v;
    std::string ct = lower(env("COLORTERM"));
    if (ct == "truecolor" || ct == "24bit" || ct == "yes" || ct == "true") return "truecolor";
    std::string term = lower(env("TERM"));
    if (term.find("256color") != std::string::npos) return "256";
    if (term.find("color") != std::string::npos) return "basic";
    return "none";
}

std::string Color::mode() const { return color_mode(); }
std::string Color::set_mode(const std::string& m) {
    std::string x = lower(m);
    if (std::find(kModes.begin(), kModes.end(), x) == kModes.end())
        throw std::runtime_error("color: mode must be one of none/basic/256/truecolor");
    g_mode_override = x;
    return x;
}
bool Color::enabled() const { return mode() != "none"; }
bool Color::truecolor() const { return mode() == "truecolor"; }
bool Color::is256() const { return mode() == "256" || mode() == "truecolor"; }
Value Color::detect() const {
    return Value::dict({{"mode", Value(mode())}, {"term", Value(env("TERM"))},
        {"colorterm", Value(env("COLORTERM"))}, {"no_color", Value(!env("NO_COLOR").empty())},
        {"columns", Value(tty.width())}, {"lines", Value(tty.height())},
        {"truecolor", Value(truecolor())}, {"256", Value(is256())}});
}

static int clamp255(long long x) { return (int)std::max(0LL, std::min(255LL, x)); }

RGB Color::to_rgb(const Value& spec) const {
    if (spec.k == Value::K::List) {
        auto& a = spec.items();
        if (a.size() >= 3) return {clamp255(a[0].integer()), clamp255(a[1].integer()), clamp255(a[2].integer())};
    }
    if (spec.is_num() && spec.k != Value::K::Bool) return from256((int)spec.integer());
    if (spec.k == Value::K::Dict) return {200,200,200};
    std::string s = lower(trim(spec.str()));
    if (!s.empty() && s[0] == '#') {
        std::string h = s.substr(1);
        if (h.size() == 3) { std::string t; for (char c : h) { t += c; t += c; } h = t; }
        if (h.size() == 6) {
            try {
                return {std::stoi(h.substr(0,2), nullptr, 16),
                        std::stoi(h.substr(2,2), nullptr, 16),
                        std::stoi(h.substr(4,2), nullptr, 16)};
            } catch (...) {}
        }
    }
    auto it = color_names().find(s);
    if (it != color_names().end()) return it->second;
    if (s.rfind("rgb", 0) == 0 && s.find('(') != std::string::npos) {
        auto a = s.find('(') + 1, b = s.find(')');
        if (b != std::string::npos) {
            auto ps = split(s.substr(a, b - a), ',');
            if (ps.size() >= 3) {
                try { return {clamp255((long long)std::stod(ps[0])),
                              clamp255((long long)std::stod(ps[1])),
                              clamp255((long long)std::stod(ps[2]))}; } catch (...) {}
            }
        }
    }
    return {200,200,200};
}
int Color::cube(int r, int g, int b) const {
    auto q = [](int v) { return v < 48 ? 0 : (v < 115 ? 1 : (v < 156 ? 2 : (v < 196 ? 3 : (v < 235 ? 4 : 5)))); };
    return 16 + 36 * q(r) + 6 * q(g) + q(b);
}
int Color::gray_index(int v) const {
    return std::max(232, std::min(255, 232 + (int)((std::max(0, std::min(255, v)) - 8) / 10)));
}
int Color::nearest256(int r, int g, int b) const {
    if (std::abs(r-g) < 8 && std::abs(g-b) < 8 && std::abs(r-b) < 8) return gray_index(r);
    return cube(r, g, b);
}
RGB Color::from256(int n) const {
    n = std::max(0, std::min(255, n));
    static const int table[16][3] = {{0,0,0},{128,0,0},{0,128,0},{128,128,0},
        {0,0,128},{128,0,128},{0,128,128},{192,192,192},{128,128,128},{255,0,0},
        {0,255,0},{255,255,0},{0,0,255},{255,0,255},{0,255,255},{255,255,255}};
    if (n < 16) return {table[n][0], table[n][1], table[n][2]};
    if (n >= 232) { int v = 8 + (n - 232) * 10; return {v, v, v}; }
    n -= 16;
    int r = n / 36, g = (n % 36) / 6, b = n % 6;
    static const int step[6] = {0, 95, 135, 175, 215, 255};
    return {step[r], step[g], step[b]};
}
int Color::nearest_basic(int r, int g, int b) const {
    bool bright = std::max({r,g,b}) > 170;
    int idx = (r > g && r > b ? 1 : 0) + (g >= r && g > b ? 2 : 0) + (b > r && b > g ? 4 : 0);
    return (bright ? 90 : 30) + (idx ? idx : 7);
}
std::string Color::code_for(const Value& spec, bool fg) const {
    std::string m = mode();
    if (m == "none") return "";
    if (spec.k == Value::K::Str) {
        if (spec.s.rfind("\033[", 0) == 0) return spec.s;   // 已是 ANSI 码
        if (spec.s.empty()) return "";
    }
    RGB c = to_rgb(spec);
    const char* base = fg ? "38" : "48";
    if (m == "truecolor") return "\033[" + std::string(base) + ";2;" + std::to_string(c.r) + ";" + std::to_string(c.g) + ";" + std::to_string(c.b) + "m";
    if (m == "256") return "\033[" + std::string(base) + ";5;" + std::to_string(nearest256(c.r, c.g, c.b)) + "m";
    return "\033[" + std::to_string(nearest_basic(c.r, c.g, c.b) + (fg ? 0 : 10)) + "m";
}
std::string Color::rgb(int r, int g, int b, bool fg) const {
    return code_for(Value::list({Value(r), Value(g), Value(b)}), fg);
}
std::string Color::hex(const std::string& s, bool fg) const { return code_for(Value(s), fg); }
std::string Color::x256(int n, bool fg) const { return code_for(Value(n), fg); }
std::string Color::gray(int v, bool fg) const { return rgb(v,v,v,fg); }
std::string Color::paint(const Value& text, const Value& spec, const Value& bg,
                         bool bold, bool dim, bool underline, bool italic, bool reverse) const {
    std::string s = text.str();
    if (mode() == "none") return s;
    std::string codes;
    if (!spec.is_none()) codes += code_for(spec, true);
    if (!bg.is_none()) codes += code_for(bg, false);
    if (bold) codes += "\033[1m";
    if (dim) codes += "\033[2m";
    if (italic) codes += "\033[3m";
    if (underline) codes += "\033[4m";
    if (reverse) codes += "\033[7m";
    if (codes.empty()) return s;
    return codes + s + "\033[0m";
}
std::string Color::strip(const std::string& s) const { return strip_ansi(s); }
RGB Color::mix(const Value& a, const Value& b, double t) const {
    RGB x = to_rgb(a), y = to_rgb(b);
    t = std::max(0.0, std::min(1.0, t));
    auto lerp = [t](int p, int q) { return (int)std::lround(p + (q - p) * t); };
    return {lerp(x.r,y.r), lerp(x.g,y.g), lerp(x.b,y.b)};
}
RGB Color::lighten(const Value& spec, double t) const {
    return mix(spec, Value::list({Value(255),Value(255),Value(255)}), t);
}
RGB Color::darken(const Value& spec, double t) const {
    return mix(spec, Value::list({Value(0),Value(0),Value(0)}), t);
}
RGB Color::complement(const Value& spec) const { RGB c = to_rgb(spec); return {255-c.r,255-c.g,255-c.b}; }
std::string Color::to_hex(const Value& spec) const {
    RGB c = to_rgb(spec);
    char buf[16]; std::snprintf(buf, sizeof(buf), "#%02x%02x%02x", c.r, c.g, c.b);
    return buf;
}
std::vector<std::string> Color::ramp(const Value& a, const Value& b, int n) const {
    n = std::max(2, n);
    std::vector<std::string> out;
    for (int i = 0; i < n; ++i) {
        RGB c = mix(a, b, (double)i / (n - 1));
        out.push_back(to_hex(Value::list({Value(c.r),Value(c.g),Value(c.b)})));
    }
    return out;
}
std::string Color::gradient(const std::string& text, const Value& a, const Value& b, bool bold) const {
    if (mode() == "none") return text;
    VList chars = Value(text).iterable();
    int n = std::max(1, (int)chars.size() - 1);
    RGB ra = to_rgb(a), rb = to_rgb(b);
    std::string out;
    for (int i = 0; i < (int)chars.size(); ++i) {
        auto lerp = [i, n](int x, int y) { return (int)std::lround(x + (y - x) * (double)i / n); };
        RGB c{lerp(ra.r,rb.r), lerp(ra.g,rb.g), lerp(ra.b,rb.b)};
        out += paint(chars[i], Value::list({Value(c.r),Value(c.g),Value(c.b)}), Value(), bold);
    }
    return out;
}
std::string Color::swatch(int width) const {
    std::string m = mode();
    if (m == "none") return "color: (disabled)";
    if (m == "basic") {
        std::string o;
        for (int i = 0; i < 16; ++i) o += paint(Value("█"), Value(i));
        return o;
    }
    if (m == "256") {
        std::string o;
        for (int i = 0; i < std::min(width, 48); ++i) o += paint(Value("█"), Value(16+i));
        return o;
    }
    return gradient(repeat("█", width), Value("#ff5f5f"), Value("#5fffd7"));
}
std::string Color::demo() const {
    std::string m = mode();
    return join_lines({
        "color mode: " + m + "   term=" + (env("TERM").empty() ? "-" : env("TERM")) +
            "   COLORTERM=" + (env("COLORTERM").empty() ? "-" : env("COLORTERM")),
        "rgb    : " + paint(Value("  True Color RGB  "), Value::list({Value(255),Value(96),Value(96)}), Value(), true),
        "hex    : " + paint(Value("  #60dcd2  "), Value("#60dcd2")),
        "256    : " + paint(Value("  index 208  "), Value(208)),
        "bg     : " + paint(Value("  inverted  "), Value("#102030"), Value("#60dcd2")),
        "gradient: " + gradient("Мозг X CLI  ·  红橙黄绿青蓝紫", Value("#ff4d4d"), Value("#4dd2ff")),
        "swatch : " + swatch(28)});
}
VDict Color::names() const {
    VDict o;
    for (auto& kv : color_names()) o[kv.first] = Value::list({Value(kv.second.r),Value(kv.second.g),Value(kv.second.b)});
    return o;
}

std::string col(const Value& text, const Value& code) {
    if (code.is_none() || (code.k == Value::K::Str && code.s.empty())) return text.str();
    bool highlevel = false;
    if (code.is_num() && code.k != Value::K::Bool) highlevel = true;
    else if (code.k == Value::K::List) highlevel = true;
    else if (code.k == Value::K::Str) {
        const std::string& c = code.s;
        if (c.rfind("\033", 0) != 0 && (!c.empty() && (c[0] == '#' || color_name_exists(c) || c.rfind("rgb(",0)==0)))
            highlevel = true;
        else highlevel = false;
    }
    if (highlevel) return color.paint(text, code);
    if (!env("NO_COLOR").empty() || color_mode() == "none") return text.str();
    return code.str() + text.str() + C::RESET;
}

namespace C {
std::string rgb(int r, int g, int b, bool fg) { return color.code_for(Value::list({Value(r),Value(g),Value(b)}), fg); }
std::string x256(int n, bool fg) { return color.code_for(Value(n), fg); }
std::string hex(const std::string& s, bool fg) { return color.code_for(Value(s), fg); }
std::string paint(const std::string& text, const Value& spec) { return color.paint(Value(text), spec); }
std::string mode() { return color.mode(); }
}  // namespace C

}  // namespace vapor
