// -*- coding: utf-8 -*-
// R6 核心：组件注意力机制。
// 不是新模型：把「焦点 / 视口 / 计算 / 能力」四路现成信号收编成一份本帧裁决，
// 由 effect 依赖 + 视口可见区间 + 焦点 + 脏行号算出本帧哪些组件
// 重算 / 重绘 / 图形 place / defer。
#include "vapor/attention_ext.hpp"
#include "vapor/app.hpp"
#include "vapor/attr_ext.hpp"
#include "vapor/components.hpp"
#include "vapor/expr.hpp"
#include "vapor/graphic_ext.hpp"
#include "vapor/json_ir.hpp"
#include "vapor/util.hpp"
#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <sstream>

namespace vapor {
namespace hostabi { bool io_now(double& seconds); }

namespace attention {
namespace {

std::mutex g_mutex;
bool g_installed = false;
vapor_attention_t g_cfg{};
std::string g_focus_owner;
int32_t g_view_top = 0, g_view_h = 0;      // 0 = 自动（1 / app->height）
uint64_t g_epoch = 0;
uint64_t g_frame_seq = 0;
bool g_settled = false;

struct Watch {
    std::set<std::string> deps;
    int32_t row = 1, h = 1;
    uint64_t owner_begin = 0, owner_end = 0;
};
std::map<std::string, Watch> g_watch;
std::map<std::string, int32_t> g_carry;       // DEFER 权重累积，防饿死
std::set<std::string> g_changed;              // 本帧变更的依赖名
std::vector<int32_t> g_dirty_rows;            // 本帧变化行号（由 do_render 零副作用注入）
vapor_attention_stats_t g_stats{};
std::vector<vapor_attention_item_t> g_items;
/* R14：动画脏集合 + 页面作用域白名单 */
std::set<std::string> g_anim_tags;
std::string g_page_scope;
std::set<std::string> g_scope_tags;
int32_t g_scope_mode = 0;
int32_t g_scope_skips = 0;

std::set<std::string> split_csv(const std::string& csv) {
    std::set<std::string> out;
    for (auto& p : split(csv, ',')) {
        std::string t = p;
        // trim
        while (!t.empty() && (t[0] == ' ' || t[0] == '\t')) t.erase(0, 1);
        while (!t.empty() && (t.back() == ' ' || t.back() == '\t')) t.pop_back();
        if (!t.empty()) out.insert(t);
    }
    return out;
}
void sn(char* dst, size_t cap, const std::string& s) {
    if (!dst || !cap) return;
    size_t n = std::min(cap - 1, s.size());
    if (n) std::memcpy(dst, s.data(), n);
    dst[n] = '\0';
}
std::string reason_of(int32_t dec, int32_t focus, int32_t inview,
                      int32_t dirty, int32_t deps, int32_t graphic) {
    std::string r;
    if (focus) r += "focus ";
    if (inview) r += "viewport ";
    if (dirty) r += "dirty-cap ";
    if (deps) r += "deps ";
    if (graphic) r += "graphic ";
    if (r.empty()) r = "idle ";
    switch (dec) {
        case VAPOR_ATTN_RECOMPUTE:     r += "=> recompute"; break;
        case VAPOR_ATTN_REDRAW:        r += "=> redraw"; break;
        case VAPOR_ATTN_GRAPHIC_PLACE: r += "=> place"; break;
        case VAPOR_ATTN_DEFER:         r += "=> defer(budget)"; break;
        default:                       r += "=> skip"; break;
    }
    return r;
}

// 从现成件汇总候选：HitRegion / 图形 intent tag / 属性 span tag / 宿主 watch / 组件注册表
struct Cand {
    std::string key;
    int32_t row = 1, h = 1;
    std::set<std::string> deps;
    bool has_graphic = false;
};
// 前置条件：调用者已持有 g_mutex
std::map<std::string, Cand> gather(App* app) {
    std::map<std::string, Cand> out;
    // 1. 宿主登记（deps / row / h 的主来源）
    // 调用者 settle() 已持有 g_mutex；此处不得再锁（非递归 mutex 会自锁）
    for (auto& kv : g_watch) {
        Cand c; c.key = kv.first; c.row = kv.second.row; c.h = kv.second.h;
        c.deps = kv.second.deps;
        out[c.key] = c;
    }
    // 2. 焦点注意力现成件：HitRegion（自带 row/col/w/h）
    if (app) for (auto& r : app->regions) {
        auto& c = out[r.key];
        c.key = r.key;
        c.row = r.row; c.h = r.h;
    }
    // 3. 能力注意力现成件：图形 intent tag
    Value intents = graphic::intents_json(g_epoch);
    if (intents.k == Value::K::List) for (auto& v : intents.items()) {
        if (v.k != Value::K::Dict) continue;
        auto f = v.fields();
        auto it = f.find("tag");
        std::string tag = it == f.end() ? "" : it->second.str();
        if (tag.empty()) continue;
        auto& c = out[tag];
        c.key = tag; c.has_graphic = true;
        auto ri = f.find("row");
        if (ri != f.end()) c.row = (int32_t)ri->second.integer();
    }
    // 4. 属性 span tag（R5）
    Value spans = attr::spans_json();
    if (spans.k == Value::K::List) for (auto& v : spans.items()) {
        if (v.k != Value::K::Dict) continue;
        auto f = v.fields();
        auto it = f.find("tag");
        std::string tag = it == f.end() ? "" : it->second.str();
        if (tag.empty()) continue;
        auto& c = out[tag];
        c.key = tag;
        auto ri = f.find("row");
        if (ri != f.end()) c.row = (int32_t)ri->second.integer();
    }
    // 5. 组件注册表（没有行区间信息，给默认 1/1）
    for (auto& n : components()) {
        auto& c = out[n];
        c.key = n;
    }
    return out;
}

// 视口注意力：patch_spans 的变化行号 ∩ 屏幕可见行区间
// 主路径用 do_render 注入的等价行号（零副作用）；未注入时回落现成件 vapor_patch_spans()
std::set<int32_t> dirty_in_viewport(App* app, int32_t top, int32_t vh,
                                    int32_t& dirty_rows, int32_t& in_view) {
    std::vector<int32_t> rows = g_dirty_rows;
    if (rows.empty() && app) {
        std::vector<std::string> spans = app->vapor_patch_spans();
        for (auto& x : spans) rows.push_back(std::atoi(x.c_str()));
    }
    dirty_rows = (int32_t)rows.size();
    std::set<int32_t> hit;
    for (int32_t r : rows) if (r >= top && r < top + vh) hit.insert(r);
    in_view = (int32_t)hit.size();
    return hit;
}

}  // namespace

uint32_t caps_bits() { return VAPOR_ABI_CAP_ATTENTION; }

bool installed() { std::lock_guard<std::mutex> lk(g_mutex); return g_installed; }
void install(const vapor_attention_t& a) {
    std::lock_guard<std::mutex> lk(g_mutex);
    g_cfg = a;
    if (!g_cfg.visible_top) g_cfg.visible_top = 1;
    if (!g_cfg.focus_boost && !g_cfg.visible_boost && !g_cfg.dirty_boost && !g_cfg.dep_boost) {
        // 未填 boost 时给一组保守默认，让装了就能用
        g_cfg.focus_boost = 40; g_cfg.visible_boost = 10;
        g_cfg.dirty_boost = 25; g_cfg.dep_boost = 15;
    }
    if (!g_cfg.capability_cost) g_cfg.capability_cost = 20;
    g_installed = true;
    g_frame_seq = 0; g_settled = false;   // 新配置 = 新裁决
    ++g_epoch;
    g_cfg.epoch = g_epoch;
}
void clear() {
    std::lock_guard<std::mutex> lk(g_mutex);
    g_installed = false;
    g_focus_owner.clear(); g_view_top = g_view_h = 0;
    g_watch.clear(); g_carry.clear(); g_changed.clear(); g_dirty_rows.clear();
    g_items.clear(); g_stats = vapor_attention_stats_t{};
    g_frame_seq = 0; g_settled = false;
    ++g_epoch;
}
uint64_t epoch() { std::lock_guard<std::mutex> lk(g_mutex); return g_epoch; }

void rollback_owner(uint64_t begin, uint64_t end) {
    std::lock_guard<std::mutex> lk(g_mutex);
    for (auto it = g_watch.begin(); it != g_watch.end();)
        if (it->second.owner_begin >= begin && it->second.owner_begin < end) it = g_watch.erase(it);
        else ++it;
}
void rollback_tag(const std::string& tag) {
    std::lock_guard<std::mutex> lk(g_mutex);
    g_watch.erase(tag); g_carry.erase(tag);
}
void rollback_app() {
    std::lock_guard<std::mutex> lk(g_mutex);
    g_changed.clear(); g_dirty_rows.clear();
}
void dispose_all() {
    std::lock_guard<std::mutex> lk(g_mutex);
    g_watch.clear(); g_carry.clear(); g_changed.clear(); g_dirty_rows.clear();
    g_items.clear(); g_stats = vapor_attention_stats_t{};
    g_focus_owner.clear(); g_view_top = g_view_h = 0;
    g_frame_seq = 0; g_settled = false;
}

// ---- 焦点注意力 ------------------------------------------------------------
std::string focus_owner() { std::lock_guard<std::mutex> lk(g_mutex); return g_focus_owner; }
void set_focus(const std::string& key) {
    std::lock_guard<std::mutex> lk(g_mutex);
    g_focus_owner = key;
}
void note_focus(const std::string& key) {
    if (!key.empty()) set_focus(key);
}
void note_key(const std::string& name) {
    std::lock_guard<std::mutex> lk(g_mutex);
    // 键盘事件名本身是焦点线索；已有 region 焦点时不被覆盖
    if (g_focus_owner.empty() && !name.empty()) g_focus_owner = name;
    g_changed.insert(name);
}
void note_change(const std::string& dep) {
    if (dep.empty()) return;
    std::lock_guard<std::mutex> lk(g_mutex);
    g_changed.insert(dep);
}
void note_dirty_rows(const std::vector<int32_t>& rows) {
    std::lock_guard<std::mutex> lk(g_mutex);
    g_dirty_rows = rows;
}

void viewport(int32_t& top, int32_t& h) {
    std::lock_guard<std::mutex> lk(g_mutex);
    top = g_view_top ? g_view_top : (g_cfg.visible_top ? g_cfg.visible_top : 1);
    h = g_view_h ? g_view_h : (g_cfg.visible_h ? g_cfg.visible_h : 24);
}
void set_viewport(int32_t top, int32_t h) {
    std::lock_guard<std::mutex> lk(g_mutex);
    if (top >= 0) g_view_top = top;
    if (h >= 0) g_view_h = h;
}
void watch(const std::string& key, const std::string& deps_csv, int32_t row, int32_t h) {
    std::lock_guard<std::mutex> lk(g_mutex);
    Watch w;
    w.deps = split_csv(deps_csv);
    w.row = row > 0 ? row : 1;
    w.h = h > 0 ? h : 1;
    g_watch[key] = w;
}

// ---- 本帧裁决 --------------------------------------------------------------
void note_anim_tags(const std::vector<std::string>& tags) {
    std::lock_guard<std::mutex> lk(g_mutex);
    g_anim_tags.clear();
    for (auto& t : tags) g_anim_tags.insert(t);
}
void set_page_scope(const std::string& page, const std::vector<std::string>& tags, int32_t mode) {
    std::lock_guard<std::mutex> lk(g_mutex);
    g_page_scope = page; g_scope_tags.clear();
    for (auto& t : tags) g_scope_tags.insert(t);
    g_scope_mode = mode;   /* 1 = 只放行动画 tag（更严格），0 = 放行当前页+动画 tag */
}
void clear_page_scope() {
    std::lock_guard<std::mutex> lk(g_mutex);
    g_page_scope.clear(); g_scope_tags.clear(); g_scope_mode = 0; g_scope_skips = 0;
}

void settle(uint64_t render_seq, App* app) {
    std::lock_guard<std::mutex> lk(g_mutex);
    if (!g_installed) return;
    // needed 探测与真正取串会用同一个 seq 调两次；结算必须幂等，
    // 否则第一次探测就消费了脏行/变更名，第二次拿到空裁决。
    if (g_frame_seq == render_seq && g_settled) return;
    g_frame_seq = render_seq;
    g_settled = true;
    ++g_epoch;

    int32_t top = g_view_top ? g_view_top : (g_cfg.visible_top ? g_cfg.visible_top : 1);
    int32_t vh = g_view_h ? g_view_h : (g_cfg.visible_h ? g_cfg.visible_h : 24);
    if (app && !g_view_h && !g_cfg.visible_h) vh = app->height;
    if (vh <= 0) vh = 24;

    int32_t dirty_rows = 0, dirty_in_view = 0;
    std::set<int32_t> dirty = dirty_in_viewport(app, top, vh, dirty_rows, dirty_in_view);

    auto cands = gather(app);
    std::vector<vapor_attention_item_t> items;
    for (auto& kv : cands) {
        const Cand& c = kv.second;
        vapor_attention_item_t it{};
        it.struct_size = sizeof(it); it.abi_version = VAPOR_ABI_VERSION;
        sn(it.key, sizeof(it.key), c.key);
        it.row = c.row; it.h = std::max(1, c.h);
        it.has_graphic = c.has_graphic ? 1 : 0;
        it.focus = (c.key == g_focus_owner) ? 1 : 0;
        int32_t lo = std::max(top, it.row), hi = std::min(top + vh, it.row + it.h);
        it.in_viewport = lo < hi ? 1 : 0;
        it.dirty = 0;
        for (int32_t r : dirty) if (r >= it.row && r < it.row + it.h) { it.dirty = 1; break; }
        /* R14：动画中的组件进脏集合（只有活动轨道 target，不拖整屏） */
        if (g_anim_tags.count(c.key)) it.dirty = 1;
        it.deps_hit = 0;
        for (auto& d : c.deps) if (g_changed.count(d)) { ++it.deps_hit; }
        it.cost = 1 + (it.has_graphic ? g_cfg.capability_cost : 0);
        it.carried = g_carry.count(c.key) ? g_carry[c.key] : 0;
        it.weight = it.focus * g_cfg.focus_boost
                  + it.in_viewport * g_cfg.visible_boost
                  + it.dirty * g_cfg.dirty_boost
                  + it.deps_hit * g_cfg.dep_boost
                  + it.carried;
        /* R14：非当前页候选自然降权甚至 SKIP */
        if (!g_page_scope.empty() && !g_scope_tags.count(c.key)) {
            it.weight /= 2;                 // 先降权
            if (g_scope_mode == 1 || it.weight <= 0) it.weight = 0;   // 再 SKIP
        }
        it.epoch = g_epoch;
        items.push_back(it);
    }
    std::stable_sort(items.begin(), items.end(),
        [](const vapor_attention_item_t& a, const vapor_attention_item_t& b) {
            if (a.weight != b.weight) return a.weight > b.weight;
            return std::string(a.key) < std::string(b.key);
        });

    vapor_attention_stats_t st{};
    st.struct_size = sizeof(st); st.abi_version = VAPOR_ABI_VERSION;
    st.candidates = (int32_t)items.size();
    st.visible_rows = vh;
    st.dirty_rows = dirty_rows;
    st.dirty_in_view = dirty_in_view;
    st.epoch = g_epoch;
    sn(st.focus_owner, sizeof(st.focus_owner), g_focus_owner);

    double t0 = 0; hostabi::io_now(t0);
    std::map<std::string, int32_t> next_carry;
    for (auto& it : items) {
        std::string key(it.key);
        int32_t dec = VAPOR_ATTN_SKIP;
        bool budget_ok = true;
        if (g_cfg.budget_ops > 0 && st.ops_used >= g_cfg.budget_ops) budget_ok = false;
        if (g_cfg.budget_bytes > 0 && st.bytes_used + (size_t)it.cost * 8 > g_cfg.budget_bytes) budget_ok = false;
        if (g_cfg.budget_us > 0) {
            double t1 = 0; hostabi::io_now(t1);
            if ((t1 - t0) * 1e6 >= g_cfg.budget_us) budget_ok = false;
            st.us_used = (t1 - t0) * 1e6;
        }
        bool probe_ok = !g_cfg.probe_bind || !it.has_graphic ||
                        (it.focus || it.in_viewport || it.dirty || it.deps_hit);
        // 无权重的 idle 组件直接 SKIP：不占预算、不累积 carry（否则会污染下一帧权重）
        if (it.weight <= 0) {
            dec = VAPOR_ATTN_SKIP;
        } else if (!budget_ok) {
            dec = VAPOR_ATTN_DEFER;
            if (g_cfg.defer_carry) next_carry[key] = it.carried + std::max(1, g_cfg.defer_carry);
        } else if (it.has_graphic && probe_ok && (it.dirty || it.focus || it.deps_hit)) {
            dec = VAPOR_ATTN_GRAPHIC_PLACE;
            ++st.ops_used;
            st.bytes_used += (size_t)it.cost * 8;
        } else if (it.dirty || it.deps_hit) {
            dec = VAPOR_ATTN_RECOMPUTE;
            ++st.ops_used;
            st.bytes_used += 8;
        } else if (it.in_viewport && it.weight > 0) {
            dec = VAPOR_ATTN_REDRAW;
        } else if (it.weight > 0) {
            dec = VAPOR_ATTN_DEFER;   // 有权重但不可见/无脏：不在本帧浪费预算
            if (g_cfg.defer_carry) next_carry[key] = it.carried + std::max(1, g_cfg.defer_carry);
        }
        it.decision = dec;
        sn(it.reason, sizeof(it.reason),
           reason_of(dec, it.focus, it.in_viewport, it.dirty, it.deps_hit, it.has_graphic));
        switch (dec) {
            case VAPOR_ATTN_RECOMPUTE:     ++st.recompute; break;
            case VAPOR_ATTN_REDRAW:        ++st.redraw; break;
            case VAPOR_ATTN_GRAPHIC_PLACE: ++st.graphic_place; break;
            case VAPOR_ATTN_DEFER:         ++st.defer; break;
            default:                       ++st.skip; break;
        }
    }
    g_scope_skips = 0;
    for (auto& it : items) if (it.decision == VAPOR_ATTN_SKIP) ++g_scope_skips;
    g_anim_tags.clear();      // 脏集合是每帧的，settle 后消费掉
    g_carry = std::move(next_carry);
    g_changed.clear();
    g_dirty_rows.clear();
    g_items = std::move(items);
    if (g_cfg.budget_us > 0) { double t1 = 0; hostabi::io_now(t1); st.us_used = (t1 - t0) * 1e6; }
    g_stats = st;
}

Value decisions_json() {
    std::vector<vapor_attention_item_t> items;
    std::string scope;
    { std::lock_guard<std::mutex> lk(g_mutex); items = g_items; scope = g_page_scope; }
    VList l;
    for (auto& it : items) {
        l.push_back(Value::dict({
            {"key", Value(std::string(it.key))},
            {"weight", Value((long long)it.weight)},
            {"page_scope", Value(scope)},
            {"decision", Value((long long)it.decision)},
            {"focus", Value((long long)it.focus)},
            {"in_viewport", Value((long long)it.in_viewport)},
            {"dirty", Value((long long)it.dirty)},
            {"deps_hit", Value((long long)it.deps_hit)},
            {"cost", Value((long long)it.cost)},
            {"carried", Value((long long)it.carried)},
            {"row", Value((long long)it.row)},
            {"h", Value((long long)it.h)},
            {"has_graphic", Value((long long)it.has_graphic)},
            {"epoch", Value((long long)it.epoch)},
            {"reason", Value(std::string(it.reason))}}));
    }
    return Value::list(std::move(l));
}
Value stats_json() {
    vapor_attention_stats_t st{};
    stats(&st);
    return Value::dict({
        {"candidates", Value((long long)st.candidates)},
        {"recompute", Value((long long)st.recompute)},
        {"redraw", Value((long long)st.redraw)},
        {"graphic_place", Value((long long)st.graphic_place)},
        {"defer", Value((long long)st.defer)},
        {"skip", Value((long long)st.skip)},
        {"visible_rows", Value((long long)st.visible_rows)},
        {"dirty_rows", Value((long long)st.dirty_rows)},
        {"dirty_in_view", Value((long long)st.dirty_in_view)},
        {"bytes_used", Value((long long)st.bytes_used)},
        {"us_used", Value(st.us_used)},
        {"ops_used", Value((long long)st.ops_used)},
        {"epoch", Value((long long)st.epoch)},
        {"page_scope", Value(g_page_scope)},
        {"scope_skips", Value((long long)g_scope_skips)},
        {"focus_owner", Value(std::string(st.focus_owner))},
        {"decisions", decisions_json()}});
}
void stats(vapor_attention_stats_t* out) {
    std::lock_guard<std::mutex> lk(g_mutex);
    // 固定写完整描述符：不依赖调用方预先初始化 struct_size（R6 起既有调用方约定）。
    // 写入长度恒为 sizeof(*out)，不会越界；struct_size/abi_version 由本侧填好。
    vapor_attention_stats_t v = g_stats;
    std::memcpy(out, &v, sizeof(v));
    out->struct_size = sizeof(*out);
    out->abi_version = VAPOR_ABI_VERSION;
}

// ---- 四路真实拦截 ----------------------------------------------------------
bool place_allowed(const std::string& tag) {
    std::lock_guard<std::mutex> lk(g_mutex);
    if (!g_installed) return true;            // 未装注意力面 → 旧路径零变化
    if (tag.empty()) return true;
    for (auto& it : g_items)
        if (tag == std::string(it.key))
            return it.decision != VAPOR_ATTN_DEFER && it.decision != VAPOR_ATTN_SKIP;
    return true;   // 未登记的 tag 不拦（收编而非另立模型）
}
bool probe_allowed() {
    std::lock_guard<std::mutex> lk(g_mutex);
    if (!g_installed || !g_cfg.probe_bind) return true;
    for (auto& it : g_items)
        if (it.decision == VAPOR_ATTN_GRAPHIC_PLACE || it.decision == VAPOR_ATTN_RECOMPUTE)
            return true;
    return false;
}
bool recompute_allowed(const std::string& key) {
    std::lock_guard<std::mutex> lk(g_mutex);
    if (!g_installed) return true;
    for (auto& it : g_items)
        if (key == std::string(it.key))
            return it.decision != VAPOR_ATTN_DEFER;
    return true;
}
std::vector<size_t> effect_order(size_t n, const std::vector<std::string>& keys) {
    std::vector<size_t> idx(n);
    for (size_t i = 0; i < n; ++i) idx[i] = i;
    std::lock_guard<std::mutex> lk(g_mutex);
    if (!g_installed) return idx;
    auto rank = [&](size_t i) -> int32_t {
        if (i >= keys.size() || keys[i].empty()) return 0;
        for (auto& it : g_items)
            if (keys[i] == std::string(it.key)) return it.weight;
        return 0;
    };
    std::stable_sort(idx.begin(), idx.end(),
        [&](size_t a, size_t b) { return rank(a) > rank(b); });
    return idx;
}
int32_t decision_of(const std::string& key) {
    std::lock_guard<std::mutex> lk(g_mutex);
    for (auto& it : g_items) if (key == std::string(it.key)) return it.decision;
    return VAPOR_ATTN_SKIP;
}
int32_t weight_of(const std::string& key) {
    std::lock_guard<std::mutex> lk(g_mutex);
    for (auto& it : g_items) if (key == std::string(it.key)) return it.weight;
    return 0;
}

}  // namespace attention
}  // namespace vapor
