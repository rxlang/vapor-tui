// -*- coding: utf-8 -*-
#include "vapor/ui.hpp"
#include "vapor/app.hpp"
#include "vapor/color.hpp"
#include "vapor/tty.hpp"
#include "vapor/util.hpp"
#include "vapor/vnode.hpp"

namespace vapor {
namespace ui {

Size dimensions(bool refresh) { return tty.dimensions(refresh); }
Size dim(int width, int height, int length) {
    Size cur = tty.size();
    return Size(width ? width : cur.width, height ? height : cur.height,
                length ? length : (height ? height : cur.length));
}
Size set_size(int width, int height, int length) { return tty.set_size(width, height, length); }
Size clear_size() { return tty.clear_size(); }
bool auto_resize() { return tty.auto_resize(); }
bool auto_resize(bool enable) { return tty.auto_resize(enable); }
bool watch_resize(bool enable) { return tty.watch_resize(enable); }
std::pair<bool, Size> check_resize() { return tty.check_resize(); }
std::string clip(const std::string& s, int n) { return tty.clip(s, n); }
std::string rgb(int r, int g, int b, bool fg) { return color.rgb(r, g, b, fg); }
std::string x256(int n, bool fg) { return color.x256(n, fg); }
std::string gradient(const std::string& text, const Value& a, const Value& b, bool bold) {
    return color.gradient(text, a, b, bold);
}
std::string paint(const std::string& text, const Value& spec) { return color.paint(Value(text), spec); }
std::string fullscreen() { return tty.fullscreen(); }
std::shared_ptr<ComponentDef> define_component(const ComponentSpec& spec) { return vapor::define_component(spec); }
std::shared_ptr<App> create_app(const Value& root, const VDict& props, int width,
                                const std::string& title, bool use_vapor) {
    return vapor::create_app(root, props, width, title, use_vapor);
}
std::shared_ptr<App> create_app(std::shared_ptr<ComponentDef> comp, const VDict& props,
                                int width, const std::string& title, bool use_vapor) {
    return vapor::create_app(std::move(comp), props, width, title, use_vapor);
}
std::vector<std::string> auto_table(const Value& rows, const Value& headers, int max_width, int gap) {
    return vapor::auto_table(rows, headers, max_width, gap);
}
void debug_mode(bool on) { vapor::debug_mode(on); }
Value debug_trace(int limit, bool clear) { return vapor::debug_trace(limit, clear); }

}  // namespace ui
}  // namespace vapor
