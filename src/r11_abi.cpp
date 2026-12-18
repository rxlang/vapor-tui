// -*- coding: utf-8 -*-
// Vapor C++ — r11_abi.cpp
// R11：C 组模型升级 + D3 探测可配。
//
// 红线裁决（用户已授权放宽）：
//  * 不再坚持「write 只能拿拼好的字节串」——新增 vapor_draw_t 指令总线，
//    backend 拿 draw_cell / dirty_rect / layer_begin / compose 结构化描述。
//  * 但为交付质量，旧 vapor_io_t(72B) / tty_out 调用点 / commit 五步 / 既有描述符
//    一字未删未改：结构化面是显式装表才启用的旁路，raw 是唯一字节逃生舱。
//  * 真实 PNG/JPEG 解码仍不做（需外部图像库），图形句柄只管生命周期与帧 diff 联动。
#include "vapor/r11_ext.hpp"
#include "vapor/abi_handles.hpp"
#include "vapor/r10_ext.hpp"
#include "vapor/host_ext.hpp"
#include "vapor/graphic_ext.hpp"
#include "vapor/json_ir.hpp"
#include "vapor/util.hpp"
#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace vapor {
namespace ext { void set_error(const std::string& s); }
}

namespace vapor {
namespace r11 {
namespace {

template <class Rt, class F>
Rt safe(Rt fallback, F&& f) noexcept {
    try { return f(); }
    catch (const std::exception& e) { ext::set_error(e.what()); return fallback; }
    catch (...) { ext::set_error("unknown C++ exception"); return fallback; }
}
size_t write_buf(const std::string& s, char* buf, size_t cap) {
    size_t need = s.size() + 1;
    if (buf && cap > 0) {
        size_t n = std::min(cap - 1, s.size());
        if (n) std::memcpy(buf, s.data(), n);
        buf[n] = '\0';
    }
    return need;
}
size_t json_result(const Value& v, char* buf, size_t cap) {
    return write_buf(json_dumps(v, false, false), buf, cap);
}

/* ---- C1 / C2 内部状态 ---- */
struct Cell {
    uint32_t cp = 0x20;   /* codepoint；0x20 = 空格 */
    int32_t  width = 1;   /* 1 普通 / 2 宽字符 / 0 占位符（宽字符右半） */
    int32_t  fg = -1, bg = -1;
    uint32_t attrs = 0;
};
struct Rect { int32_t r0 = 0, c0 = 0, r1 = 0, c1 = 0; };
struct Layer {
    int32_t id = 0, z = 0, visible = 1;
    std::map<std::pair<int32_t, int32_t>, Cell> cells;
    std::vector<Rect> dirty;
};
struct DrawSlot { vapor_draw_t t{}; std::shared_ptr<void> owner; };

std::mutex g_mu;
DrawSlot g_draw;
bool g_draw_installed = false;
std::map<int32_t, Layer> g_layers;       // layer id → Layer（id 升序即 z 排序基准）
int32_t g_next_layer = 1;
uint64_t g_compose_seq = 0;
int64_t g_draw_calls = 0, g_rect_calls = 0, g_layer_calls = 0, g_compose_calls = 0;
std::string g_last_frame;                 // 最近一次结构化描述（诊断用）

/* ---- C3 图形句柄注册表 ---- */
struct GraphicRec {
    vapor_graphic_t g{};
    std::string source;                   // 深拷贝，不借调用方指针
    uint64_t seq = 0;
};
std::map<uint64_t, GraphicRec> g_graphics;
std::set<uint64_t> g_graphic_removed;     // 本帧删除（帧 diff 联动）
uint64_t g_graphic_seq = 0;

/* ---- D3 探测配置 ---- */
struct ProbeCfg { vapor_probe_config_t p{}; std::string queries, whitelist; };
ProbeCfg g_probe;
bool g_probe_installed = false;

std::vector<std::string> split_nl(const std::string& s) {
    std::vector<std::string> out;
    std::istringstream is(s);
    std::string line;
    while (std::getline(is, line)) {
        if (!line.empty()) out.push_back(line);
    }
    return out;
}

/* 结构化帧描述：layers 按 z 升序；cells 只列脏区内；graphics 带本帧变更 */
std::string describe_locked() {
    VList layers;
    std::vector<std::pair<int32_t, int32_t>> order;   // (z, id)
    for (auto& kv : g_layers) order.push_back({kv.second.z, kv.first});
    std::sort(order.begin(), order.end());            // z-index 合成顺序
    for (auto& o : order) {
        auto& L = g_layers[o.second];
        VList cells, rects;
        for (auto& r : L.dirty)
            rects.push_back(Value::dict({{"r0", Value((long long)r.r0)},
                {"c0", Value((long long)r.c0)}, {"r1", Value((long long)r.r1)},
                {"c1", Value((long long)r.c1)}}));
        for (auto& rc : rects) (void)rc;
        for (auto& kv : L.cells) {
            int32_t r = kv.first.first, c = kv.first.second;
            bool in_dirty = L.dirty.empty();
            for (auto& d : L.dirty)
                if (r >= d.r0 && r <= d.r1 && c >= d.c0 && c <= d.c1) { in_dirty = true; break; }
            if (!in_dirty) continue;
            auto& cc = kv.second;
            cells.push_back(Value::dict({
                {"row", Value((long long)r)}, {"col", Value((long long)c)},
                {"cp", Value((long long)cc.cp)}, {"width", Value((long long)cc.width)},
                {"fg", Value((long long)cc.fg)}, {"bg", Value((long long)cc.bg)},
                {"attrs", Value((long long)cc.attrs)}}));
        }
        VList dl;
        for (auto& d : L.dirty)
            dl.push_back(Value::dict({{"r0", Value((long long)d.r0)},
                {"c0", Value((long long)d.c0)}, {"r1", Value((long long)d.r1)},
                {"c1", Value((long long)d.c1)}}));
        layers.push_back(Value::dict({
            {"layer", Value((long long)o.second)}, {"z", Value((long long)o.first)},
            {"visible", Value((long long)L.visible)},
            {"dirty_rects", Value::list(std::move(dl))},
            {"cells", Value::list(std::move(cells))}}));
    }
    VList graphics, removed;
    for (auto& kv : g_graphics) {
        auto& g = kv.second.g;
        graphics.push_back(Value::dict({
            {"id", Value((long long)g.id)}, {"row", Value((long long)g.row)},
            {"col", Value((long long)g.col)}, {"w", Value((long long)g.w)},
            {"h", Value((long long)g.h)}, {"z", Value((long long)g.z)},
            {"source", Value(kv.second.source)}, {"format", Value((long long)g.format)},
            {"epoch", Value((long long)g.epoch)}}));
    }
    for (uint64_t id : g_graphic_removed) removed.push_back(Value((long long)id));
    return json_dumps(Value::dict({
        {"seq", Value((long long)g_compose_seq)},
        {"model", Value("cell_grid")},
        {"layers", Value::list(std::move(layers))},
        {"graphics", Value::list(std::move(graphics))},
        {"removed", Value::list(std::move(removed))},
        {"compose_calls", Value((long long)g_compose_calls)}}), false, false);
}

}  // namespace

uint32_t caps_bits() {
    return VAPOR_ABI_CAP_CELL_GRID | VAPOR_ABI_CAP_DRAW_BUS |
           VAPOR_ABI_CAP_GRAPHIC_HANDLE;   // D3 复用 DRAW_BUS 位，不新增（caps 已满）
}

std::string frame_description() {
    std::lock_guard<std::mutex> lk(g_mu);
    return describe_locked();
}
Value grid_value() {
    std::lock_guard<std::mutex> lk(g_mu);
    return json_loads(describe_locked());
}
Value graphics_value() {
    std::lock_guard<std::mutex> lk(g_mu);
    VList l;
    for (auto& kv : g_graphics) l.push_back(Value((long long)kv.first));
    return Value::list(std::move(l));
}
void trace_bridge(const std::string& message) { r10::trace_bus_emit("draw_bus", message); }

/* ---- D3 供 graphic.cpp 消费 ---- */
std::string probe_queries() {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_probe_installed && !g_probe.queries.empty()) {
        std::string q;
        for (auto& s : split_nl(g_probe.queries)) q += s;
        return q;
    }
    return "";   // 空 = 内置序列
}
std::string xtversion_whitelist() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_probe_installed ? g_probe.whitelist : std::string();
}
int32_t probe_timeout_ms() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_probe_installed ? g_probe.p.timeout_ms : 0;
}
bool probe_configured() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_probe_installed;
}
int32_t whitelist_backend(const std::string& ver_lower) {
    std::lock_guard<std::mutex> lk(g_mu);
    /* 未装 probe_config 时用内置白名单，保证 R4 默认探测路径零变化 */
    std::vector<std::string> names = g_probe_installed && !g_probe.whitelist.empty()
        ? split_nl(g_probe.whitelist) : std::vector<std::string>{"kitty", "iterm"};
    for (auto& name : names) {
        if (ver_lower.find(lower(name)) == std::string::npos) continue;
        std::string n = lower(name);
        if (n.find("kitty") != std::string::npos) return VAPOR_GB_KITTY_GRAPHICS;
        if (n.find("iterm") != std::string::npos) return VAPOR_GB_ITERM2;
        if (n.find("sixel") != std::string::npos) return VAPOR_GB_SIXEL;
    }
    return 0;
}

void fill_r11(vapor_abi_t& a) {
    a.draw_install           = &vapor_draw_install;
    a.draw_clear             = &vapor_draw_clear;
    a.draw_installed         = &vapor_draw_installed;
    a.draw_cell              = &vapor_draw_cell;
    a.draw_dirty_rect        = &vapor_draw_dirty_rect;
    a.draw_layer             = &vapor_draw_layer;
    a.draw_frame             = &vapor_draw_frame;
    a.draw_compose           = &vapor_draw_compose;
    a.draw_raw               = &vapor_draw_raw;
    a.graphic_create         = &vapor_graphic_create;
    a.graphic_destroy        = &vapor_graphic_destroy;
    a.graphic_query          = &vapor_graphic_query;
    a.graphic_list           = &vapor_graphic_list;
    a.graphic_count          = &vapor_graphic_count;
    a.probe_config_install   = &vapor_probe_config_install;
    a.probe_config_clear     = &vapor_probe_config_clear;
    a.probe_config_installed = &vapor_probe_config_installed;
    a.probe_config_view      = &vapor_probe_config_view;
}

}  // namespace r11
}  // namespace vapor

#define VAPOR_EXTERN_C extern "C"
namespace vapor {
namespace r11 {

/* ===================== C2：指令总线 ===================== */
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_draw_install(const vapor_draw_t* t) {
    if (!t) return VAPOR_ERR_INVALID_ARG;
    if (t->struct_size < sizeof(vapor_draw_t) || t->abi_version != VAPOR_ABI_VERSION)
        return VAPOR_ERR_BAD_VERSION;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        vapor_destroy_fn_t dtor = t->destroy;
        DrawSlot slot;
        slot.t = *t;
        slot.owner = std::shared_ptr<void>(t->user, [dtor](void* u) { if (dtor && u) dtor(u); });
        { std::lock_guard<std::mutex> lk(g_mu); g_draw = std::move(slot); g_draw_installed = true; }
        trace_bridge("install");
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API void VAPOR_CALL vapor_draw_clear(void) {
    { std::lock_guard<std::mutex> lk(g_mu);
      g_draw = DrawSlot{}; g_draw_installed = false;
      g_layers.clear(); g_next_layer = 1; g_graphic_removed.clear(); }
    trace_bridge("clear");
}
VAPOR_EXTERN_C VAPOR_API int32_t VAPOR_CALL vapor_draw_installed(void) {
    std::lock_guard<std::mutex> lk(g_mu); return g_draw_installed ? 1 : 0;
}

VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_draw_cell(
        int32_t layer, int32_t row, int32_t col, uint32_t cp, int32_t width,
        int32_t fg, int32_t bg, uint32_t attrs) {
    if (row < 0 || col < 0 || row > 4095 || col > 4095) return VAPOR_ERR_INVALID_ARG;
    if (width < 0 || width > 2) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        DrawSlot snap;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            auto it = g_layers.find(layer);
            if (it == g_layers.end()) return VAPOR_ERR_NOT_FOUND;
            Cell c; c.cp = cp; c.width = width ? width : 1;
            c.fg = fg; c.bg = bg; c.attrs = attrs;
            it->second.cells[{row, col}] = c;
            /* Unicode 占位符：宽字符右侧自动写 width=0 的占位格 */
            if (c.width == 2) {
                Cell ph; ph.cp = 0; ph.width = 0;
                ph.fg = fg; ph.bg = bg; ph.attrs = attrs;
                it->second.cells[{row, col + 1}] = ph;
            }
            if (it->second.dirty.empty())
                it->second.dirty.push_back({row, col, row, col + (c.width == 2 ? 1 : 0)});
            else {
                auto& d = it->second.dirty.back();
                d.r0 = std::min(d.r0, row); d.r1 = std::max(d.r1, row);
                d.c0 = std::min(d.c0, col);
                d.c1 = std::max(d.c1, col + (c.width == 2 ? 1 : 0));
            }
            snap = g_draw;
        }
        if (snap.t.draw_cell)
            snap.t.draw_cell(snap.owner.get(), layer, row, col, cp,
                             width ? width : 1, fg, bg, attrs);
        { std::lock_guard<std::mutex> lk(g_mu); ++g_draw_calls; }
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_draw_dirty_rect(
        int32_t layer, int32_t r0, int32_t c0, int32_t r1, int32_t c1) {
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        DrawSlot snap;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            auto it = g_layers.find(layer);
            if (it == g_layers.end()) return VAPOR_ERR_NOT_FOUND;
            it->second.dirty.push_back({r0, c0, r1, c1});
            snap = g_draw;
        }
        if (snap.t.dirty_rect)
            snap.t.dirty_rect(snap.owner.get(), layer, r0, c0, r1, c1);
        { std::lock_guard<std::mutex> lk(g_mu); ++g_rect_calls; }
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_draw_layer(
        int32_t z, int32_t visible, int32_t* out) {
    if (!out) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        DrawSlot snap;
        int32_t id = 0;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            id = g_next_layer++;
            Layer L; L.id = id; L.z = z; L.visible = visible ? 1 : 0;
            g_layers[id] = L;
            snap = g_draw;
        }
        *out = id;
        if (snap.t.layer_begin) snap.t.layer_begin(snap.owner.get(), id, z);
        { std::lock_guard<std::mutex> lk(g_mu); ++g_layer_calls; }
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_draw_frame(char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t { return write_buf(frame_description(), buf, cap); });
}

VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_draw_compose(void) {
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        DrawSlot snap;
        std::string desc;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            ++g_compose_seq; ++g_compose_calls;
            desc = describe_locked();
            g_last_frame = desc;
            snap = g_draw;
        }
        // 结构化面：先逐层/逐脏区/逐 cell 派发，最后交 compose 描述给 backend。
        // 这里不发任何 ANSI 字节 —— 与旧 commit 五步解耦（用户授权放宽的红线）。
        Value v = json_loads(desc);
        if (v.k == Value::K::Dict) {
            auto f = v.fields();
            auto lit = f.find("layers");
            if (lit != f.end() && lit->second.k == Value::K::List) {
                for (auto& lv : lit->second.items()) {
                    if (lv.k != Value::K::Dict) continue;
                    auto lf = lv.fields();
                    int32_t layer = (int32_t)lf["layer"].num();
                    int32_t z = (int32_t)lf["z"].num();
                    if (snap.t.layer_begin) {
                        snap.t.layer_begin(snap.owner.get(), layer, z);
                        ++g_layer_calls;
                    }
                    auto rit = lf.find("dirty_rects");
                    if (rit != lf.end() && rit->second.k == Value::K::List)
                        for (auto& rv : rit->second.items()) {
                            if (rv.k != Value::K::Dict) continue;
                            auto rf = rv.fields();
                            if (snap.t.dirty_rect) {
                                snap.t.dirty_rect(snap.owner.get(), layer,
                                    (int32_t)rf["r0"].num(), (int32_t)rf["c0"].num(),
                                    (int32_t)rf["r1"].num(), (int32_t)rf["c1"].num());
                                ++g_rect_calls;
                            }
                        }
                    auto cit = lf.find("cells");
                    if (cit != lf.end() && cit->second.k == Value::K::List)
                        for (auto& cv : cit->second.items()) {
                            if (cv.k != Value::K::Dict) continue;
                            auto cf = cv.fields();
                            if (snap.t.draw_cell) {
                                snap.t.draw_cell(snap.owner.get(), layer,
                                    (int32_t)cf["row"].num(), (int32_t)cf["col"].num(),
                                    (uint32_t)cf["cp"].num(), (int32_t)cf["width"].num(),
                                    (int32_t)cf["fg"].num(), (int32_t)cf["bg"].num(),
                                    (uint32_t)cf["attrs"].num());
                                ++g_draw_calls;
                            }
                        }
                }
            }
        }
        if (snap.t.compose) snap.t.compose(snap.owner.get(), desc.data(), desc.size());
        { std::lock_guard<std::mutex> lk(g_mu); g_graphic_removed.clear(); }
        trace_bridge("compose seq=" + std::to_string(g_compose_seq) +
                     " bytes=" + std::to_string(desc.size()));
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_draw_raw(const char* bytes) {
    if (!bytes) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        std::string b = bytes;
        DrawSlot snap;
        { std::lock_guard<std::mutex> lk(g_mu); snap = g_draw; }
        /* write 降级为 raw passthrough 逃生舱：装表时先给 backend，未装表回落 R2 io_write */
        if (snap.t.raw) snap.t.raw(snap.owner.get(), b.data(), b.size());
        else hostabi::io_write(b);
        trace_bridge("raw bytes=" + std::to_string(b.size()));
        return VAPOR_OK;
    });
}

/* ===================== C3：图形句柄化 ===================== */
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_graphic_create(const vapor_graphic_t* g) {
    if (!g || g->id == 0) return VAPOR_ERR_INVALID_ARG;
    if (g->struct_size < sizeof(vapor_graphic_t) || g->abi_version != VAPOR_ABI_VERSION)
        return VAPOR_ERR_BAD_VERSION;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        GraphicRec rec;
        rec.g = *g;                       // user/delete_cb 是借用，归调用者
        rec.source = g->source ? g->source : "";
        {
            std::lock_guard<std::mutex> lk(g_mu);
            auto it = g_graphics.find(g->id);
            if (it != g_graphics.end() && it->second.g.delete_cb)
                it->second.g.delete_cb(it->second.g.user);   // 替换即删除旧的
            rec.seq = ++g_graphic_seq;
            g_graphics[g->id] = std::move(rec);
            g_graphic_removed.erase(g->id);
        }
        trace_bridge("graphic_create id=" + std::to_string(g->id));
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_graphic_destroy(uint64_t id) {
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        GraphicRec old;
        bool found = false;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            auto it = g_graphics.find(id);
            if (it == g_graphics.end()) return VAPOR_ERR_NOT_FOUND;
            old = it->second; found = true;
            g_graphics.erase(it);
            g_graphic_removed.insert(id);   // 帧 diff 联动：本帧 removed 列表
        }
        if (found && old.g.delete_cb) old.g.delete_cb(old.g.user);
        trace_bridge("graphic_destroy id=" + std::to_string(id));
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API int32_t VAPOR_CALL vapor_graphic_query(uint64_t id, vapor_graphic_t* out) {
    if (!out) return 0;
    return safe<int32_t>(0, [&]() -> int32_t {
        std::lock_guard<std::mutex> lk(g_mu);
        auto it = g_graphics.find(id);
        if (it == g_graphics.end()) return 0;
        vapor_graphic_t g = it->second.g;
        g.source = it->second.source.c_str();
        std::memcpy(out, &g, sizeof(g));
        out->struct_size = sizeof(*out); out->abi_version = VAPOR_ABI_VERSION;
        return 1;
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_graphic_list(char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        return json_result(graphics_value(), buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API int32_t VAPOR_CALL vapor_graphic_count(void) {
    std::lock_guard<std::mutex> lk(g_mu); return (int32_t)g_graphics.size();
}

/* ===================== D3：能力探测可配 ===================== */
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_probe_config_install(
        const vapor_probe_config_t* p) {
    if (!p) return VAPOR_ERR_INVALID_ARG;
    if (p->struct_size < sizeof(vapor_probe_config_t) || p->abi_version != VAPOR_ABI_VERSION)
        return VAPOR_ERR_BAD_VERSION;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        ProbeCfg c;
        c.p = *p;
        c.queries = p->queries ? p->queries : "";
        c.whitelist = p->xtversion_whitelist ? p->xtversion_whitelist : "";
        { std::lock_guard<std::mutex> lk(g_mu); g_probe = std::move(c); g_probe_installed = true; }
        r10::trace_bus_emit("probe_config", "install timeout_ms=" + std::to_string(p->timeout_ms));
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API void VAPOR_CALL vapor_probe_config_clear(void) {
    { std::lock_guard<std::mutex> lk(g_mu); g_probe = ProbeCfg{}; g_probe_installed = false; }
    r10::trace_bus_emit("probe_config", "clear");
}
VAPOR_EXTERN_C VAPOR_API int32_t VAPOR_CALL vapor_probe_config_installed(void) {
    return probe_configured() ? 1 : 0;
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_probe_config_view(char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        std::lock_guard<std::mutex> lk(g_mu);
        VList q, w;
        for (auto& s : split_nl(g_probe.queries)) q.push_back(Value(s));
        for (auto& s : split_nl(g_probe.whitelist)) w.push_back(Value(s));
        return json_result(Value::dict({
            {"installed", Value(g_probe_installed ? 1 : 0)},
            {"queries", Value::list(std::move(q))},
            {"whitelist", Value::list(std::move(w))},
            {"timeout_ms", Value((long long)g_probe.p.timeout_ms)},
            {"flags", Value((long long)g_probe.p.flags)}}), buf, cap);
    });
}

}  // namespace r11
}  // namespace vapor
