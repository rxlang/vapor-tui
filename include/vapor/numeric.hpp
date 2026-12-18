// -*- coding: utf-8 -*-
// Vapor C++ — numeric.hpp
// 基于 exprtk 单头文件：数学表达式解析（三角、指数、条件、比较、布尔逻辑）。
#pragma once
#include "vapor/value.hpp"
#include <map>
#include <string>

namespace vapor {

// 变量表 → 数值结果；解析/求值失败返回 quiet NaN
double numeric_eval(const std::string& expr,
                    const std::map<std::string, double>& vars = {});
bool numeric_valid(const std::string& expr);
// 把 Vapor Ctx 中的数值项转成变量表后求值，返回 Value（Real / None）
Value numeric_value(const std::string& expr, const Ctx& ctx);

}  // namespace vapor
