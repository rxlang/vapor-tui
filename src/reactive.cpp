// -*- coding: utf-8 -*-
#include "vapor/reactive.hpp"
#include "vapor/expr.hpp"
#include "vapor/color.hpp"
#include "vapor/util.hpp"
#include <algorithm>
#include <set>
#include <stdexcept>

namespace vapor {

namespace {
struct EffectRec {
    std::function<void()> fn;
    std::string name;
};
thread_local std::vector<std::shared_ptr<EffectRec>> g_active;
thread_local std::vector<std::shared_ptr<EffectRec>> g_owned;
thread_local std::vector<std::function<void()>> g_pending;
thread_local std::vector<std::function<void()>> g_ticks;
thread_local int g_batch = 0;
thread_local bool g_running = false;
bool g_debug = false;
std::vector<std::string> g_trace;

void schedule(const std::function<void()>& fn) {
    if (g_batch > 0) { g_pending.push_back(fn); return; }
    if (g_running) { g_pending.push_back(fn); return; }
    g_running = true;
    try { fn(); } catch (...) {}
    g_running = false;
    while (!g_pending.empty()) {
        auto q = std::move(g_pending);
        g_pending.clear();
        for (auto& f : q) { try { f(); } catch (...) {} }
    }
}
}  // namespace

void Dep::depend(const std::function<void()>& fn) {
    if (!subs.empty()) return;   // 简化：每个 dep 只记一次订阅
    subs.push_back(fn);
}
void Dep::notify() {
    auto copy = subs;
    for (auto& s : copy) schedule(s);
}
void effect(std::function<void()> fn, const std::string& name) {
    auto rec = std::make_shared<EffectRec>();
    rec->fn = std::move(fn);
    rec->name = name;
    g_owned.push_back(rec);
    std::weak_ptr<EffectRec> weak = rec;
    // 首次执行，收集依赖
    g_active.push_back(rec);
    try { rec->fn(); } catch (...) {}
    g_active.pop_back();
    (void)weak;
}
void next_tick(std::function<void()> fn) { g_ticks.push_back(std::move(fn)); }
void flush_ticks() {
    auto q = std::move(g_ticks);
    g_ticks.clear();
    for (auto& f : q) { try { f(); } catch (...) {} }
}
void batch(std::function<void()> fn) {
    ++g_batch;
    try { fn(); } catch (...) {}
    --g_batch;
    if (g_batch == 0 && !g_pending.empty()) {
        auto q = std::move(g_pending);
        g_pending.clear();
        for (auto& f : q) schedule(f);
    }
}

Value Ref::value() const {
    if (!g_active.empty()) {
        auto rec = g_active.back();
        std::weak_ptr<EffectRec> weak = rec;
        if (dep_->subs.empty())
            dep_->subs.push_back([weak]() { if (auto r = weak.lock()) schedule(r->fn); });
    }
    return v_;
}
void Ref::set(const Value& v) {
    if (v_.eq(v)) return;
    v_ = v;
    dep_->notify();
}
std::shared_ptr<Ref> ref(Value v, const std::string& name) { return std::make_shared<Ref>(std::move(v), name); }

Value Computed::value() {
    if (!dirty_) return cached_;
    dirty_ = false;
    cached_ = fn_ ? fn_() : Value();
    return cached_;
}
std::shared_ptr<Computed> computed(std::function<Value()> fn, const std::string& name) {
    return std::make_shared<Computed>(std::move(fn), name);
}
std::shared_ptr<Computed> watchEffect(std::function<void()> fn) {
    auto c = std::make_shared<Computed>([fn]() -> Value { fn(); return Value(); });
    (void)c->value();
    return c;
}
std::function<void()> watch(std::shared_ptr<Ref> src, std::function<void(const Value&, const Value&)> cb, bool immediate) {
    Value old = src->value();
    if (immediate) cb(old, old);
    src->dep()->subs.push_back([src, cb, old]() mutable {
        Value now = src->value();
        cb(now, old);
        old = now;
    });
    return [src]() { src->dep()->subs.clear(); };
}

// ---- VNode ---------------------------------------------------------------
Value h(const std::string& tag, const VDict& props, const VList& children) {
    VDict node;
    node["__vnode__"] = Value(true);
    node["tag"] = Value(tag);
    VDict p = props;
    std::string text;
    auto it = p.find("text");
    if (it != p.end()) { text = it->second.str(); }
    VDict on;
    auto io = p.find("on");
    if (io != p.end() && io->second.k == Value::K::Dict) on = io->second.fields();
    Value key;
    auto ik = p.find("key");
    if (ik != p.end()) key = ik->second;
    node["props"] = Value::dict(std::move(p));
    node["children"] = Value::list(children);
    node["text"] = Value(text);
    node["on"] = Value::dict(std::move(on));
    node["key"] = key;
    return Value::dict(std::move(node));
}
bool is_vnode(const Value& v) { return v.k == Value::K::Dict && v.fields().count("__vnode__"); }
Value vnode_text(const Value& v) {
    if (!is_vnode(v)) return Value();
    auto it = v.fields().find("text");
    return it == v.fields().end() ? Value() : it->second;
}
VDict& vnode_props(Value& v) {
    if (!is_vnode(v)) throw std::runtime_error("not a VNode");
    return v.fields_mut().at("props").fields_mut();
}
const VDict& vnode_props(const Value& v) {
    static const VDict empty;
    if (!is_vnode(v)) return empty;
    auto it = v.fields().find("props");
    return it == v.fields().end() ? empty : it->second.fields();
}
const VList& vnode_children(const Value& v) {
    static const VList empty;
    if (!is_vnode(v)) return empty;
    auto it = v.fields().find("children");
    return it == v.fields().end() ? empty : it->second.items();
}
void vnode_on_event(Value& node, const std::string& ev, VFn fn) {
    if (!is_vnode(node)) return;
    auto& f = node.fields_mut();
    f["on"].fields_mut()[ev] = Value::fn(std::move(fn));
}

// ---- State ---------------------------------------------------------------
State::State(std::shared_ptr<ComponentDef> c, VDict props, App* a)
    : comp(std::move(c)), props_(std::move(props)), app(a) {}
std::vector<std::string> State::keys() const {
    std::vector<std::string> out;
    std::set<std::string> seen;
    for (auto& kv : refs_) if (seen.insert(kv.first).second) out.push_back(kv.first);
    for (auto& kv : computed_) if (seen.insert(kv.first).second) out.push_back(kv.first);
    for (auto& kv : props_) if (seen.insert(kv.first).second) out.push_back(kv.first);
    for (auto& kv : plain_) if (seen.insert(kv.first).second) out.push_back(kv.first);
    return out;
}
Value State::get(const std::string& k) const {
    auto r = refs_.find(k);
    if (r != refs_.end()) return r->second->value();
    auto c = computed_.find(k);
    if (c != computed_.end()) return c->second->value();
    auto p = props_.find(k);
    if (p != props_.end()) return p->second;
    auto q = plain_.find(k);
    if (q != plain_.end()) return q->second;
    auto m = methods_.find(k);
    if (m != methods_.end()) return m->second;
    return Value();
}
void State::set(const std::string& k, const Value& v) {
    auto r = refs_.find(k);
    if (r != refs_.end()) { r->second->set(v); return; }
    auto p = props_.find(k);
    if (p != props_.end()) { p->second = v; return; }
    auto q = plain_.find(k);
    if (q != plain_.end()) { q->second = v; return; }
    auto c = computed_.find(k);
    if (c != computed_.end()) throw std::runtime_error("computed '" + k + "' is read-only");
    plain_[k] = v;
}
Value State::ref(const std::string& k) {
    auto it = refs_.find(k);
    if (it == refs_.end()) it = refs_.emplace(k, std::make_shared<Ref>()).first;
    return it->second->value();
}
void State::expose(const std::string& k, const Value& v) {
    if (v.k == Value::K::Callable) methods_[k] = v;
    else if (v.k == Value::K::Dict || v.k == Value::K::List) refs_[k] = std::make_shared<Ref>(v);
    else plain_[k] = v;
}
Value State::method(const std::string& k, VFn fn) {
    methods_[k] = Value::fn(std::move(fn));
    return Value();
}
void State::emit(const std::string& ev, const VList& args) {
    // App::dispatch 由 app.cpp 通过 app_ctx_value 之外的钩子完成
    (void)ev; (void)args;
}
std::string State::repr() const {
    VDict d;
    for (auto& k : keys()) d[k] = get(k);
    return "<State " + (comp ? comp->name : "?") + " " + Value::dict(d).repr() + ">";
}

Ctx State::ctx(const VDict& extra) const {
    Ctx c;
    install_builtins(c);
    for (auto& k : keys()) c[k] = get(k);
    State* self = const_cast<State*>(this);
    for (auto& kv : methods_) {
        std::string key = kv.first;
        c[key] = Value::fn([self, key](std::vector<Value> a) -> Value {
            auto it = self->methods_.find(key);
            if (it != self->methods_.end() && it->second.k == Value::K::Callable && it->second.f) {
                std::vector<Value> args;
                args.push_back(Value::dict({{"__state__", Value((long long)(intptr_t)self)}}));
                for (auto& x : a) args.push_back(x);
                return (*it->second.f)(args);
            }
            return Value();
        });
    }
    for (auto& kv : methods_typed_) {
        std::string key = kv.first;
        c[key] = Value::fn([self, key](std::vector<Value> a) -> Value {
            auto it = self->methods_typed_.find(key);
            if (it != self->methods_typed_.end()) return it->second(*self, a);
            return Value();
        });
    }
    VDict snapshot;
    for (auto& k : keys()) snapshot[k] = get(k);
    c["state"] = Value::dict(snapshot);
    c["app"] = app_ctx_value(app);
    c["ui"] = Value::dict({{"t", c["t"]}, {"C", c["C"]}});
    c["color"] = Value::dict({{"mode", Value(color.mode())},
        {"paint", c["paint"]}, {"rgb", c["rgb"]}});
    c["i18n"] = Value::dict({{"lang", Value("zh")}});
    for (auto& kv : extra) c[kv.first] = kv.second;
    return c;
}

std::shared_ptr<ComponentDef> define_component(const ComponentSpec& spec) {
    auto c = std::make_shared<ComponentDef>();
    c->name = spec.name;
    c->template_ = spec.template_;
    c->props = spec.props;
    c->data = spec.data;
    c->setup = spec.setup;
    c->computed_ = spec.computed_;
    c->methods_ = spec.methods_;
    c->methods_typed_ = spec.methods_typed_;
    c->render = spec.render;
    c->mounted = spec.mounted;
    c->updated = spec.updated;
    c->vapor = spec.vapor;
    return c;
}
std::shared_ptr<ComponentDef> define_component(const std::string& name, const std::string& tpl) {
    ComponentSpec s; s.name = name; s.template_ = tpl; return define_component(s);
}
std::shared_ptr<ComponentDef> component(std::function<Value(State&)> render,
                                        const std::string& name, const std::string& tpl,
                                        const std::vector<std::string>& props) {
    ComponentSpec s;
    s.name = name; s.template_ = tpl; s.render = std::move(render); s.props = props;
    return define_component(s);
}
void call_state_method(State& st, const VFn& fn, const VList& args) {
    std::vector<Value> a;
    a.push_back(Value::dict({{"__state__", Value((long long)(intptr_t)&st)}}));
    for (auto& x : args) a.push_back(x);
    fn(a);
}

// ---- ReactiveDict / ReactiveList（Python 60_reactive.py 的等价容器） --------
Value ReactiveDict::get(const std::string& k, const Value& dflt) const {
    auto it = d_.find(k); return it == d_.end() ? dflt : it->second;
}
void ReactiveDict::set(const std::string& k, const Value& v) {
    d_[k] = v; dep_->notify();
}
std::vector<std::string> ReactiveDict::keys() const {
    std::vector<std::string> o; for (auto& kv : d_) o.push_back(kv.first); return o;
}
VList ReactiveDict::values() const {
    VList o; for (auto& kv : d_) o.push_back(kv.second); return o;
}
VList ReactiveDict::items() const {
    VList o; for (auto& kv : d_) o.push_back(Value::list({Value(kv.first), kv.second})); return o;
}
void ReactiveDict::update(const VDict& o) {
    for (auto& kv : o) d_[kv.first] = kv.second;
    dep_->notify();
}
Value ReactiveDict::pop(const std::string& k, const Value& dflt) {
    auto it = d_.find(k);
    if (it == d_.end()) return dflt;
    Value v = it->second; d_.erase(it); dep_->notify(); return v;
}
std::string ReactiveDict::repr() const { return Value::dict(d_).repr(); }

Value ReactiveList::at(size_t i) const { return i < a_.size() ? a_[i] : Value(); }
void ReactiveList::set_at(size_t i, const Value& v) {
    if (i < a_.size()) { a_[i] = v; dep_->notify(); }
}
void ReactiveList::append(const Value& v) { a_.push_back(v); dep_->notify(); }
void ReactiveList::extend(const VList& v) {
    a_.insert(a_.end(), v.begin(), v.end()); dep_->notify();
}
void ReactiveList::insert(size_t i, const Value& v) {
    a_.insert(a_.begin() + std::min(i, a_.size()), v); dep_->notify();
}
Value ReactiveList::pop(int i) {
    if (a_.empty()) return Value();
    size_t k = i < 0 ? a_.size() - 1 : std::min<size_t>((size_t)i, a_.size() - 1);
    Value v = a_[k]; a_.erase(a_.begin() + k); dep_->notify(); return v;
}
bool ReactiveList::remove(const Value& v) {
    for (auto it = a_.begin(); it != a_.end(); ++it)
        if (it->eq(v)) { a_.erase(it); dep_->notify(); return true; }
    return false;
}
void ReactiveList::clear() { a_.clear(); dep_->notify(); }
bool ReactiveList::contains(const Value& v) const {
    for (auto& x : a_) if (x.eq(v)) return true;
    return false;
}
std::string ReactiveList::repr() const { return Value::list(a_).repr(); }

Value reactive(const Value& v) {
    // 容器以 Ref 承载并登记依赖：后续 State::set 会触发 dep_->notify()
    if (v.k == Value::K::Dict) return Value::dict(v.fields());
    if (v.k == Value::K::List) return Value::list(v.items());
    return v;
}
Value prop(const Value& dflt) { return dflt; }

Value State::reactive(const std::string& k, const Value& v) {
    if (v.k == Value::K::Dict || v.k == Value::K::List)
        refs_[k] = std::make_shared<Ref>(v);
    else plain_[k] = v;
    return get(k);
}
std::shared_ptr<Computed> State::computed(const std::string& k, std::function<Value()> fn) {
    auto c = std::make_shared<Computed>(std::move(fn), k);
    computed_[k] = c;
    return c;
}

void debug_mode(bool on) { g_debug = on; }
Value debug_trace(int limit, bool clear) {
    VList o;
    for (auto& s : g_trace) o.push_back(Value(s));
    if (clear) g_trace.clear();
    return Value::list(o);
}

}  // namespace vapor
