// -*- coding: utf-8 -*-
// Vapor C++ — host.hpp
// 对应 _bindings.py 的宿主注入面：VFS / 包管理 / 事件钩子 / 调试 / 配置。
// 独立运行时提供可用的中性默认实现（不再是空值占位），宿主仍可用 configure 覆盖。
#pragma once
#include "vapor/value.hpp"
#include <string>
#include <vector>

namespace vapor {
namespace host {

// 注入 bindings.B 与表达式 ctx 的宿主对象字典（懒初始化、可覆盖）
VDict api();
Value configure_json(const std::string& text);
Value configure_file(const std::string& path);

// ---- VFS：内存文件 + 本地目录挂载 -----------------------------------------
bool vfs_mount(const std::string& name, const std::string& root);
bool vfs_write(const std::string& path, const std::string& data);
std::string vfs_read(const std::string& path);
bool vfs_exists(const std::string& path);
bool vfs_remove(const std::string& path);
Value vfs_list(const std::string& dir = "/");
Value vfs_info();

// ---- 包管理 ---------------------------------------------------------------
Value pkg_install(const std::string& name, const Value& meta = Value());
bool pkg_remove(const std::string& name);
Value pkg_info(const std::string& name = "");
Value pkg_list();

// ---- 事件钩子（mpx） ------------------------------------------------------
Value mpx_hook_add(const std::string& event, VFn fn);
Value mpx_fire(const std::string& event, const Value& payload = Value());
Value mpx_info();

// ---- 调试与统计 -----------------------------------------------------------
void debug_log(const std::string& msg);
Value debug_trace(int limit = 20, bool clear = false);
Value host_info();

}  // namespace host
}  // namespace vapor
