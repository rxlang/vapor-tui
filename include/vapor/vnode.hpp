// -*- coding: utf-8 -*-
// Vapor C++ — vnode.hpp
// 对应 parts/70_vnode.py：_interp / _parse_attrs / _render_node /
// _template_node / auto_table
#pragma once
#include "vapor/reactive.hpp"
#include <string>
#include <utility>
#include <vector>

namespace vapor {

std::string interp(const std::string& text, Ctx& ctx);
// shlex 等价拆分：返回 (文本, 属性字典)
std::pair<std::string, VDict> parse_attrs(const std::string& s);
Value prop_value(const std::string& k, const Value& v, State& st, App* app, const VDict& extra);
bool cond_ok(const Value& cond, State& st, Ctx& ctx);
std::string paint_text(const std::string& s, const Value& code, const VDict& p);
std::vector<std::string> auto_table(const Value& rows, const Value& headers = Value(),
                                    int max_width = 80, int gap = 2, int min_col = 3,
                                    const Value& align = Value(), bool border = true);
std::vector<std::string> render_node(const Value& node, State& st, App* app,
                                     int width, const VDict& extra = {});
Value template_node(const std::string& tpl, State& st, App* app);
Value text_node(const std::string& text, const VDict& attrs, State& st, App* app,
                const VDict& extra);

}  // namespace vapor
