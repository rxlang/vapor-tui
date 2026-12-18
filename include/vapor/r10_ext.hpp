// -*- coding: utf-8 -*-
// Vapor C++ — r10_ext.hpp
// R10：A5 响应式只读诊断 / B1 滚动契约 / B2 终端杂项 / D4 trace 总线。
// 只新增「带 struct_size+abi_version 打头的描述符」+ 纯函数表末尾追加，
// 绝不改动任何既有描述符尺寸、vapor_io_t、tty_out 调用点、commit 五步。
#pragma once
#include "vapor/expr_abi.h"
#include "vapor/value.hpp"
#include <string>

namespace vapor {
struct App;
namespace r10 {

uint32_t caps_bits();
void fill_r10(vapor_abi_t& a);

/* A5：响应式只读诊断快照（挂 app_json 视图 "reactive_diag"） */
Value reactive_diag_value(App* p);
/* D4：统一 trace 总线入口，供 term_misc / scroll / frame_history 汇入 */
void trace_bus_emit(const std::string& source, const std::string& message);
Value trace_history_value();
/* D4：汇入既有旁路的快照（task_trace / attention / io_stats / debug_trace） */
void trace_bus_ingest();

}  // namespace r10
}  // namespace vapor
