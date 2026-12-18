// -*- coding: utf-8 -*-
// Vapor C++ — sgr.hpp
// 对应 parts/120_sgr.py：Style / mozg.sgr 等价 API
#pragma once
#include "vapor/value.hpp"
#include <map>
#include <string>
#include <vector>

namespace vapor {

class Style {
public:
    Style() = default;
    Style(std::string name, std::vector<std::string> codes = {}, std::string link = "")
        : name_(std::move(name)), codes_(std::move(codes)), link_(std::move(link)) {}
    static Style make(const Value& fg = Value(), const Value& bg = Value(),
                      const Value& link = Value(), const VDict& flags = {});
    Style fg(const Value& spec) const;
    Style bg(const Value& spec) const;
    Style rgb(int r, int g, int b, bool fg = true) const;
    Style x256(int n, bool fg = true) const;
    Style on(const std::string& name, bool value = true) const;
    Style off(const std::string& name) const { return on(name, false); }
    Style bold(bool v = true) const { return on("bold", v); }
    Style dim(bool v = true) const { return on("dim", v); }
    Style italic(bool v = true) const { return on("italic", v); }
    Style underline(bool v = true) const { return on("underline", v); }
    Style double_underline(bool v = true) const { return on("double_underline", v); }
    Style strike(bool v = true) const { return on("strike", v); }
    Style reverse(bool v = true) const { return on("reverse", v); }
    Style blink(bool v = true) const { return on("blink", v); }
    Style overline(bool v = true) const { return on("overline", v); }
    Style hidden(bool v = true) const { return on("hidden", v); }
    Style link(const std::string& url) const;
    std::string reset() const { return "\033[0m"; }
    std::string code() const;
    std::string apply(const std::string& text) const;
    std::string operator()(const std::string& text) const { return apply(text); }
    std::string wrap(const std::string& text) const { return apply(text); }
    std::string operator+(const std::string& text) const { return apply(text); }
    Style operator+(const Style& o) const;
    Style operator|(const Style& o) const { return *this + o; }
    std::string repr() const;
    const std::string& name() const { return name_; }
    const std::vector<std::string>& codes() const { return codes_; }
    const std::string& link_url() const { return link_; }

private:
    std::string name_;
    std::vector<std::string> codes_;
    std::string link_;
    Style clone() const;
    Style add(const std::string& code) const;
};
Style style(const Value& fg = Value(), const Value& bg = Value(),
            const Value& link = Value(), const VDict& flags = {});

namespace sgr {
Value parse(const std::string& seq);
std::string strip(const std::string& text);
std::string fold(const std::string& data);
std::string normalize(const std::string& text);
std::string diff(const std::string& prev, const std::string& nxt);
std::string diff(const Style& prev, const Style& nxt);
std::string hyperlink(const std::string& text, const std::string& url, const Value& spec = Value());
std::string fg(const Value& spec);
std::string bg(const Value& spec);
std::string rgb(int r, int g, int b, bool fg = true);
std::string x256(int n, bool fg = true);
VDict stats();
bool enable(bool on = true);
const std::map<std::string, std::string>& codes();
}  // namespace sgr

std::string sgr_parse_str(const std::string& seq);   // 便捷别名
Value sgr_parse(const std::string& seq);
std::string sgr_strip(const std::string& text);
std::string sgr_fold(const std::string& data);
std::string sgr_normalize(const std::string& text);
std::string sgr_diff(const std::string& prev, const std::string& nxt);
std::string sgr_hyperlink(const std::string& text, const std::string& url);
std::string sgr_fg(const Value& spec);
std::string sgr_bg(const Value& spec);
std::string sgr_rgb(int r, int g, int b, bool fg = true);
std::string sgr_x256(int n, bool fg = true);
VDict sgr_stats();
bool sgr_enable(bool on = true);

}  // namespace vapor
