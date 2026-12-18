// -*- coding: utf-8 -*-
// Vapor C++ — color.hpp
// 对应 parts/10_color.py：C / col / color / 颜色模式
#pragma once
#include "vapor/value.hpp"
#include <map>
#include <string>
#include <vector>

namespace vapor {

struct RGB { int r, g, b; };

namespace C {
inline constexpr const char* RED = "\033[31m";
inline constexpr const char* GREEN = "\033[32m";
inline constexpr const char* YELLOW = "\033[33m";
inline constexpr const char* BLUE = "\033[34m";
inline constexpr const char* CYAN = "\033[36m";
inline constexpr const char* DIM = "\033[2m";
inline constexpr const char* BOLD = "\033[1m";
inline constexpr const char* RESET = "\033[0m";
inline constexpr const char* FAINT = "\033[2m";
inline constexpr const char* ITALIC = "\033[3m";
inline constexpr const char* UNDERLINE = "\033[4m";
inline constexpr const char* BLINK = "\033[5m";
inline constexpr const char* BLINK_FAST = "\033[6m";
inline constexpr const char* REVERSE = "\033[7m";
inline constexpr const char* HIDDEN = "\033[8m";
inline constexpr const char* STRIKE = "\033[9m";
inline constexpr const char* FRAKTUR = "\033[20m";
inline constexpr const char* UNDERLINE2 = "\033[21m";
inline constexpr const char* NO_BOLD = "\033[22m";
inline constexpr const char* NO_ITALIC = "\033[23m";
inline constexpr const char* NO_UNDERLINE = "\033[24m";
inline constexpr const char* NO_BLINK = "\033[25m";
inline constexpr const char* NO_REVERSE = "\033[27m";
inline constexpr const char* NO_HIDDEN = "\033[28m";
inline constexpr const char* NO_STRIKE = "\033[29m";
inline constexpr const char* BLACK = "\033[30m";
inline constexpr const char* WHITE = "\033[37m";
inline constexpr const char* BG_BLACK = "\033[40m";
inline constexpr const char* BG_RED = "\033[41m";
inline constexpr const char* BG_GREEN = "\033[42m";
inline constexpr const char* BG_YELLOW = "\033[43m";
inline constexpr const char* BG_BLUE = "\033[44m";
inline constexpr const char* BG_MAGENTA = "\033[45m";
inline constexpr const char* BG_CYAN = "\033[46m";
inline constexpr const char* BG_WHITE = "\033[47m";
inline constexpr const char* FG_DEFAULT = "\033[39m";
inline constexpr const char* BG_DEFAULT = "\033[49m";
inline constexpr const char* OVERLINE = "\033[53m";
inline constexpr const char* NO_OVERLINE = "\033[55m";
std::string rgb(int r, int g, int b, bool fg = true);
std::string x256(int n, bool fg = true);
std::string hex(const std::string& s, bool fg = true);
std::string paint(const std::string& text, const Value& spec = Value());
std::string mode();
}  // namespace C

struct Color {
    static const std::vector<std::string>& MODES();
    std::string mode() const;
    std::string set_mode(const std::string& m);
    bool enabled() const;
    bool truecolor() const;
    bool is256() const;
    Value detect() const;
    RGB to_rgb(const Value& spec) const;
    int cube(int r, int g, int b) const;
    int gray_index(int v) const;
    int nearest256(int r, int g, int b) const;
    RGB from256(int n) const;
    int nearest_basic(int r, int g, int b) const;
    std::string code_for(const Value& spec, bool fg = true) const;
    std::string rgb(int r, int g, int b, bool fg = true) const;
    std::string hex(const std::string& s, bool fg = true) const;
    std::string x256(int n, bool fg = true) const;
    std::string gray(int v, bool fg = true) const;
    std::string paint(const Value& text, const Value& spec = Value(),
                      const Value& bg = Value(), bool bold = false, bool dim = false,
                      bool underline = false, bool italic = false, bool reverse = false) const;
    std::string strip(const std::string& s) const;
    RGB mix(const Value& a, const Value& b, double t = 0.5) const;
    RGB lighten(const Value& spec, double t = 0.25) const;
    RGB darken(const Value& spec, double t = 0.25) const;
    RGB complement(const Value& spec) const;
    std::string to_hex(const Value& spec) const;
    std::vector<std::string> ramp(const Value& a, const Value& b, int n = 8) const;
    std::string gradient(const std::string& text, const Value& a, const Value& b,
                         bool bold = false) const;
    std::string swatch(int width = 32) const;
    std::string demo() const;
    VDict names() const;
};

extern Color color;                       // 全局色彩实例，等价 Python `color`
std::string col(const Value& text, const Value& code = Value());
std::string color_mode();                 // 内部 _color_mode()
bool color_name_exists(const std::string& s);

}  // namespace vapor
