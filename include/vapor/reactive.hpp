// -*- coding: utf-8 -*-
// Vapor C++ — reactive.hpp
// 对应 parts/60_reactive.py：Ref / Computed / effect / batch / State / VNode /
// h / ComponentDef / define_component / _ctx
#pragma once
#include "vapor/value.hpp"
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace vapor {

inline constexpr const char* TUI_VERSION = "5.2.0";
struct App;

// ---- 依赖 / 副作用 ---------------------------------------------------------
struct Dep {
    std::vector<std::function<void()>> subs;
    void depend(const std::function<void()>& fn);
    void notify();
};
void effect(std::function<void()> fn, const std::string& name = "");
void next_tick(std::function<void()> fn);
void batch(std::function<void()> fn);
void flush_ticks();

// ---- Ref / Computed --------------------------------------------------------
class Ref {
public:
    explicit Ref(Value v = Value(), std::string name = "") : v_(std::move(v)), name_(std::move(name)) {}
    Value value() const;
    void set(const Value& v);
    const std::string& name() const { return name_; }
    std::shared_ptr<Dep> dep() const { return dep_; }
private:
    Value v_;
    std::string name_;
    std::shared_ptr<Dep> dep_ = std::make_shared<Dep>();
};
std::shared_ptr<Ref> ref(Value v = Value(), const std::string& name = "");

class Computed {
public:
    explicit Computed(std::function<Value()> fn, std::string name = "") : fn_(std::move(fn)), name_(std::move(name)) {}
    Value value();
private:
    std::function<Value()> fn_;
    std::string name_;
    bool dirty_ = true;
    Value cached_;
};
std::shared_ptr<Computed> computed(std::function<Value()> fn, const std::string& name = "");
std::shared_ptr<Computed> watchEffect(std::function<void()> fn);
std::function<void()> watch(std::shared_ptr<Ref> src, std::function<void(const Value&, const Value&)> cb,
                            bool immediate = false);

// ---- 响应式容器（对齐 Python ReactiveDict / ReactiveList / reactive） -------
class ReactiveDict {
public:
    explicit ReactiveDict(VDict d = {}) : d_(std::move(d)) {}
    Value get(const std::string& k, const Value& dflt = Value()) const;
    void set(const std::string& k, const Value& v);
    bool contains(const std::string& k) const { return d_.count(k) > 0; }
    std::vector<std::string> keys() const;
    VList values() const;
    VList items() const;
    void update(const VDict& o);
    Value pop(const std::string& k, const Value& dflt = Value());
    size_t len() const { return d_.size(); }
    VDict snapshot() const { return d_; }
    std::shared_ptr<Dep> dep() const { return dep_; }
    std::string repr() const;
private:
    VDict d_;
    std::shared_ptr<Dep> dep_ = std::make_shared<Dep>();
};

class ReactiveList {
public:
    explicit ReactiveList(VList a = {}) : a_(std::move(a)) {}
    Value at(size_t i) const;
    void set_at(size_t i, const Value& v);
    const VList& items() const { return a_; }
    void append(const Value& v);
    void extend(const VList& v);
    void insert(size_t i, const Value& v);
    Value pop(int i = -1);
    bool remove(const Value& v);
    void clear();
    bool contains(const Value& v) const;
    size_t len() const { return a_.size(); }
    VList snapshot() const { return a_; }
    std::shared_ptr<Dep> dep() const { return dep_; }
    std::string repr() const;
private:
    VList a_;
    std::shared_ptr<Dep> dep_ = std::make_shared<Dep>();
};
Value reactive(const Value& v);     // dict/list → 响应式快照；标量原样返回
Value prop(const Value& dflt = Value());

// ---- VNode（用 dict 承载，__vnode__ 标记，避免给 Value 加新种类）------------
using VNode = Value;
Value h(const std::string& tag, const VDict& props = {}, const VList& children = {});
bool is_vnode(const Value& v);
Value vnode_text(const Value& v);
VDict& vnode_props(Value& v);
const VDict& vnode_props(const Value& v);
const VList& vnode_children(const Value& v);
void vnode_on_event(Value& node, const std::string& ev, VFn fn);

// ---- 组件 -----------------------------------------------------------------
struct ComponentDef;
struct State {
    std::shared_ptr<ComponentDef> comp;
    VDict props_;
    VDict plain_;
    std::map<std::string, std::shared_ptr<Ref>> refs_;
    std::map<std::string, std::shared_ptr<Computed>> computed_;
    VDict methods_;
    std::map<std::string, std::function<Value(State&, VList)>> methods_typed_;
    App* app = nullptr;
    explicit State(std::shared_ptr<ComponentDef> c = nullptr, VDict props = {}, App* a = nullptr);
    std::vector<std::string> keys() const;
    Value get(const std::string& k) const;
    void set(const std::string& k, const Value& v);
    Value ref(const std::string& k);
    Value reactive(const std::string& k, const Value& v);
    std::shared_ptr<Computed> computed(const std::string& k, std::function<Value()> fn);
    void expose(const std::string& k, const Value& v);
    Value method(const std::string& k, VFn fn);
    void emit(const std::string& ev, const VList& args = {});
    Ctx ctx(const VDict& extra = {}) const;
    std::string repr() const;
};

struct ComponentDef {
    std::string name = "App";
    std::string template_;
    std::vector<std::string> props;
    std::function<VDict(State&)> data;
    std::function<void(State&)> setup;
    VDict computed_;
    VDict methods_;
    std::map<std::string, std::function<Value(State&, VList)>> methods_typed_;
    std::function<Value(State&)> render;
    std::function<void(State&)> mounted, updated;
    bool vapor = false;
    std::string repr() const { return "<ComponentDef " + name + ">"; }
};

struct ComponentSpec {
    std::string name = "App";
    std::string template_;
    std::vector<std::string> props;
    std::function<VDict(State&)> data;
    std::function<void(State&)> setup;
    VDict computed_;
    VDict methods_;
    std::map<std::string, std::function<Value(State&, VList)>> methods_typed_;
    std::function<Value(State&)> render;
    std::function<void(State&)> mounted, updated;
    bool vapor = false;
    ComponentSpec& tpl(std::string t) { template_ = std::move(t); return *this; }
    ComponentSpec& with_data(std::function<VDict(State&)> f) { data = std::move(f); return *this; }
    ComponentSpec& with_setup(std::function<void(State&)> f) { setup = std::move(f); return *this; }
    ComponentSpec& with_render(std::function<Value(State&)> f) { render = std::move(f); return *this; }
    ComponentSpec& with_methods(VDict m) { methods_ = std::move(m); return *this; }
    ComponentSpec& with_typed_methods(std::map<std::string, std::function<Value(State&, VList)>> m) { methods_typed_ = std::move(m); return *this; }
    ComponentSpec& with_props(std::vector<std::string> p) { props = std::move(p); return *this; }
    ComponentSpec& vapor_mode(bool v) { vapor = v; return *this; }
};

std::shared_ptr<ComponentDef> define_component(const ComponentSpec& spec = {});
std::shared_ptr<ComponentDef> define_component(const std::string& name, const std::string& tpl);
std::shared_ptr<ComponentDef> component(std::function<Value(State&)> render,
                                        const std::string& name = "App",
                                        const std::string& tpl = "",
                                        const std::vector<std::string>& props = {});
void call_state_method(State& st, const VFn& fn, const VList& args = {});

// 响应式调试开关
void debug_mode(bool on = true);
Value debug_trace(int limit = 20, bool clear = false);
// 由 app.cpp 实现：把 App 暴露成模板上下文里的纯数据
Value app_ctx_value(App* app);

}  // namespace vapor
