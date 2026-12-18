// -*- coding: utf-8 -*-
// Vapor C++ — abi_handles.hpp
// C ABI 所有 opaque 句柄的实体定义，仅 C++ 实现文件可见。
// 必须与 expr_abi.h 里的全局 struct tag 一致，因此定义在全局命名空间。
#pragma once
#include "vapor/expr_abi.h"
#include "vapor/value.hpp"
#include <cstdint>
#include <memory>
#include <string>

namespace vapor { struct RenderContext; struct App; }

struct vapor_value_s { vapor::Value v; };
struct vapor_ctx_s   { vapor::Ctx c; };
struct vapor_plugin_s {
    void* handle = nullptr;
    std::string path;
    void* user = nullptr;
    vapor_plugin_fini_fn fini = nullptr;
    uint64_t id_begin = 0, id_end = 0;   // 扩展注册表 id 区间
    uint64_t comp_id_begin = 0;          // 组件注册表 checkpoint（R3 插件回滚）
};
struct vapor_app_s {
    std::shared_ptr<vapor::App> app;
};
/* 组件渲染器回调期间的借用上下文；不可跨回调保存、不可由 C 侧释放 */
struct vapor_component_ctx_s {
    const vapor::RenderContext* rc = nullptr;
    uint64_t owner_begin = 0, owner_end = 0;   /* R4：组件来源插件 id 区间 */
};
