// -*- coding: utf-8 -*-
// R3 实现：App 控制面 + 组件渲染器 ABI + 组件渲染上下文访问器。
// 复用 expr_abi.cpp 的错误通道与 abi_handles.hpp 的 opaque 句柄实体。
#include "vapor/app_ext.hpp"
#include "vapor/app.hpp"
#include "vapor/components.hpp"
#include "vapor/expr.hpp"
#include "vapor/host_ext.hpp"
#include "vapor/graphic_ext.hpp"
#include "vapor/attr_ext.hpp"
#include "vapor/attention_ext.hpp"
#include "vapor/parallel_ext.hpp"
#include "vapor/r10_ext.hpp"
#include "vapor/r11_ext.hpp"
#include "vapor/json_ir.hpp"
#include "vapor/reactive.hpp"
#include "vapor/tty.hpp"
#include <algorithm>
#include <cstring>
#include <exception>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace vapor {
namespace ext {
void set_error(const std::string& s);   // 实现在 expr_abi.cpp
}  // namespace ext
}  // namespace vapor

namespace vapor {
namespace appabi {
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
/* 字符串类 API 统一返回「UTF-8 文本所需字节数（含 NUL）」 */
size_t text_result(const std::string& s, char* buf, size_t cap) { return write_buf(s, buf, cap); }
/* 值/结构类 API 统一返回 JSON 文本 */
size_t json_result(const Value& v, char* buf, size_t cap) { return write_buf(json_dumps(v, false, false), buf, cap); }

bool valid_name(const char* s) {
    if (!s || !*s) return false;
    unsigned char c = (unsigned char)s[0];
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c >= 0x80)) return false;
    for (const char* p = s + 1; *p; ++p) {
        c = (unsigned char)*p;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c >= 0x80)) return false;
    }
    return true;
}

/* ---- 组件注册表（ABI 注册项，与内置组件分开统计） ----------------------- */
using VAPOR_COMPONENT_GRAPHIC_FN = vapor_status_t (VAPOR_CALL *)(void*, vapor_component_ctx_t*);
struct CompEntry {
    uint64_t id = 0;
    std::string name, doc;
    vapor_component_render_fn render = nullptr;
    VAPOR_COMPONENT_GRAPHIC_FN graphic_render = nullptr;
    uint64_t owner_begin = 0, owner_end = 0;
    int32_t cost_hint = 0;         // R9：组件描述符 cost_hint 落地
    std::shared_ptr<void> owner;   // 保活 user，deleter 调 destroy
};
std::mutex g_mutex;
std::map<std::string, CompEntry> g_comps;
uint64_t g_next_id = 1;
/* R9：opaque app token 存活表。worker 只记指针值，主线程重放前查此表，
 * 绝不 deref 已释放的 vapor_app_t*。 */
std::set<void*> g_live_apps;
std::mutex g_app_mu;

inline vapor_value_t* wrap(const Value& v) { return new vapor_value_s{v}; }

}  // namespace

// ---- 函数表 / 能力位 -------------------------------------------------------
void fill_r3(vapor_abi_t& a) {
    a.app_create          = &vapor_app_create;
    a.app_free            = &vapor_app_free;
    a.app_render          = &vapor_app_render;
    a.app_set             = &vapor_app_set;
    a.app_dispatch        = &vapor_app_dispatch;
    a.app_frame_tick      = &vapor_app_frame_tick;
    a.app_mount           = &vapor_app_mount;
    a.app_unmount         = &vapor_app_unmount;
    a.app_close           = &vapor_app_close;
    a.app_json            = &vapor_app_json;
    a.app_eval            = &vapor_app_eval;
    a.app_inject_json     = &vapor_app_inject_json;
    a.app_provide         = &vapor_app_provide;
    a.app_on_key          = &vapor_app_on_key;
    a.component_register  = &vapor_component_register;
    a.component_unregister = &vapor_component_unregister;
    a.component_count     = &vapor_component_count;
    a.component_name_at   = &vapor_component_name_at;
    a.component_info      = &vapor_component_info;
    a.ctx_eval            = &vapor_ctx_eval;
    a.ctx_interp          = &vapor_ctx_interp;
    a.ctx_prop            = &vapor_ctx_prop;
    a.ctx_child           = &vapor_ctx_child;
    a.ctx_width           = &vapor_ctx_width;
    a.ctx_region          = &vapor_ctx_region;
    a.ctx_tag             = &vapor_ctx_tag;
    a.ctx_text            = &vapor_ctx_text;
    a.ctx_color           = &vapor_ctx_color;
    a.app_create_json     = &vapor_app_create_json;
    a.app_dispatch_key    = &vapor_app_dispatch_key;
}
uint32_t caps_r3() { return VAPOR_ABI_CAP_APP | VAPOR_ABI_CAP_COMPONENT; }

bool is_abi_component(const std::string& tag) {
    std::lock_guard<std::mutex> lk(g_mutex);
    return g_comps.count(tag) != 0;
}

uint64_t component_checkpoint() {
    std::lock_guard<std::mutex> lk(g_mutex);
    return g_next_id;
}
void component_rollback(uint64_t begin) {
    std::lock_guard<std::mutex> lk(g_mutex);
    for (auto it = g_comps.begin(); it != g_comps.end();)
        if (it->second.id >= begin) {
            unregister_component(it->first);
            it = g_comps.erase(it);       // owner 释放 → 调 destroy
        } else ++it;
}

}  // namespace appabi
}  // namespace vapor

// ---------------------------------------------------------------------------
// R3 C 导出符号
// ---------------------------------------------------------------------------
using namespace vapor;
using namespace vapor::appabi;
/* R9：工作线程调用写状态 API → 序列化参数入重放队列，主线程 frame_tick/render 时重放。
 * 帧动作（render/mount）与 component_register 不重放，仍明确拒绝；契约要求只读重入。
 * entry 里只放 opaque token + 不可变字符串，worker 绝不 deref app 句柄或持 Value*。 */
static bool r9_guard(const char* api, int32_t rp, void* a,
                     const char* s1, const char* s2, const char* s3,
                     char* buf, size_t cap,
                     size_t* size_out, vapor_status_t* st_out) {
    if (!vapor::parallel::is_worker_thread()) return false;
    vapor::parallel::ReplayEntry e;
    e.api = rp; e.app_token = reinterpret_cast<uintptr_t>(a);
    e.a = s1 ? s1 : ""; e.b = s2 ? s2 : ""; e.c = s3 ? s3 : "";
    vapor::parallel::note_state_write(api, e);
    if (buf && cap) buf[0] = '\0';
    if (size_out) *size_out = 1;
    if (st_out) *st_out = VAPOR_ERR_UNSUPPORTED;
    return true;
}
#define VAPOR_R9_GUARD_SIZE(APISTR, RP, A, S1, S2, S3)                    \
    do { size_t _r9; if (r9_guard(APISTR, RP, (void*)(A), S1, S2, S3,     \
                                  buf, cap, &_r9, nullptr)) return _r9; } while(0)
#define VAPOR_R9_GUARD_STATUS(APISTR, RP, A, S1, S2, S3)                  \
    do { vapor_status_t _r9; if (r9_guard(APISTR, RP, (void*)(A), S1, S2,  \
                                          S3, nullptr, 0, nullptr, &_r9))  \
             return _r9; } while(0)


#define VAPOR_EXTERN_C extern "C"
namespace {
inline App* ap(vapor_app_t* a) { return a && a->app ? a->app.get() : nullptr; }
inline const vapor::RenderContext* rc_of(vapor_component_ctx_t* c) { return c ? c->rc : nullptr; }
Ctx state_ctx(App* a) {
    Ctx c = a && a->state ? a->state->ctx() : Ctx{};
    install_builtins(c);
    return c;
}
}

/* ---- App 控制面 ---------------------------------------------------------- */
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_app_create(
        const char* tpl, const char* data_json, int32_t width, vapor_app_t** out) {
    if (!out) return VAPOR_ERR_INVALID_ARG;
    *out = nullptr;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        VDict data;
        if (data_json && *data_json) {
            Value v = json_loads(data_json);
            if (v.k != Value::K::Dict) return VAPOR_ERR_TYPE_MISMATCH;
            data = v.fields();
        }
        ComponentSpec spec;
        spec.tpl(tpl ? tpl : "");
        auto app = create_app(comp_value(define_component(spec)), data, width > 0 ? width : 0);
        *out = new vapor_app_s{std::move(app)};
        { std::lock_guard<std::mutex> lk(g_app_mu); g_live_apps.insert(*out); }
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API void VAPOR_CALL vapor_app_free(vapor_app_t* a) {
    graphic::rollback_app();        // R4：清理挂钩第一步，按 app 存活期结算
    attr::rollback_app();           // R5：同步清本帧 span 声明
    attention::rollback_app();      // R6：清本帧变更依赖
    if (a) { std::lock_guard<std::mutex> lk(g_app_mu); g_live_apps.erase(a); }
    delete a;
}

VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_app_render(
        vapor_app_t* a, char* buf, size_t cap) {
    VAPOR_R9_GUARD_SIZE("vapor_app_render", vapor::parallel::RP_APP_RENDER,
                        a, "", "", "");
    vapor::parallel::drain_replay();   // R9：主线程重放点之一
    return safe<size_t>(0, [&]() -> size_t {
        App* p = ap(a);
        return text_result(p ? p->render() : std::string(), buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_app_set(
        vapor_app_t* a, const char* name, const vapor_value_t* v,
        char* buf, size_t cap) {
    std::string vjson;
    if (vapor::parallel::is_worker_thread() && v) {
        size_t nn = 0;
        vapor_value_encode(v, VAPOR_DATA_JSON, nullptr, 0, &nn);
        std::string vb(nn ? nn : 1, '\0');
        vapor_value_encode(v, VAPOR_DATA_JSON, vb.data(), vb.size(), &nn);
        vjson = vb.c_str();
    }
    VAPOR_R9_GUARD_SIZE("vapor_app_set", vapor::parallel::RP_APP_SET,
                        a, name, "", vjson.c_str());
    if (!name || !v) return 0;
    return safe<size_t>(0, [&]() -> size_t {
        App* p = ap(a);
        return text_result(p ? p->set(name, v->v) : std::string(), buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_app_dispatch(
        vapor_app_t* a, const char* event, const char* target,
        const char* args_json, char* buf, size_t cap) {
    VAPOR_R9_GUARD_SIZE("vapor_app_dispatch", vapor::parallel::RP_APP_DISPATCH,
                        a, event, target, args_json);
    return safe<size_t>(0, [&]() -> size_t {
        App* p = ap(a);
        if (!p) return json_result(Value(), buf, cap);
        VList args;
        if (args_json && *args_json) {
            Value v = json_loads(args_json);
            if (v.k == Value::K::List) args = v.items();
            else args.push_back(v);
        }
        Value r = p->dispatch(event ? event : "click", target ? target : "", args);
        return json_result(r, buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_app_frame_tick(
        vapor_app_t* a, double now, char* buf, size_t cap) {
    vapor::parallel::drain_replay();   // R9：主线程重放点之一
    return safe<size_t>(0, [&]() -> size_t {
        App* p = ap(a);
        return text_result(p ? p->frame_tick(now) : std::string(), buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_app_mount(
        vapor_app_t* a, int32_t clear, char* buf, size_t cap) {
    VAPOR_R9_GUARD_SIZE("vapor_app_mount", vapor::parallel::RP_APP_MOUNT,
                        a, "", "", "");
    return safe<size_t>(0, [&]() -> size_t {
        App* p = ap(a);
        return text_result(p ? p->mount(clear != 0) : std::string(), buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_app_unmount(vapor_app_t* a) {
    App* p = ap(a);
    if (!p) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&] { p->unmount(); return VAPOR_OK; });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_app_close(vapor_app_t* a) {
    App* p = ap(a);
    if (!p) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&] { p->close(); return VAPOR_OK; });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_app_json(
        vapor_app_t* a, const char* what, char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        App* p = ap(a);
        std::string w = what ? what : "snapshot";
        if (!p) return json_result(Value(), buf, cap);
        Value v;
        if (w == "snapshot")       v = p->snapshot();
        else if (w == "frame_stats")  v = p->frame_stats();
        else if (w == "vapor_info")   v = p->vapor_info();
        else if (w == "vapor_stats")  v = p->vapor_stats();
        else if (w == "or_info")      v = p->or_info();
        else if (w == "size")         v = Value::dict({{"width", Value(p->width)}, {"height", Value(p->height)}});
        else if (w == "diff")         v = Value(p->diff());
        else if (w == "patch")        v = Value(p->patch());
        else if (w == "replay")       v = Value(p->replay());
        else if (w == "frames") {
            VList l; for (auto& f : p->frames) l.push_back(Value(f));
            v = Value::list(std::move(l));
        }
        else if (w == "debug_trace")  v = p->debug_trace();
        else if (w == "termux_info")  v = p->termux_info();
        else if (w == "mouse_caps")   v = p->mouse_caps();
        else if (w == "reactive_diag") v = r10::reactive_diag_value(p);   // R10 A5：只读诊断
        else if (w == "trace_history") v = r10::trace_history_value();     // R10 D4：统一总线
        else if (w == "cell_grid")    v = r11::grid_value();               // R11 C1：结构化网格诊断
        else if (w == "graphics")     v = r11::graphics_value();           // R11 C3：句柄列表
        else {
            ext::set_error("app_json: unknown view '" + w + "'");
            v = Value::dict({{"error", Value("unknown view: " + w)}});
        }
        // R10 D4：debug_trace 视图触发一次既有旁路汇流（task_trace/attention/io_stats/caps）
        if (w == "debug_trace") r10::trace_bus_ingest();
        // R4：三个排查视图扩一列显示 caps 与 probe_epoch，不进帧文本
        if (w == "termux_info" || w == "mouse_caps" || w == "debug_trace") {
            VDict d;
            if (v.k == Value::K::Dict) d = v.fields();
            else d["trace"] = v;                 // debug_trace 等视图可能是列表
            Value cv = graphic::caps_debug_view();
            if (cv.k == Value::K::Dict)
                for (auto& kv : cv.fields()) d[kv.first] = kv.second;
            // R5：排查视图扩列 attr / diff_mode / col_diff_stats，不进帧文本
            d["attrs"] = attr::attrs_json();
            d["diff_mode"] = Value((long long)attr::diff_mode());
            d["attr_spans"] = attr::spans_json();
            vapor_col_stats_t cs{};
            attr::stats(&cs);
            d["attention"] = attention::stats_json();   // R6：统一权重/预算面诊断
            d["parallel_stats"] = parallel::stats_json();   // R7：真实计数（有调用点）
            d["task_trace"] = parallel::trace_json();       // R7：defer/epoch 丢弃原因
            d["col_diff_stats"] = Value::dict({
                {"changed_lines", Value((long long)cs.changed_lines)},
                {"changed_cells", Value((long long)cs.changed_cells)},
                {"runs", Value((long long)cs.runs)},
                {"columns", Value((long long)cs.columns)},
                {"line_bytes", Value((long long)cs.line_bytes)},
                {"column_bytes", Value((long long)cs.column_bytes)},
                {"mode", Value((long long)cs.mode)}});
            v = Value::dict(std::move(d));
        }
        return json_result(v, buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_app_eval(
        vapor_app_t* a, const char* expr, vapor_value_t** out) {
    if (!out || !expr) return VAPOR_ERR_INVALID_ARG;
    App* p = ap(a);
    if (!p) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        Ctx c = state_ctx(p);
        *out = wrap(vapor::eval(std::string(expr), c));
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_app_inject_json(
        vapor_app_t* a, const char* json) {
    App* p = ap(a);
    if (!p || !json) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        Value v = json_loads(json);
        if (v.k != Value::K::Dict) return VAPOR_ERR_TYPE_MISMATCH;
        p->inject_data(v.fields());
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_app_provide(
        vapor_app_t* a, const char* name, const vapor_value_t* v) {
    App* p = ap(a);
    if (!p || !name || !v) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&] { p->provide(name, v->v); return VAPOR_OK; });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_app_on_key(
        vapor_app_t* a, const char* name, const char* expr) {
    VAPOR_R9_GUARD_STATUS("vapor_app_on_key", vapor::parallel::RP_APP_ON_KEY,
                          a, name, expr, "");
    App* p = ap(a);
    if (!p || !name || !expr) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        std::string e = expr;
        p->on_key(name, [p, e](std::vector<Value>) -> Value {
            Ctx c = state_ctx(p);
            return vapor::eval(e, c);
        });
        return VAPOR_OK;
    });
}

/* ---- 组件渲染器注册 ------------------------------------------------------ */
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_component_register(
        const vapor_component_desc_t* d) {
    VAPOR_R9_GUARD_STATUS("vapor_component_register",
                          vapor::parallel::RP_COMPONENT_REGISTER,
                          nullptr, "", "", "");
    if (!d || !d->render || !valid_name(d->name)) return VAPOR_ERR_INVALID_ARG;
    // R4：接受 R3 尺寸（48B）与 R4 尺寸（56B）；graphic_render 只在 R4 可见
    if (d->struct_size < VAPOR_COMPONENT_DESC_SIZE_R3 || d->abi_version != VAPOR_ABI_VERSION)
        return VAPOR_ERR_BAD_VERSION;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        vapor_destroy_fn_t dtor = d->destroy;
        CompEntry e;
        {
            std::lock_guard<std::mutex> lk(g_mutex);
            auto it = g_comps.find(d->name);
            if (it != g_comps.end()) { unregister_component(it->first); g_comps.erase(it); }
            e.id = g_next_id++;
        }
        e.name = d->name;
        e.doc = d->doc ? d->doc : "";
        e.render = d->render;
        // R4 纯追加：仅当 struct_size >= R4 尺寸时 graphic_render 可见
        if (d->struct_size >= VAPOR_COMPONENT_DESC_SIZE_R4) {
            // 只按偏移读追加字段，避免对 R3 尺寸描述符越界访问
            VAPOR_COMPONENT_GRAPHIC_FN g = nullptr;
            std::memcpy(&g, reinterpret_cast<const char*>(d) + VAPOR_COMPONENT_DESC_SIZE_R3,
                        sizeof(g));
            e.graphic_render = g;
        }
        e.owner_begin = e.id; e.owner_end = e.id + 1;
        if (d->struct_size >= VAPOR_COMPONENT_DESC_SIZE_R7) {
            int32_t ch = 0;
            std::memcpy(&ch, reinterpret_cast<const char*>(d) + VAPOR_COMPONENT_DESC_SIZE_R4,
                        sizeof(ch));
            e.cost_hint = ch;
        }
        e.owner = std::shared_ptr<void>(d->user, [dtor](void* u) { if (dtor && u) dtor(u); });
        vapor_component_render_fn fn = e.render;
        auto owner = e.owner;      // 生命周期由注册表项持有，回调里再取
        auto gr = e.graphic_render;
        uint64_t ob = e.owner_begin, oe = e.owner_end;
        register_component(e.name, [owner, fn, gr, ob, oe](RenderContext& rctx) -> Value {
            vapor_component_ctx_s ctx{&rctx, ob, oe};   // 借用，仅本次回调有效
            vapor_value_t* out = nullptr;
            vapor_status_t st = fn(owner.get(), &ctx, &out);
            if (st != VAPOR_OK || !out) {
                if (out) delete out;
                return Value("<ComponentError: " + rctx.tag + ">");
            }
            Value v = out->v;
            delete out;
            // R4：图形意图旁路，与本次回调一起被收走；不进 rc.lines()
            if (gr) gr(owner.get(), &ctx);
            return v;
        });
        std::lock_guard<std::mutex> lk(g_mutex);
        g_comps[e.name] = std::move(e);
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_component_unregister(const char* name) {
    if (!name) return VAPOR_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lk(g_mutex);
    auto it = g_comps.find(name);
    if (it == g_comps.end()) return VAPOR_ERR_NOT_FOUND;
    unregister_component(name);
    graphic::rollback_tag(name);    // R4：按 tag 结算图形 delete
    attr::rollback_tag(name);       // R5：按 tag 淘汰属性 span
    attention::rollback_tag(name);  // R6：按 tag 淘汰注意力 watch/carry
    g_comps.erase(it);              // owner 释放 → destroy
    return VAPOR_OK;
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_component_count(void) {
    std::lock_guard<std::mutex> lk(g_mutex);
    return g_comps.size();
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_component_name_at(
        size_t i, char* buf, size_t cap) {
    std::lock_guard<std::mutex> lk(g_mutex);
    if (i >= g_comps.size()) return 0;
    auto it = g_comps.begin(); std::advance(it, i);
    return write_buf(it->first, buf, cap);
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_component_info(
        const char* name, char* buf, size_t cap) {
    std::lock_guard<std::mutex> lk(g_mutex);
    auto one = [](const CompEntry& e) {
        return Value::dict({{"builtin", Value(false)}, {"doc", Value(e.doc)},
                            {"abi", Value(true)}, {"id", Value((long long)e.id)}});
    };
    if (name && *name) {
        auto it = g_comps.find(name);
        return json_result(it == g_comps.end() ? Value() : one(it->second), buf, cap);
    }
    VDict d;
    for (auto& kv : g_comps) d[kv.first] = one(kv.second);
    return json_result(Value::dict(std::move(d)), buf, cap);
}

/* ---- 组件渲染上下文（借用句柄） ------------------------------------------ */
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_ctx_eval(
        vapor_component_ctx_t* c, const char* expr, vapor_value_t** out) {
    auto* r = rc_of(c);
    if (!r || !expr || !out) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        *out = wrap(r->eval(Value(expr)));
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_ctx_interp(
        vapor_component_ctx_t* c, const char* text, char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        auto* r = rc_of(c);
        return text_result(r && text ? r->interp(Value(text)) : std::string(), buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_ctx_prop(
        vapor_component_ctx_t* c, const char* name, vapor_value_t** out) {
    auto* r = rc_of(c);
    if (!r || !name || !out) return VAPOR_ERR_INVALID_ARG;
    auto it = r->p.find(name);
    *out = wrap(it == r->p.end() ? Value() : it->second);
    return VAPOR_OK;
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_ctx_child(
        vapor_component_ctx_t* c, int32_t index, vapor_value_t** out) {
    auto* r = rc_of(c);
    if (!r || !out) return VAPOR_ERR_INVALID_ARG;
    VList l;
    for (auto& s : r->child(index)) l.push_back(Value(s));
    *out = wrap(Value::list(std::move(l)));
    return VAPOR_OK;
}
VAPOR_EXTERN_C VAPOR_API int32_t VAPOR_CALL vapor_ctx_width(vapor_component_ctx_t* c) {
    auto* r = rc_of(c);
    return r ? r->width : 0;
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_ctx_region(
        vapor_component_ctx_t* c, int32_t out[4]) {
    auto* r = rc_of(c);
    if (!r || !out) return VAPOR_ERR_INVALID_ARG;
    auto v = r->region();
    for (int i = 0; i < 4; ++i) out[i] = i < (int)v.size() ? v[i] : 0;
    return VAPOR_OK;
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_ctx_tag(
        vapor_component_ctx_t* c, char* buf, size_t cap) {
    auto* r = rc_of(c);
    return text_result(r ? r->tag : std::string(), buf, cap);
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_ctx_text(
        vapor_component_ctx_t* c, char* buf, size_t cap) {
    auto* r = rc_of(c);
    return text_result(r ? r->text : std::string(), buf, cap);
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_ctx_color(
        vapor_component_ctx_t* c, char* buf, size_t cap) {
    auto* r = rc_of(c);
    return text_result(r ? r->color : std::string(), buf, cap);
}

VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_app_create_json(
        const char* root_json, const char* data_json, int32_t width, vapor_app_t** out) {
    if (!out) return VAPOR_ERR_INVALID_ARG;
    *out = nullptr;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        Value root = json_loads(root_json ? root_json : "null");
        VDict data;
        if (data_json && *data_json) {
            Value v = json_loads(data_json);
            if (v.k != Value::K::Dict) return VAPOR_ERR_TYPE_MISMATCH;
            data = v.fields();
        }
        ComponentSpec spec;
        spec.render = [root](State&) -> Value { return root; };
        auto app = create_app(comp_value(define_component(spec)), data, width > 0 ? width : 0);
        *out = new vapor_app_s{std::move(app)};
        { std::lock_guard<std::mutex> lk(g_app_mu); g_live_apps.insert(*out); }
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_app_dispatch_key(
        vapor_app_t* a, const char* name, const char* args_json,
        char* buf, size_t cap) {
    VAPOR_R9_GUARD_SIZE("vapor_app_dispatch_key", vapor::parallel::RP_APP_DISPATCH_KEY,
                        a, name, args_json, "");
    return safe<size_t>(0, [&]() -> size_t {
        App* p = ap(a);
        if (!p) return json_result(Value(), buf, cap);
        VList args;
        if (args_json && *args_json) {
            Value v = json_loads(args_json);
            if (v.k == Value::K::List) args = v.items();
            else args.push_back(v);
        }
        return json_result(p->dispatch_key(name ? name : "", args), buf, cap);
    });
}


/* ---- R9 内部集成点定义：必须在非匿名命名空间，供 parallel.cpp 链接 ---- */
namespace vapor {
namespace appabi {

// ---- R9：主线程重放 / 组件快照 -------------------------------------------
bool app_alive(void* token) {
    if (!token) return false;
    std::lock_guard<std::mutex> lk(g_app_mu);
    return g_live_apps.count(token) != 0;
}
vapor_status_t replay_apply(const parallel::ReplayEntry& e) {
    vapor_app_t* a = reinterpret_cast<vapor_app_t*>(e.app_token);
    App* p = (a && a->app) ? a->app.get() : nullptr;
    if (!p) return VAPOR_ERR_NOT_FOUND;
    switch (e.api) {
        case parallel::RP_APP_SET: {
            vapor_value_t* v = nullptr;
            vapor_status_t st = vapor_value_decode(VAPOR_DATA_JSON, e.c.data(),
                                                   e.c.size(), &v);
            if (st != VAPOR_OK || !v) return st == VAPOR_OK ? VAPOR_ERR_INVALID_ARG : st;
            p->set(e.a, v->v);
            vapor_value_release(v);
            return VAPOR_OK;
        }
        case parallel::RP_APP_DISPATCH: {
            VList args;
            if (!e.c.empty()) {
                Value v = json_loads(e.c);
                if (v.k == Value::K::List) args = v.items(); else args.push_back(v);
            }
            p->dispatch(e.a, e.b, args);
            return VAPOR_OK;
        }
        case parallel::RP_APP_DISPATCH_KEY: {
            VList args;
            if (!e.b.empty()) {
                Value v = json_loads(e.b);
                if (v.k == Value::K::List) args = v.items(); else args.push_back(v);
            }
            p->dispatch_key(e.a, args);
            return VAPOR_OK;
        }
        case parallel::RP_APP_ON_KEY: {
            std::string expr = e.b;
            p->on_key(e.a, [p, expr](std::vector<Value>) -> Value {
                Ctx c = p->state ? p->state->ctx() : Ctx{};
                install_builtins(c);
                return eval(expr, c);
            });
            return VAPOR_OK;
        }
        default:
            return VAPOR_ERR_UNSUPPORTED;
    }
}
std::vector<std::string> abi_component_names() {
    std::lock_guard<std::mutex> lk(g_mutex);
    std::vector<std::string> out;
    for (auto& kv : g_comps) out.push_back(kv.first);
    return out;
}
CompSnapshot component_snapshot(const std::string& tag) {
    CompSnapshot out;
    std::lock_guard<std::mutex> lk(g_mutex);   // 取表快照再解锁，回调不持锁
    auto it = g_comps.find(tag);
    if (it == g_comps.end()) return out;
    out.render = it->second.render;
    out.owner = it->second.owner;
    out.owner_begin = it->second.owner_begin;
    out.owner_end = it->second.owner_end;
    out.cost_hint = it->second.cost_hint;
    return out;
}

}  // namespace appabi
}  // namespace vapor
