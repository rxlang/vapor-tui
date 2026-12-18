// -*- coding: utf-8 -*-
// Vapor C++ — 聚合入口
// #include "vapor/vapor.hpp" 即可拿到与 Python `import Vapor` 对等的门面。
#pragma once
#include "vapor/app.hpp"
#include "vapor/bindings.hpp"
#include "vapor/color.hpp"
#include "vapor/components.hpp"
#include "vapor/expr.hpp"
#include "vapor/expr_ext.hpp"
#include "vapor/host.hpp"
#include "vapor/i18n.hpp"
#include "vapor/json_ir.hpp"
#include "vapor/md_doc.hpp"
#include "vapor/mouse.hpp"
#include "vapor/numeric.hpp"
#include "vapor/or_ir.hpp"
#include "vapor/reactive.hpp"
#include "vapor/sgr.hpp"
#include "vapor/size.hpp"
#include "vapor/tty.hpp"
#include "vapor/ui.hpp"
#include "vapor/unicode.hpp"
#include "vapor/util.hpp"
#include "vapor/value.hpp"
#include "vapor/vapor_ir.hpp"
#include "vapor/vnode.hpp"

namespace vapor {
inline const char* version = VAPOR_VERSION;
inline const char* tui_version = TUI_VERSION;

// Python __init__ 把 parts/130_ui.py 的门面函数提升到顶层，这里补齐同名入口。
// 宿主注入的终端对象（独立运行时为中性默认值；configure 可用 get("terminal") 覆盖）
inline Value terminal = Value();

inline Size dimensions(bool refresh = false) { return ui::dimensions(refresh); }
inline Size dim(int width = 0, int height = 0, int length = 0) { return ui::dim(width, height, length); }
inline Size set_size(int width = 0, int height = 0, int length = 0) { return ui::set_size(width, height, length); }
inline Size clear_size() { return ui::clear_size(); }
inline bool auto_resize() { return ui::auto_resize(); }
inline bool watch_resize(bool enable = true) { return ui::watch_resize(enable); }
inline std::pair<bool, Size> check_resize() { return ui::check_resize(); }

inline std::string rgb(int r, int g, int b, bool fg = true) { return ui::rgb(r, g, b, fg); }
inline std::string x256(int n, bool fg = true) { return ui::x256(n, fg); }
inline std::string gradient(const std::string& text, const Value& a, const Value& b,
                            bool bold = false) { return ui::gradient(text, a, b, bold); }
inline std::string paint(const std::string& text, const Value& spec = Value()) {
    return ui::paint(text, spec);
}

}  // namespace vapor
