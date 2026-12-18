// -*- coding: utf-8 -*-
// Vapor C++ — expr.hpp
// 对应 parts/60_reactive.py 里的 _eval / _ae / _ctx：模板表达式求值。
// 自带一个小型 Python 表达式子集解释器（不依赖宿主 Python）：字面量、名字、
// 属性/下标/调用、算术/比较/逻辑运算、三元表达式、列表/字典字面量与常用内建。
#pragma once
#include "vapor/value.hpp"

namespace vapor {

// 等价 _eval(expr, ctx)：异常被渲染成 "<TypeError: ...>" 风格字符串
Value eval(const std::string& expr, Ctx& ctx);
Value eval(const std::string& expr, const Ctx& ctx);

// 名字/属性/方法分派，供组件与 State 使用
Value attr_of(const Value& self, const std::string& name);
Value call_value(const Value& fn, std::vector<Value> args);
// 把内建函数与常量注入 ctx（等价 _EVAL_BUILTINS）
void install_builtins(Ctx& ctx);
// 静态分析：表达式读到了哪些名字（等价 _vapor_deps）
std::vector<std::string> expr_deps(const std::string& expr);

}  // namespace vapor
