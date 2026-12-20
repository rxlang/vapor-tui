// -*- coding: utf-8 -*-
#include "vapor/app.hpp"
#include "vapor/host_ext.hpp"
#include "vapor/graphic_ext.hpp"
#include "vapor/attr_ext.hpp"
#include "vapor/attention_ext.hpp"
#include "vapor/parallel_ext.hpp"
#include "vapor/r13_ext.hpp"
#include "vapor/r14_ext.hpp"
#include "vapor/bindings.hpp"
#include "vapor/color.hpp"
#include "vapor/json_ir.hpp"
#include "vapor/or_ir.hpp"
#include "vapor/reactive.hpp"
#include "vapor/tty.hpp"
#include "vapor/util.hpp"
#include "vapor/vapor_ir.hpp"
#include "vapor/vnode.hpp"
#include <algorithm>
#include <fstream>
#include <sstream>

namespace vapor {

namespace {
std::map<long long, std::shared_ptr<ComponentDef>> g_comps;
long long g_next_comp = 1;

// 全局待挂载的帧钩子 / 定时器（等价 _PENDING_FRAME）
std::vector<std::function<void(State&, const VDict&)>> g_pending_hooks;
std::vector<std::pair<double, std::function<void(State&)>>> g_pending_timers;
std::vector<std::function<void(State&)>> g_mounted, g_updated, g_unmounted;
VDict g_provides;

std::shared_ptr<ComponentDef> resolve_comp(const Value& root) {
    if (auto c = comp_from(root)) return c;
    ComponentSpec s;
    if (root.k == Value::K::Callable && root.f) {
        VFn fn = *root.f;
        s.render = [fn](State& st) -> Value {
            return fn({Value::dict({{"__state__", Value((long long)(intptr_t)&st)}})});
        };
    } else if (root.k == Value::K::Dict) {
        auto& f = root.fields();
        auto it = f.find("template");
        if (it != f.end()) s.template_ = it->second.str();
        auto in = f.find("name"); if (in != f.end()) s.name = in->second.str();
        auto ir = f.find("render");
        if (ir != f.end() && ir->second.k == Value::K::Callable) {
            VFn fn = *ir->second.f;
            s.render = [fn](State& st) -> Value {
                return fn({Value::dict({{"__state__", Value((long long)(intptr_t)&st)}})});
            };
        }
        auto iv = f.find("vapor"); if (iv != f.end()) s.vapor = iv->second.truthy();
    } else if (root.k == Value::K::Str) {
        s.template_ = root.s;
    }
    return define_component(s);
}
}  // namespace

Value comp_value(std::shared_ptr<ComponentDef> comp) {
    long long id = g_next_comp++;
    g_comps[id] = comp;
    return Value::dict({{"__comp_id__", Value(id)}});
}
std::shared_ptr<ComponentDef> comp_from(const Value& v) {
    if (v.k != Value::K::Dict) return nullptr;
    auto it = v.fields().find("__comp_id__");
    if (it == v.fields().end()) return nullptr;
    auto jt = g_comps.find(it->second.integer());
    return jt == g_comps.end() ? nullptr : jt->second;
}

void app_register_event(App* app, const std::string& key, const std::string& ev,
                        VFn fn, State* st, const VDict& extra) {
    if (!app) return;
    EventRec rec;
    rec.event = ev; rec.fn = std::move(fn); rec.state = st; rec.extra = extra; rec.key = key;
    app->events[key] = rec;
}

Value app_ctx_value(App* app) {
    VDict d = {{"width", Value(app ? app->width : 80)},
               {"height", Value(app ? app->height : 24)},
               {"vapor", Value(app ? app->vapor_mode : false)},
               {"title", Value(app ? app->title : "")}};
    if (app) {
        VList frames;
        for (auto& f : app->frames) frames.push_back(Value(f));
        d["frames"] = Value::list(frames);
    }
    return Value::dict(d);
}

App::App(const Value& root, const VDict& props, int w, const std::string& title_, bool use_vapor)
    : width(w ? w : tty.width()), height(tty.height()), title(title_) {
    comp = resolve_comp(root);
    frames.clear();
    frame_hooks = g_pending_hooks; g_pending_hooks.clear();
    for (auto& t : g_pending_timers) every(t.first, t.second);
    g_pending_timers.clear();
    mounted = g_mounted; updated = g_updated; unmounted = g_unmounted;
    provides = g_provides;
    state = std::make_shared<State>(comp, props, this);
    // options.setup：data → ref 槽；setup → expose；computed / methods
    if (comp->data) {
        VDict d = comp->data(*state);
        for (auto& kv : d) state->refs_[kv.first] = ref(kv.second, kv.first);
    }
    if (comp->setup) comp->setup(*state);
    for (auto& kv : comp->computed_) {
        if (kv.second.k != Value::K::Callable || !kv.second.f) continue;
        VFn fn = *kv.second.f;
        State* st = state.get();
        state->computed_[kv.first] = computed([st, fn]() { return fn({Value::dict({{"__state__", Value((long long)(intptr_t)st)}})}); }, kv.first);
    }
    state->methods_ = comp->methods_;
    state->methods_typed_ = comp->methods_typed_;
    for (auto& k : comp->props) if (!state->props_.count(k)) state->props_[k] = Value();
    if (comp->mounted) mounted.push_back(comp->mounted);
    if (comp->updated) updated.push_back(comp->updated);

    // OR 程序根
    auto orp = or_from(root);
    if (orp) {
        or_rt = make_or_runtime(orp, this, width);
        vapor_mode = true;
        return;
    }
    bool want = use_vapor || comp->vapor;
    if (want && !comp->template_.empty()) {
        auto prog = vapor_compile(comp->template_, comp);
        vapor_rt = std::make_shared<VaporRuntime>(prog, this, width);
        vapor_mode = true;
    }
}
App::~App() = default;

void App::install_render_effect(std::weak_ptr<App> self) {
    effect([self]() { if (auto a = self.lock()) a->do_render(); }, "render");
}

std::string App::build_vdom() {
    Value v;
    if (comp->render) v = comp->render(*state);
    else if (!comp->template_.empty()) v = template_node(comp->template_, *state, this);
    else v = h("text", {{"text", Value("(no render or template)")}});
    std::vector<std::string> lines;
    if (v.k == Value::K::List) {
        for (auto& x : v.items()) {
            auto r = render_node(x, *state, this, width, {});
            lines.insert(lines.end(), r.begin(), r.end());
        }
    } else lines = render_node(v, *state, this, width, {});
    return join_lines(lines);
}

std::string App::do_render() {
    ++render_seq;
    // R4 FrameScope：帧边界挂 render_seq，三条渲染路径一起生效。
    // 未装 caps 时 begin_frame/commit_frame 完全不动作，默认路径零变化。
    bool graphic_on = graphic::caps_installed();
    // R5：列/行 diff 是独立能力，不被 R4 图形 caps 门控
    bool diff_on = graphic_on || attr::diff_mode() != VAPOR_DIFF_LINE;
    // HYBRID 与 COLUMN/AUTO 一样是独立 diff 能力，不被 R4 图形 caps 门控
    if (graphic_on) graphic::begin_frame(render_seq);
    if (diff_on) attr::frame_diff_begin(render_seq);   // 清上一帧属性 span 声明
    std::string text;
    if (vapor_mode && vapor_rt) text = vapor_rt->render(*state, width);
    else if (vapor_mode && or_rt) text = or_rt->render(*state, width);
    else {
        if (!vapor_mode) events.clear();
        text = build_vdom();
    }
    if (!title.empty()) text = col(Value(title), Value(std::string(C::BOLD) + C::CYAN)) + "\n" + text;
    // R14 动画时间轴：只把活动轨道 target 塞进 attention 脏集合（默认关闭零开销）
    r14::frame_begin((uint64_t)render_seq);
    // R6 组件注意力：effect 依赖 + 视口可见区间 + 焦点 + 脏行号 → 本帧裁决
    // 胀行号与 vapor_patch_spans() 同义，但在这里零副作用地由 prev/text 直接算出
    if (attention::installed()) {
        std::string prev = frames.empty() ? std::string() : frames.back();
        auto pa = split_lines(prev), pb = split_lines(text);
        size_t nn = std::max(pa.size(), pb.size());
        std::vector<int32_t> rows;
        for (size_t i = 0; i < nn; ++i) {
            std::string x = i < pa.size() ? pa[i] : std::string();
            std::string y = i < pb.size() ? pb[i] : std::string();
            if (x != y) rows.push_back((int32_t)i + 1);
        }
        attention::note_dirty_rows(rows);
        r14::note_anim_dirty();       // R14：每次结算前重注入（避免被无关帧消费）
        attention::settle((uint64_t)render_seq, this);
    }
    // R7：intent 集合 + 属性选择器 + 表达式节点生成任务图 → lane/cost/budget 提交 pool
    // 主路径 exec_ops / join_lines / merge_window 仍是轻的串行部分
    parallel::frame_submit((uint64_t)render_seq, this);
    bool dedup = !frames.empty() && frames.back() == text;
    // DEDUP 分支加条件：本帧 intent 集合非空（新增/删除/重放）时不得跳过 commit
    bool graphic_dirty = graphic_on && graphic::frame_has_pending(render_seq);
    if (graphic_on) {
        std::string prev = frames.empty() ? std::string() : frames.back();
        // R5：按 diff_mode 选行级 / 列级 / auto 产物，commit 第 3 步原样接收
        std::string diff = (dedup && !graphic_dirty) ? std::string() : attr::frame_diff(prev, text);
        graphic::commit_frame(render_seq, diff, graphic_dirty);
    }
    if (!graphic_on && diff_on && !dedup) {
        // R5 独立 diff 路径：未装图形 caps 时，列级/AUTO 产物经新增出口发出；
        // 既有 tty_out 七个调用点一个都不动，默认 LINE 模式零变化。
        std::string prev = frames.empty() ? std::string() : frames.back();
        tty_out(attr::frame_diff(prev, text));
    }
    if (dedup && !graphic_dirty) return text;
    frames.push_back(text);
    if (frames.size() > 200) frames.erase(frames.begin());
    if (frames.size() > 1) for (auto& f : updated) { try { f(*state); } catch (...) {} }
    return text;
}
// 与 Python App.render 一致：每次调用都走 _render（do_render 内部对相同内容去重记帧）
std::string App::render() { return do_render(); }

std::string App::mount(bool clear) {
    std::string t = render();
    if (clear && tty.color) tty_out("\033[2J\033[H");
    tty_out(enc(t) + "\n");
    for (auto& f : mounted) { try { f(*state); } catch (...) {} }
    return t;
}

Value App::dispatch(const std::string& event, const std::string& target, const VList& args) {
    long long before = (long long)frames.size();
    for (auto& kv : events) {
        EventRec& rec = kv.second;
        if (rec.event != event) continue;
        if (!target.empty() && kv.first != target) continue;
        try {
            Value r = rec.fn(args);
            if ((long long)frames.size() == before) do_render();
            auto q = std::move(ticks); ticks.clear();
            for (auto& f : q) { try { f(*state); } catch (...) {} }
            return r;
        } catch (const std::exception& e) {
            return Value("ui: " + std::string(typeid(e).name()) + " in " + event + ": " + e.what());
        }
    }
    return Value("ui: no handler for '" + event + "' (target=" + target + ")");
}

std::string App::set(const std::string& k, const Value& v) {
    attention::note_change(k);       // R6：state 变更名 → 计算注意力 deps
    state->set(k, v);
    do_render();       // plain 属性没有 ref 依赖，显式追加一帧（与 App.set 语义一致）
    return render();
}
std::string App::tick(int n, const std::function<void(State&, int)>& fn) {
    for (int i = 0; i < n; ++i) {
        if (fn) fn(*state, i); else do_render();
        auto q = std::move(ticks); ticks.clear();
        for (auto& f : q) { try { f(*state); } catch (...) {} }
    }
    return render();
}
void App::on_frame(std::function<void(State&, const VDict&)> fn) { frame_hooks.push_back(std::move(fn)); }
void App::every(double interval, std::function<void(State&)> fn) {
    (void)interval;
    owned_effects.push_back([this, fn]() { fn(*state); });
}
double App::auto_refresh(double sec) {
    frame_interval = sec > 0 ? std::max(0.001, sec) : 0;
    io_stats().frame_interval = frame_interval;
    return frame_interval;
}
std::string App::frame_tick(double now) {
    double t = now;
    if (t == 0) hostabi::io_now(t);      // R2：宿主单调时钟
    double frame_t0 = 0; hostabi::io_now(frame_t0);   // R13 A2：真实帧耗时
    ++frame_seq;
    parallel::drain_replay();        // R9：写状态 API 主线程重放（早于本帧任何渲染）
    parallel::reap_deferred();       // R7：defer 与 frame_hooks 捞回
    for (auto& h : frame_hooks) {
        try { h(*state, VDict{{"frame", Value(frame_seq)}, {"app", app_ctx_value(this)},
                              {"now", Value(t)}}); } catch (...) {}
    }
    // R6 计算注意力：effect 队列按权重排序，超预算的 defer（不再全量平权执行）
    std::vector<std::string> eff_keys(owned_effects.size());
    for (size_t i = 0; i < owned_effects.size(); ++i) {
        std::string k = "effect:" + std::to_string(i);
        std::string tag = parallel::effect_owner_of(k);   // R9：反查组件归属
        eff_keys[i] = tag.empty() ? k : tag;
        if (!tag.empty())
            parallel::effect_trace_record(k, tag, attention::weight_of(tag), 1);
    }
    auto order = attention::effect_order(owned_effects.size(), eff_keys);
    for (size_t i : order) {
        if (i >= owned_effects.size()) continue;
        if (!attention::recompute_allowed(eff_keys[i])) continue;
        try { owned_effects[i](); } catch (...) {}
    }
    do_render();
    frame_dirty = false;
    std::string frame = render();
    double frame_t1 = 0; hostabi::io_now(frame_t1);
    r13::note_frame_timing((frame_t1 - frame_t0) * 1e6);   // ms_saved 走 io.now 真时钟
    return frame;
}
Value App::frame_stats() const {
    return Value::dict({{"seq", Value(frame_seq)}, {"frames", Value((long long)frames.size())},
        {"interval", Value(frame_interval)}, {"vapor", Value(vapor_mode)}});
}
std::string App::replay(int n) const {
    if (frames.empty()) return "";
    int start = n > 0 ? std::max(0, (int)frames.size() - n) : 0;
    std::string out;
    for (int i = start; i < (int)frames.size(); ++i) {
        out += frames[i] + "\n";
        // R4：重放帧文本 + 按该帧 epoch 从注册表取存活 intent 集合重放 place；
        // 绝不从字节里反解 OSC8 或私有标记。
        graphic::replay_epoch(graphic::epoch_for_frame((size_t)i));
    }
    return out;
}
Value App::vapor_info() const {
    if (vapor_rt) return vapor_rt->program()->info();
    if (or_rt) return or_rt->program()->info();
    return Value::dict({{"vapor", Value(false)}, {"reason", Value("not enabled")}});
}
Value App::vapor_stats() const { return vapor::vapor_stats(this); }
std::string App::vapor_patch() {
    if (vapor_rt) return vapor_rt->patch(*state, width);
    if (or_rt) return or_rt->patch(*state, width);
    return merge_window(render(), render());
}
std::vector<std::string> App::vapor_patch_spans() {
    if (vapor_rt) return vapor_rt->patch_spans(*state, width);
    if (or_rt) return or_rt->patch_spans(*state, width);
    return {};
}
void App::inject_data(const VDict& d) {
    for (auto& kv : d) state->expose(kv.first, kv.second);
}
Value App::inject(const std::string& k, const Value& dflt) const {
    auto it = provides.find(k);
    return it == provides.end() ? dflt : it->second;
}
void App::provide(const std::string& k, const Value& v) { provides[k] = v; }

// ---- 帧 / 定时器 / 生命周期 ------------------------------------------------
void App::off_frame(std::size_t index) {
    if (index < frame_hooks.size()) frame_hooks.erase(frame_hooks.begin() + index);
}
void App::clear_interval() { owned_effects.clear(); }
Value App::or_info() const {
    if (or_rt && or_rt->program()) return vapor::or_info(or_rt->program()->path);
    return Value::dict({{"or", Value(false)}});
}
void App::vapor_recompile() {
    if (!vapor_mode && !comp->vapor) return;
    if (comp->template_.empty()) return;
    auto prog = vapor_compile(comp->template_, comp);
    vapor_rt = std::make_shared<VaporRuntime>(prog, this, width);
    do_render();
}
std::string App::diff() {
    std::string a = frames.size() >= 2 ? frames[frames.size() - 2] : "";
    std::string b = frames.empty() ? render() : frames.back();
    return merge_window(a, b);
}
std::string App::patch() { return diff(); }
Value App::snapshot() const {
    VDict d;
    for (auto& k : state->keys()) d[k] = state->get(k);
    VList fr;
    for (auto& f : frames) fr.push_back(Value(f));
    return Value::dict({{"state", Value::dict(d)}, {"frames", Value::list(fr)},
        {"width", Value(width)}, {"height", Value(height)}, {"title", Value(title)},
        {"seq", Value(frame_seq)}, {"vapor", Value(vapor_mode)}});
}
bool App::store(const std::string& path) const {
    std::string p = path.empty() ? "vapor_snapshot.json" : path;
    std::ofstream f(p, std::ios::binary);
    if (!f.good()) return false;
    f << json_dumps(snapshot(), true);
    return true;
}
Value App::restore(const std::string& path) {
    std::string p = path.empty() ? "vapor_snapshot.json" : path;
    std::ifstream f(p, std::ios::binary);
    if (!f.good()) return Value(false);
    std::stringstream ss; ss << f.rdbuf();
    Value v = json_loads(ss.str());
    if (v.k != Value::K::Dict) return Value(false);
    auto it = v.fields().find("state");
    if (it != v.fields().end() && it->second.k == Value::K::Dict)
        for (auto& kv : it->second.fields()) state->set(kv.first, kv.second);
    do_render();
    return snapshot();
}
void App::unmount() {
    for (auto& f : unmounted) { try { f(*state); } catch (...) {} }
    events.clear(); regions.clear(); owned_effects.clear();
    closed = true; mounted_flag = false;
}
void App::debug(bool enable, bool clear) {
    debug_mode(enable);
    if (clear) debug_trace(0, true);
}
Value App::debug_trace(int limit, bool clear) { return vapor::debug_trace(limit, clear); }

// ---- 鼠标 / 键盘 / 命中区 --------------------------------------------------
Value App::termux_info() const { return vapor::termux_info(); }
Value App::mouse_caps() const { return termux_caps(); }
void App::on_mouse(std::function<void(const MouseEvent&)> fn,
                   const std::vector<std::string>& types) {
    if (types.empty()) mouse_handlers["*"].push_back(std::move(fn));
    else for (auto& t : types) mouse_handlers[t].push_back(fn);
}
void App::on_click(std::function<void(const MouseEvent&)> fn, const std::string& button) {
    if (button.empty()) mouse_handlers["press"].push_back(std::move(fn));
    else mouse_handlers["press"].push_back([fn, button](const MouseEvent& e) {
        if (e.button == button) fn(e);
    });
}
void App::on_wheel(std::function<void(const MouseEvent&)> fn) { mouse_handlers["wheel"].push_back(std::move(fn)); }
void App::on_drag(std::function<void(const MouseEvent&)> fn) { mouse_handlers["drag"].push_back(std::move(fn)); }
void App::on_move(std::function<void(const MouseEvent&)> fn) { mouse_handlers["move"].push_back(std::move(fn)); }
void App::on_release(std::function<void(const MouseEvent&)> fn) { mouse_handlers["release"].push_back(std::move(fn)); }
void App::on_hover(std::function<void(const MouseEvent&)> fn) { mouse_handlers["hover"].push_back(std::move(fn)); }
std::string App::region(int row, int col, int w, int h, const std::string& key,
                        VFn on_click, VFn on_wheel) {
    HitRegion r;
    r.row = row; r.col = col; r.w = std::max(1, w); r.h = std::max(1, h);
    r.key = key.empty() ? "region:" + std::to_string(regions.size() + 1) : key;
    r.on_click = std::move(on_click); r.on_wheel = std::move(on_wheel);
    regions.push_back(r);
    return r.key;
}
std::string App::hit(int row, int col) const {
    for (auto it = regions.rbegin(); it != regions.rend(); ++it)
        if (row >= it->row && row < it->row + it->h && col >= it->col && col < it->col + it->w) {
            attention::note_focus(it->key);   // R6：可读的当前 focus owner
            return it->key;
        }
    return "";
}
void App::dispatch_mouse(const MouseEvent& e) {
    auto fire = [&](const std::string& t) {
        auto it = mouse_handlers.find(t);
        if (it != mouse_handlers.end()) for (auto& f : it->second) { try { f(e); } catch (...) {} }
    };
    fire("*");
    fire(e.type());
    std::string k = hit(e.row, e.col);
    if (!k.empty()) {
        for (auto& r : regions) if (r.key == k) {
            VFn cb = e.wheel ? r.on_wheel : r.on_click;
            if (cb) { try { cb({e.to_dict()}); } catch (...) {} }
            break;
        }
        if (!dispatch("click", k).is_none()) { /* 复用已有事件表 */ }
    }
    do_render();
}
void App::on_key(const std::string& name, VFn fn) { key_handlers[name] = std::move(fn); }
Value App::dispatch_key(const std::string& name, const VList& args) {
    attention::note_key(name);       // R6：键盘事件 → 焦点线索 + deps 变更
    // read_key 已把 SGR/X10 序列归一为 MOUSE_* 键名；在这里还原成事件对象并
    // 派发到 mouse_handlers / HitRegion，宿主无需自己解析协议字节。
    if (name.rfind("MOUSE_", 0) == 0) {
        MouseEvent e = mouse_event_from_key(name);
        if (!e.key.empty()) dispatch_mouse(e);
    }
    auto it = key_handlers.find(name);
    if (it == key_handlers.end() || !it->second) return Value();
    return it->second(args);
}

// ---- 尺寸 / 全屏 -----------------------------------------------------------
Size App::size() const { return Size(width, height); }
Size App::dimensions() const { return size(); }
Size App::set_size(int w, int h, int length) {
    if (w > 0) width = w;
    if (h > 0) height = h;
    if (length > 0) height = std::max(height, length);
    if (vapor_rt) vapor_rt = std::make_shared<VaporRuntime>(vapor_rt->program(), this, width);
    do_render();
    return size();
}
bool App::auto_resize(bool enable) { return tty.auto_resize(enable); }
int App::set_width(int n) { set_size(n, 0, 0); return width; }
int App::set_height(int n) { set_size(0, n, 0); return height; }
int App::set_length(int n) { set_size(0, 0, n); return height; }
std::string App::fullscreen(const std::string& footer, bool border) {
    VList lines;
    for (auto& l : split_lines(render())) lines.push_back(Value(l));
    auto f = tty.frame(Value::list(lines), width, height, 0, title, footer, border);
    return join_lines(f);
}
void App::close() { unmount(); }

std::shared_ptr<App> create_app(const Value& root, const VDict& props, int width,
                                const std::string& title, bool use_vapor) {
    auto app = std::make_shared<App>(root, props, width, title, use_vapor);
    app->install_render_effect(app);
    return app;
}
std::shared_ptr<App> create_app(std::shared_ptr<ComponentDef> comp, const VDict& props,
                                int width, const std::string& title, bool use_vapor) {
    return create_app(comp_value(std::move(comp)), props, width, title, use_vapor);
}

// ---- 全局帧 API ------------------------------------------------------------
void on_frame(std::function<void(State&, const VDict&)> fn) { g_pending_hooks.push_back(std::move(fn)); }
void use_interval(double interval, std::function<void(State&)> fn) { g_pending_timers.push_back({interval, std::move(fn)}); }
void use_interval_ms(int ms, std::function<void(State&)> fn) { use_interval(ms / 1000.0, std::move(fn)); }
void clear_interval(const std::function<void(State&)>& fn) { (void)fn; g_pending_timers.clear(); }
void request_frame() { io_stats().frames += 0; }
Value frame_stats() { return tty.frame_stats(); }
void on_mounted(std::function<void(State&)> fn) { g_mounted.push_back(std::move(fn)); }
void on_updated(std::function<void(State&)> fn) { g_updated.push_back(std::move(fn)); }
void on_unmounted(std::function<void(State&)> fn) { g_unmounted.push_back(std::move(fn)); }
void provide(const std::string& k, const Value& v) { g_provides[k] = v; }
Value inject(const std::string& k, const Value& dflt) {
    auto it = g_provides.find(k);
    return it == g_provides.end() ? dflt : it->second;
}

}  // namespace vapor
