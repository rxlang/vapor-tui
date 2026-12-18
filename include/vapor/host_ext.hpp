// -*- coding: utf-8 -*-
// Vapor C++ — host_ext.hpp
// R2（IO/终端后端 + 宿主服务 + 数据面）的 C++ 内部集成点与宿主薄封装。
// 公共稳定接口全部在 expr_abi.h（纯 C）；本头文件是引擎各模块接入用的桥梁。
#pragma once
#include "vapor/expr_abi.h"
#include <string>
#include <vector>
#include <cstdint>

#include "vapor/abi_handles.hpp"

namespace vapor {
namespace hostabi {

// ---- 由 expr_abi.cpp 调用，实现在 host_abi.cpp --------------------------------
void fill_r2(vapor_abi_t& a);      // 填 vapor_abi_table 的 R2 字段
uint32_t caps_r2();                // R2 能力位

// ---- IO / 终端后端接入点（未安装或不提供该项时返回 false，调用方回落） --------
bool io_write(const std::string& bytes);   // 返回 true = 已被后端消费
bool io_flush();
bool io_dimensions(int& w, int& h);
bool io_is_tty(bool& live);
bool io_read_key(double timeout, std::string& out);
bool io_now(double& seconds);
bool io_installed();

// ---- 宿主服务表接入点 ------------------------------------------------------
bool host_installed();
bool host_has_group(const std::string& group);
// 返回 true = 宿主已处理（out 有效）；false = 未命中/未安装，调用方回落中性实现
bool host_call(const std::string& group, const std::string& method,
               const std::vector<Value>& args, Value& out, bool& failed);
std::vector<std::string> host_groups();

}  // namespace hostabi
}  // namespace vapor
