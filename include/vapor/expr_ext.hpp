// -*- coding: utf-8 -*-
// Vapor C++ — expr_ext.hpp
// 模板表达式扩展 ABI 的 C++ 侧：引擎内部集成点 + 宿主注册薄封装。
// 公共稳定接口是 expr_abi.h（纯 C）；本头文件是可选的 C++ 便利层。
#pragma once
#include "vapor/expr_abi.h"
#include "vapor/value.hpp"
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace vapor {
namespace ext {

// ---- 引擎内部集成点（由 expr.cpp 调用，实现在 expr_abi.cpp） --------------
// 把 C ABI 全局扩展表里的函数/常量注入求值上下文（install_builtins 尾部）
void install(Ctx& ctx);
// 扩展名集合，供 expr_deps 排除内建名（否则会被误判为 state 依赖）
std::vector<std::string> names();
// 扩展属性钩子；handled=true 表示已命中，out 即为结果
Value attr(const Value& self, const std::string& name, bool* handled);

// ---- C++ 宿主便利封装 ------------------------------------------------------
// 值句柄 RAII（所有权：构造即持有，析构 release）
class Handle {
public:
    Handle() = default;
    explicit Handle(vapor_value_t* h) : h_(h) {}
    ~Handle() { if (h_) vapor_value_release(h_); }
    Handle(Handle&& o) noexcept : h_(o.h_) { o.h_ = nullptr; }
    Handle& operator=(Handle&& o) noexcept {
        if (this != &o) { if (h_) vapor_value_release(h_); h_ = o.h_; o.h_ = nullptr; }
        return *this;
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    vapor_value_t* get() const { return h_; }
    vapor_value_t* release() { auto p = h_; h_ = nullptr; return p; }
    explicit operator bool() const { return h_ != nullptr; }
private:
    vapor_value_t* h_ = nullptr;
};

// 把 C++ 值转成 ABI 句柄（返回新句柄，归调用者）
Handle to_handle(const Value& v);
// 把 ABI 句柄转成 C++ 值（句柄为借用）
Value from_handle(const vapor_value_t* h);

// 用 C++ lambda 注册扩展函数（签名与 VFn 一致，自动做句柄↔Value 转换）
// min_args / max_args：-1 表示不限；重名时后者覆盖前者。
vapor_status_t register_function(
    const std::string& name,
    std::function<Value(std::vector<Value>)> fn,
    int min_args = 0, int max_args = -1,
    const std::string& doc = "");

vapor_status_t register_constant(const std::string& name, const Value& v);
vapor_status_t unregister(const std::string& name);
size_t count();
std::vector<std::string> name_list();

// 上下文 RAII
class Context {
public:
    explicit Context(bool with_defaults = true)
        : c_(with_defaults ? vapor_ctx_new_default() : vapor_ctx_new()) {}
    ~Context() { if (c_) vapor_ctx_free(c_); }
    Context(Context&&) = delete;
    Context(const Context&) = delete;
    vapor_ctx_t* get() const { return c_; }
private:
    vapor_ctx_t* c_;
};

// 直接用 C++ 类型求值（走 ABI，等价于 vapor::eval 但带扩展表）
Value evaluate(const std::string& expr, vapor_ctx_t* ctx = nullptr);

}  // namespace ext
}  // namespace vapor
