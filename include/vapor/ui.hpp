// -*- coding: utf-8 -*-
// Vapor C++ — ui.hpp
// 对应 parts/130_ui.py：mozg.ui 门面 + 顶层快捷入口
#pragma once
#include "vapor/reactive.hpp"
#include "vapor/size.hpp"
#include <memory>
#include <string>
#include <vector>

namespace vapor {
namespace ui {

// 门面：尺寸
Size dimensions(bool refresh = false);
Size dim(int width = 0, int height = 0, int length = 0);
Size set_size(int width = 0, int height = 0, int length = 0);
Size clear_size();
bool auto_resize();
bool auto_resize(bool enable);
bool watch_resize(bool enable = true);
std::pair<bool, Size> check_resize();
std::string clip(const std::string& s, int n);

// 门面：颜色 / SGR
std::string rgb(int r, int g, int b, bool fg = true);
std::string x256(int n, bool fg = true);
std::string gradient(const std::string& text, const Value& a, const Value& b, bool bold = false);
std::string paint(const std::string& text, const Value& spec = Value());
std::string fullscreen();

// 门面：组件 / 应用
std::shared_ptr<ComponentDef> define_component(const ComponentSpec& spec = {});
std::shared_ptr<App> create_app(const Value& root, const VDict& props = {}, int width = 0,
                                const std::string& title = "", bool use_vapor = false);
std::shared_ptr<App> create_app(std::shared_ptr<ComponentDef> comp, const VDict& props = {},
                                int width = 0, const std::string& title = "", bool use_vapor = false);
std::vector<std::string> auto_table(const Value& rows, const Value& headers = Value(),
                                    int max_width = 80, int gap = 2);
void debug_mode(bool on = true);
Value debug_trace(int limit = 20, bool clear = false);

}  // namespace ui
}  // namespace vapor
