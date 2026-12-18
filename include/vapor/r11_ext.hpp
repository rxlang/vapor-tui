// -*- coding: utf-8 -*-
// Vapor C++ — r11_ext.hpp
// R11：C1 Cell 网格 + Layer + 脏区 + z-index 合成 / C2 指令总线 / C3 图形句柄 / D3 探测可配。
// 用户明确允许放宽红线：结构化绘制面是新表旁路，旧字节路径保留为回落。
#pragma once
#include "vapor/expr_abi.h"
#include "vapor/value.hpp"
#include <string>
#include <vector>

namespace vapor {
namespace r11 {

uint32_t caps_bits();
void fill_r11(vapor_abi_t& a);

/* C1：网格诊断视图（供 app_json("cell_grid") / draw_frame） */
Value grid_value();
/* C2：结构化帧描述（compose 期生成，交给 backend 而非拼 ANSI） */
std::string frame_description();
/* C3：本帧图形句柄变更（与帧 diff 联动） */
Value graphics_value();
/* D4：把结构化 compose 结果汇入 R10 trace 总线 */
void trace_bridge(const std::string& message);

/* D3：探测可配 —— 由 graphic.cpp::run_probe 消费 */
std::string probe_queries();            // 内置序列或宿主自定义（\n 分隔）
std::string xtversion_whitelist();      // \n 分隔的 term 名
int32_t probe_timeout_ms();
bool probe_configured();
/* 白名单命中判定：返回 backend 提示（0=未命中） */
int32_t whitelist_backend(const std::string& ver_lower);

}  // namespace r11
}  // namespace vapor
