// -*- coding: utf-8 -*-
// Vapor C++ — components.hpp
// 对应 parts/90_components.py：RenderContext / 注册表 / 内置组件
#pragma once
#include "vapor/reactive.hpp"
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace vapor {

struct RenderContext {
    Value node;
    VDict p;
    std::vector<std::vector<std::string>> kids;
    std::string text, color;
    State* st = nullptr;
    App* app = nullptr;
    int width = 80;
    VDict extra;
    std::string tag;

    std::string line(const std::string& s = "") const;
    std::vector<std::string> lines(const Value& v) const;
    std::vector<std::string> child(int i) const;
    int measure(const std::string& s) const;
    std::string pad(const std::string& s, int n) const;
    std::string clip(const std::string& s, int n) const;
    std::vector<std::string> wrap(const std::string& s, int n) const;
    Value eval(const Value& expr) const;
    std::string interp(const Value& s) const;
    VList as_list(const Value& v) const;
    int as_int(const Value& v, int dflt = 0) const;
    std::vector<std::string> render(const Value& node) const;
    std::string event(const std::string& ev, const std::string& expr = "") const;
    std::vector<int> region() const;
    std::string repr() const;
};

using ComponentRenderer = std::function<Value(RenderContext&)>;
void register_component(const std::string& name, ComponentRenderer fn);
bool unregister_component(const std::string& name);
std::vector<std::string> components(bool builtin_only = false);
Value component_info(const std::string& name = "");
void use(const Value& plugin);
bool has_component(const std::string& name);
// 由 _render_node 调用；返回渲染行
std::vector<std::string> render_component(const std::string& tag, RenderContext& rc);
void register_builtins();

}  // namespace vapor
