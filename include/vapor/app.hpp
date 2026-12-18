// -*- coding: utf-8 -*-
// Vapor C++ — app.hpp
// 对应 parts/110_app.py：App / 全屏 / 刷新帧
#pragma once
#include "vapor/mouse.hpp"
#include "vapor/reactive.hpp"
#include "vapor/size.hpp"
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace vapor {

class VaporRuntime;
class OrRuntime;

struct EventRec {
    std::string event;
    VFn fn;
    State* state = nullptr;
    VDict extra;
    std::string key;
};

struct HitRegion {
    int row = 1, col = 1, w = 1, h = 1;
    std::string key;
    VFn on_click, on_wheel;
};

struct App {
    std::shared_ptr<ComponentDef> comp;
    int width = 80, height = 24;
    std::string title;
    std::vector<std::string> frames;
    std::map<std::string, EventRec> events;
    std::vector<std::function<void(State&)>> mounted, updated, unmounted, ticks;
    std::vector<std::function<void(State&, const VDict&)>> frame_hooks;
    VDict provides;
    std::shared_ptr<State> state;
    // Vapor / OR 运行时（在 .cpp 中实例化）
    std::shared_ptr<VaporRuntime> vapor_rt;
    std::shared_ptr<OrRuntime> or_rt;
    bool vapor_mode = false;
    std::string vapor_reason;
    int frame_seq = 0;
    long long render_seq = 0;
    bool frame_dirty = false;
    double frame_interval = 0;
    std::vector<std::function<void()>> owned_effects;
    std::vector<HitRegion> regions;
    std::map<std::string, VFn> key_handlers;
    std::map<std::string, std::vector<std::function<void(const MouseEvent&)>>> mouse_handlers;
    bool mounted_flag = false, closed = false;

    App(const Value& root, const VDict& props = {}, int w = 0,
        const std::string& title = "", bool use_vapor = false);
    ~App();
    void install_render_effect(std::weak_ptr<App> self);
    std::string build_vdom();                     // 渲染一帧（不经帧缓存）
    std::string do_render();
    std::string render();
    std::string mount(bool clear = false);
    Value dispatch(const std::string& event = "click", const std::string& target = "",
                   const VList& args = {});
    Value click(const std::string& target = "", const VList& args = {}) { return dispatch("click", target, args); }
    std::string set(const std::string& k, const Value& v);
    std::string tick(int n = 1, const std::function<void(State&, int)>& fn = {});
    void on_frame(std::function<void(State&, const VDict&)> fn);
    void every(double interval, std::function<void(State&)> fn);
    void refresh() { frame_dirty = true; }
    double auto_refresh(double sec = 0);
    std::string frame_tick(double now = 0);
    Value frame_stats() const;
    std::string replay(int n = 0) const;
    Value vapor_info() const;
    Value vapor_stats() const;
    std::string vapor_patch();
    std::vector<std::string> vapor_patch_spans();
    void inject_data(const VDict& d);
    Value inject(const std::string& k, const Value& dflt = Value()) const;
    void provide(const std::string& k, const Value& v);

    // ---- 帧 / 定时器 / 生命周期 --------------------------------------------
    void off_frame(std::size_t index);
    void clear_interval();
    Value or_info() const;
    void vapor_recompile();
    std::string diff();
    std::string patch();
    Value snapshot() const;
    bool store(const std::string& path = "") const;
    Value restore(const std::string& path = "");
    void unmount();
    void debug(bool enable = true, bool clear = false);
    Value debug_trace(int limit = 100, bool clear = false);

    // ---- 鼠标 / 键盘 / 命中区 ------------------------------------------------
    Value termux_info() const;
    Value mouse_caps() const;
    void on_mouse(std::function<void(const MouseEvent&)> fn,
                  const std::vector<std::string>& types = {});
    void on_click(std::function<void(const MouseEvent&)> fn, const std::string& button = "");
    void on_wheel(std::function<void(const MouseEvent&)> fn);
    void on_drag(std::function<void(const MouseEvent&)> fn);
    void on_move(std::function<void(const MouseEvent&)> fn);
    void on_release(std::function<void(const MouseEvent&)> fn);
    void on_hover(std::function<void(const MouseEvent&)> fn);
    std::string region(int row, int col, int w, int h, const std::string& key = "",
                       VFn on_click = {}, VFn on_wheel = {});
    std::string hit(int row, int col) const;
    void dispatch_mouse(const MouseEvent& e);
    void on_key(const std::string& name, VFn fn);
    Value dispatch_key(const std::string& name, const VList& args = {});

    // ---- 尺寸 / 全屏 ---------------------------------------------------------
    Size size() const;
    Size dimensions() const;
    Size set_size(int width = 0, int height = 0, int length = 0);
    Size set_dimensions(int width = 0, int height = 0, int length = 0) { return set_size(width, height, length); }
    Size resize(int width = 0, int height = 0, int length = 0) { return set_size(width, height, length); }
    bool auto_resize(bool enable);
    int set_width(int n);
    int set_height(int n);
    int set_length(int n);
    std::string fullscreen(const std::string& footer = "", bool border = true);
    void close();
};

std::shared_ptr<App> create_app(const Value& root, const VDict& props = {}, int width = 0,
                                const std::string& title = "", bool use_vapor = false);
std::shared_ptr<App> create_app(std::shared_ptr<ComponentDef> comp, const VDict& props = {},
                                int width = 0, const std::string& title = "", bool use_vapor = false);
// 组件 → Value（供模板/配置以纯数据传入）
Value comp_value(std::shared_ptr<ComponentDef> comp);
std::shared_ptr<ComponentDef> comp_from(const Value& v);
void app_register_event(App* app, const std::string& key, const std::string& ev,
                        VFn fn, State* st, const VDict& extra);
Value app_ctx_value(App* app);

// 全局帧 API（等价 on_frame / use_interval / request_frame / frame_stats）
void on_frame(std::function<void(State&, const VDict&)> fn);
void use_interval(double interval, std::function<void(State&)> fn);
void use_interval_ms(int ms, std::function<void(State&)> fn);
void clear_interval(const std::function<void(State&)>& fn);
void request_frame();
Value frame_stats();
void on_mounted(std::function<void(State&)> fn);
void on_updated(std::function<void(State&)> fn);
void on_unmounted(std::function<void(State&)> fn);
void provide(const std::string& k, const Value& v);
Value inject(const std::string& k, const Value& dflt = Value());

}  // namespace vapor
