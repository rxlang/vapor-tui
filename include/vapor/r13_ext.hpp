// -*- coding: utf-8 -*-
// Vapor C++ — r13_ext.hpp
// R13：caps 后继机制 / A2 / A4 / C3 / D1 / D2 / D4 / D5 / 结构化 commit。
#pragma once
#include "vapor/expr_abi.h"
#include "vapor/value.hpp"
#include <string>
#include <vector>

namespace vapor {
struct App;
namespace r13 {

void fill_r13(vapor_abi_t& a);
uint32_t revision();
int32_t capability_query(const std::string& name);
Value capability_names_value();
int32_t capability_count();
void declare_capabilities(const std::vector<std::string>& names);

/* D4：<GraphicError> 升格为 trace 总线来源（由 graphic.cpp::err 调用） */
void trace_graphic_error(const std::string& msg);

/* D2：语法扩展与 parser provider —— 由 expr.cpp::eval 入口调用 */
std::string syntax_expand(const std::string& expr);
bool provider_eval(const std::string& expr, Ctx& ctx, Value& out);
std::vector<std::string> provider_deps(const std::string& expr);
void install_provider_builtins(Ctx& ctx);
int32_t parser_installed();

/* A2：注意力驱动 auto_refresh / 帧预算闭合 */
double attention_auto_refresh(App* p, double sec);
double auto_refresh_tick(App* p, double now);
double frame_budget_ms(double ms);
Value frame_timing_value();
void note_frame_timing(double us);

/* R11 §7：commit 五步整体迁到结构化面（由 graphic.cpp::commit_frame 调用） */
bool structured_default();
Value commit_value();

}  // namespace r13
}  // namespace vapor
