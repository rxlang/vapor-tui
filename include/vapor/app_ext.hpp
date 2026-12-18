// -*- coding: utf-8 -*-
// Vapor C++ — app_ext.hpp
// R3（App 控制面 + 组件渲染器 ABI）的 C++ 内部集成点。
// 公共稳定接口全部在 expr_abi.h（纯 C）。
#pragma once
#include "vapor/abi_handles.hpp"
#include <cstdint>
#include <string>

namespace vapor {
namespace appabi {

// 由 expr_abi.cpp 调用：填 vapor_abi_table 的 R3 字段、返回能力位
void fill_r3(vapor_abi_t& a);
uint32_t caps_r3();

// 由 vnode.cpp 调用：该 tag 是否由 C ABI 注册（优先于硬编码 tag 渲染分支）
bool is_abi_component(const std::string& tag);

// 插件生命周期联动：init 失败 / unload 时按 id 区间回滚组件注册
uint64_t component_checkpoint();
void component_rollback(uint64_t begin);

}  // namespace appabi
}  // namespace vapor
