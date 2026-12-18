// -*- coding: utf-8 -*-
// Vapor C++ — r14_ext.hpp
// R14：动画时间轴 / 页面栈与 store / CSS 语义 / 跨文件模块系统。
// 公共稳定接口全部在 expr_abi.h（纯 C）；本头文件仅引擎各模块接入用。
#pragma once
#include "vapor/expr_abi.h"
#include <cstdint>
#include <string>
#include <vector>

namespace vapor {
namespace r14 {

void fill_r14(vapor_abi_t& a);
uint32_t revision();
/* 命名能力（caps 已满，走 r13 的 capability_query） */
std::vector<std::string> capability_names();
/* App::do_render 帧接线：默认关闭，装了动画/页面后才有行为 */
void frame_begin(uint64_t render_seq);
/* 动画时间轴在 attention::settle 之前把活动组件塞进脏集合 */
void note_anim_dirty();
/* 页面当前作用域：非当前页自然降权甚至 SKIP */
std::string active_page();
std::vector<std::string> active_tags();
bool scope_active();

}  // namespace r14
}  // namespace vapor
