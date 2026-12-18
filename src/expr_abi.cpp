// -*- coding: utf-8 -*-
// 模板表达式扩展 ABI 实现：C 函数表 + 不透明句柄 + 全局扩展注册表 + dlopen 插件
#include "vapor/expr_ext.hpp"
#include "vapor/abi_handles.hpp"
#include "vapor/host_ext.hpp"
#include "vapor/app_ext.hpp"
#include "vapor/graphic_ext.hpp"
#include "vapor/attr_ext.hpp"
#include "vapor/attention_ext.hpp"
#include "vapor/parallel_ext.hpp"
#include "vapor/r10_ext.hpp"
#include "vapor/r13_ext.hpp"
#include "vapor/r14_ext.hpp"
#include "vapor/r11_ext.hpp"
#include "vapor/expr.hpp"
#include "vapor/bindings.hpp"
#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>
#include <new>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#if !defined(VAPOR_NO_DLOPEN)
#  include <dlfcn.h>
#endif

/* 保证导出符号有 C 链接 */
#define VAPOR_EXTERN_C extern "C"

namespace vapor {
namespace ext {

// ---------------------------------------------------------------------------
// 内部状态
// ---------------------------------------------------------------------------
namespace {

thread_local std::string g_error;
std::mutex g_mutex;

struct Entry {
    uint64_t id = 0;
    std::string name;
    vapor_ext_fn_t fn = nullptr;
    void* user = nullptr;                 // 借用指针，生命周期由 owner 管理
    std::shared_ptr<void> owner;          // 持有 user，自定义 deleter 调 destroy
    vapor_destroy_fn_t destroy = nullptr;
    int32_t min_args = 0, max_args = -1;
    std::string doc;
    bool constant = false;
    Value value;                    // constant == true 时有效
};

struct AttrEntry {
    uint64_t id = 0;
    vapor_type_t type = VAPOR_TYPE_NONE;
    std::string name;
    vapor_ext_attr_fn_t fn = nullptr;
    void* user = nullptr;
    std::shared_ptr<void> owner;
    vapor_destroy_fn_t destroy = nullptr;
};

struct Registry {
    std::map<std::string, Entry> entries;     // 名字有序，ext_name_at 直接按字典序
    std::vector<AttrEntry> attrs;
    uint64_t next_id = 1;   // 函数/常量/属性共用同一 id 空间，插件卸载按区间回滚
};
Registry& R() { static Registry r; return r; }

void detail_set_error(const std::string& s) { g_error = s; }

template <class Rt, class F>
Rt safe(Rt fallback, F&& f) noexcept {
    try { return f(); }
    catch (const std::exception& e) { detail_set_error(e.what()); return fallback; }
    catch (...) { detail_set_error("unknown C++ exception"); return fallback; }
}

inline vapor_value_t* wrap(const Value& v) { return new vapor_value_s{v}; }
inline const Value& unwrap(const vapor_value_t* h) { return h->v; }

vapor_type_t type_of(const Value& v) {
    switch (v.k) {
        case Value::K::None: return VAPOR_TYPE_NONE;
        case Value::K::Bool: return VAPOR_TYPE_BOOL;
        case Value::K::Int:  return VAPOR_TYPE_INT;
        case Value::K::Real: return VAPOR_TYPE_REAL;
        case Value::K::Str:  return VAPOR_TYPE_STR;
        case Value::K::List: return VAPOR_TYPE_LIST;
        case Value::K::Dict: return VAPOR_TYPE_DICT;
        case Value::K::Callable: return VAPOR_TYPE_CALLABLE;
    }
    return VAPOR_TYPE_NONE;
}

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

/* 通用：把 C 字符串（可含 NUL 的用 strn）安全转成 std::string */
std::string cstr(const char* s) { return s ? std::string(s) : std::string(); }

/* 写字符串到调用者缓冲区；返回所需字节数（含结尾 NUL） */
size_t write_buf(const std::string& s, char* buf, size_t cap) {
    size_t need = s.size() + 1;
    if (buf && cap > 0) {
        size_t n = std::min(cap - 1, s.size());
        std::memcpy(buf, s.data(), n);
        buf[n] = '\0';
    }
    return need;
}

// reset owner 而非直接调 destroy：已创建的 Ctx 可能仍持有该 owner 的副本，
// 最后一个引用释放时才真正析构 user，避免并发注销/覆盖造成悬垂裸指针。
void dispose(Entry& e) { e.owner.reset(); e.user = nullptr; }
void dispose(AttrEntry& e) { e.owner.reset(); e.user = nullptr; }

/* 一个已注册扩展函数对应的 C++ VFn 桥 */
Value bridge_call(vapor_ext_fn_t fn, void* user, int32_t min_args, int32_t max_args,
                  const std::string& name, const std::vector<Value>& args) {
    if ((int32_t)args.size() < min_args || (max_args >= 0 && (int32_t)args.size() > max_args)) {
        return Value("<ExtError: " + name + " expects " + std::to_string(min_args) +
                     (max_args < 0 ? "+" : ".." + std::to_string(max_args)) + " args>");
    }
    std::vector<vapor_value_t*> borrowed;
    borrowed.reserve(args.size());
    for (auto& a : args) borrowed.push_back(wrap(a));
    vapor_value_t* out = nullptr;
    vapor_status_t st = fn(user, borrowed.data(), borrowed.size(), &out);
    Value result;
    if (st != VAPOR_OK) {
        char buf[256]; vapor_last_error(buf, sizeof(buf));
        result = Value("<ExtError: " + name + " failed: " +
                       std::string(vapor_status_message(st)) +
                       (buf[0] ? std::string(" (") + buf + ")" : "") + ">");
    } else if (!out) {
        result = Value("<ExtError: " + name + " returned no value>");
    } else {
        result = out->v;
        vapor_value_release(out);
    }
    for (auto* h : borrowed) vapor_value_release(h);
    return result;
}

}  // namespace

// ---------------------------------------------------------------------------
// 引擎内部集成点
// ---------------------------------------------------------------------------
// 供 host_abi.cpp 复用同一条线程局部错误通道
void set_error(const std::string& s) { detail_set_error(s); }

void install(Ctx& ctx) {
    std::lock_guard<std::mutex> lk(g_mutex);
    for (auto& kv : R().entries) {
        Entry& e = kv.second;
        if (e.constant) { ctx[e.name] = e.value; continue; }
        vapor_ext_fn_t fn = e.fn;
        std::shared_ptr<void> owner = e.owner;   // 值捕获，延长 user 生命周期
        int32_t lo = e.min_args, hi = e.max_args;
        std::string name = e.name;
        ctx[e.name] = Value::fn([fn, owner, lo, hi, name](std::vector<Value> args) {
            return bridge_call(fn, owner.get(), lo, hi, name, args);
        });
    }
}

std::vector<std::string> names() {
    std::lock_guard<std::mutex> lk(g_mutex);
    std::vector<std::string> out;
    for (auto& kv : R().entries) out.push_back(kv.first);
    return out;
}

Value attr(const Value& self, const std::string& name, bool* handled) {
    if (handled) *handled = false;
    vapor_type_t t = type_of(self);
    std::vector<AttrEntry> matches;
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        for (auto& a : R().attrs)
            if (a.name == name && (a.type == VAPOR_TYPE_NONE || a.type == t)) matches.push_back(a);
    }
    for (auto& a : matches) {
        vapor_value_t borrowed_h{self};
        vapor_value_t* out = nullptr;
        vapor_status_t st = a.fn(a.owner.get(), &borrowed_h, name.c_str(), &out);
        if (st == VAPOR_ERR_NOT_FOUND) continue;
        if (st != VAPOR_OK || !out) {
            if (out) vapor_value_release(out);
            return Value("<ExtError: attr " + name + " failed>");
        }
        Value r = out->v;
        vapor_value_release(out);
        if (handled) *handled = true;
        return r;
    }
    return Value();
}

// ---------------------------------------------------------------------------
// C++ 宿主薄封装
// ---------------------------------------------------------------------------
Handle to_handle(const Value& v) { return Handle(wrap(v)); }
Value from_handle(const vapor_value_t* h) { return h ? h->v : Value(); }

extern "C" vapor_status_t VAPOR_CALL cpp_bridge(void* user,
                                                const vapor_value_t* const* args,
                                                size_t argc, vapor_value_t** out) {
    if (!out) return VAPOR_ERR_INVALID_ARG;
    auto* box = static_cast<std::function<Value(std::vector<Value>)>*>(user);
    if (!box || !*box) return VAPOR_ERR_INTERNAL;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
            std::vector<Value> a;
            a.reserve(argc);
            for (size_t i = 0; i < argc; ++i) a.push_back(args[i] ? args[i]->v : Value());
            *out = wrap((*box)(std::move(a)));
            return VAPOR_OK;
        });
}

vapor_status_t register_function(const std::string& name,
                                 std::function<Value(std::vector<Value>)> fn,
                                 int min_args, int max_args, const std::string& doc) {
    if (name.empty() || !fn) return VAPOR_ERR_INVALID_ARG;
    auto* box = new std::function<Value(std::vector<Value>)>(std::move(fn));
    vapor_fn_desc_t d;
    std::memset(&d, 0, sizeof(d));
    d.struct_size = sizeof(d);
    d.abi_version = VAPOR_ABI_VERSION;
    d.name = name.c_str();
    d.fn = &cpp_bridge;
    d.user = box;
    d.destroy = [](void* u) { delete static_cast<std::function<Value(std::vector<Value>)>*>(u); };
    d.min_args = min_args;
    d.max_args = max_args;
    d.doc = doc.c_str();
    return vapor_ext_register_function(&d);
}
vapor_status_t register_constant(const std::string& name, const Value& v) {
    Handle h = to_handle(v);
    return vapor_ext_register_constant(name.c_str(), h.get());
}
vapor_status_t unregister(const std::string& name) { return vapor_ext_unregister(name.c_str()); }
size_t count() { return vapor_ext_count(); }
std::vector<std::string> name_list() {
    std::vector<std::string> out;
    size_t n = vapor_ext_count();
    for (size_t i = 0; i < n; ++i) {
        char buf[256];
        size_t need = vapor_ext_name_at(i, buf, sizeof(buf));
        if (need <= sizeof(buf)) out.push_back(std::string(buf));
        else {
            std::vector<char> big(need);
            vapor_ext_name_at(i, big.data(), big.size());
            out.push_back(std::string(big.data()));
        }
    }
    return out;
}
Value evaluate(const std::string& expr, vapor_ctx_t* ctx) {
    vapor_ctx_t* c = ctx ? ctx : vapor_ctx_new_default();
    bool owned = !ctx;
    vapor_value_t* out = nullptr;
    vapor_status_t st = vapor_expr_eval(expr.c_str(), c, &out);
    Value r;
    if (st == VAPOR_OK && out) r = out->v;
    if (out) vapor_value_release(out);
    if (owned) vapor_ctx_free(c);
    return r;
}

}  // namespace ext
}  // namespace vapor

// ---------------------------------------------------------------------------
// C ABI 导出符号
// ---------------------------------------------------------------------------
using namespace vapor;
using namespace vapor::ext;

namespace {
uint32_t caps() {
    uint32_t c = VAPOR_ABI_CAP_FUNCTION | VAPOR_ABI_CAP_CONSTANT |
                 VAPOR_ABI_CAP_ATTR | VAPOR_ABI_CAP_EVAL |
                 VAPOR_ABI_CAP_DEPS | VAPOR_ABI_CAP_JSON;
#if !defined(VAPOR_NO_DLOPEN)
    c |= VAPOR_ABI_CAP_PLUGIN;
#endif
    c |= hostabi::caps_r2();
    c |= appabi::caps_r3();
    c |= graphic::caps_bits();
    c |= attr::caps_bits();
    c |= attention::caps_bits();
    c |= parallel::caps_bits();
    c |= r10::caps_bits();          // R10：SCROLL / TERM_MISC / REACTIVE_DIAG / TRACE_SINK
    c |= r11::caps_bits();          // R11：CELL_GRID / DRAW_BUS / GRAPHIC_HANDLE（caps 用满 32 位）
    return c;
}
}  // namespace

VAPOR_EXTERN_C VAPOR_API uint32_t VAPOR_CALL vapor_abi_version(void) { return VAPOR_ABI_VERSION; }
VAPOR_EXTERN_C VAPOR_API uint32_t VAPOR_CALL vapor_abi_capabilities(void) { return caps(); }
VAPOR_EXTERN_C VAPOR_API const char* VAPOR_CALL vapor_abi_build_id(void) {
    static const std::string id = std::string("vapor-expr-abi/1.0/") + VAPOR_VERSION;
    return id.c_str();
}
VAPOR_EXTERN_C VAPOR_API const char* VAPOR_CALL vapor_status_message(vapor_status_t st) {
    switch (st) {
        case VAPOR_OK: return "ok";
        case VAPOR_ERR_INVALID_ARG: return "invalid argument";
        case VAPOR_ERR_BAD_VERSION: return "abi version / struct_size mismatch";
        case VAPOR_ERR_BAD_MAGIC: return "abi magic mismatch";
        case VAPOR_ERR_NOT_FOUND: return "not found";
        case VAPOR_ERR_ALREADY_EXISTS: return "already exists";
        case VAPOR_ERR_TYPE_MISMATCH: return "value type mismatch";
        case VAPOR_ERR_ARITY: return "argument count out of range";
        case VAPOR_ERR_BUFFER_TOO_SMALL: return "buffer too small";
        case VAPOR_ERR_EVAL: return "expression evaluation failed";
        case VAPOR_ERR_PLUGIN: return "plugin load/init failed";
        case VAPOR_ERR_INTERNAL: return "internal error";
        case VAPOR_ERR_UNSUPPORTED: return "capability not available in this build";
    }
    return "unknown status";
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_last_error(char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t { return write_buf(g_error, buf, cap); });
}

// ---- 值 ----
VAPOR_EXTERN_C VAPOR_API vapor_value_t* VAPOR_CALL vapor_value_none(void) {
    return safe<vapor_value_t*>(nullptr, [] { return wrap(Value()); });
}
VAPOR_EXTERN_C VAPOR_API vapor_value_t* VAPOR_CALL vapor_value_bool(int32_t v) {
    return safe<vapor_value_t*>(nullptr, [&] { return wrap(Value(v != 0)); });
}
VAPOR_EXTERN_C VAPOR_API vapor_value_t* VAPOR_CALL vapor_value_int(int64_t v) {
    return safe<vapor_value_t*>(nullptr, [&] { return wrap(Value((long long)v)); });
}
VAPOR_EXTERN_C VAPOR_API vapor_value_t* VAPOR_CALL vapor_value_real(double v) {
    return safe<vapor_value_t*>(nullptr, [&] { return wrap(Value(v)); });
}
VAPOR_EXTERN_C VAPOR_API vapor_value_t* VAPOR_CALL vapor_value_str(const char* s) {
    return safe<vapor_value_t*>(nullptr, [&]() -> vapor_value_t* {
        if (!s) { detail_set_error("value_str: null string"); return nullptr; }
        return wrap(Value(std::string(s)));
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_value_t* VAPOR_CALL vapor_value_strn(const char* s, size_t n) {
    return safe<vapor_value_t*>(nullptr, [&]() -> vapor_value_t* {
        if (!s && n) { detail_set_error("value_strn: null string"); return nullptr; }
        return wrap(Value(std::string(s ? s : "", n)));
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_value_t* VAPOR_CALL vapor_value_list(void) {
    return safe<vapor_value_t*>(nullptr, [] { return wrap(Value::list()); });
}
VAPOR_EXTERN_C VAPOR_API vapor_value_t* VAPOR_CALL vapor_value_dict(void) {
    return safe<vapor_value_t*>(nullptr, [] { return wrap(Value::dict()); });
}
VAPOR_EXTERN_C VAPOR_API vapor_value_t* VAPOR_CALL vapor_value_clone(const vapor_value_t* v) {
    return safe<vapor_value_t*>(nullptr, [&]() -> vapor_value_t* {
        if (!v) { detail_set_error("value_clone: null handle"); return nullptr; }
        return wrap(v->v);
    });
}
VAPOR_EXTERN_C VAPOR_API void VAPOR_CALL vapor_value_release(vapor_value_t* v) { delete v; }
VAPOR_EXTERN_C VAPOR_API vapor_type_t VAPOR_CALL vapor_value_type(const vapor_value_t* v) {
    return v ? type_of(v->v) : VAPOR_TYPE_NONE;
}
VAPOR_EXTERN_C VAPOR_API int32_t VAPOR_CALL vapor_value_get_bool(const vapor_value_t* v) {
    return v && v->v.truthy() ? 1 : 0;
}
VAPOR_EXTERN_C VAPOR_API int64_t VAPOR_CALL vapor_value_get_int(const vapor_value_t* v) {
    return safe<int64_t>(0, [&] { return v ? (int64_t)v->v.integer() : 0; });
}
VAPOR_EXTERN_C VAPOR_API double VAPOR_CALL vapor_value_get_real(const vapor_value_t* v) {
    return safe<double>(0.0, [&] { return v ? v->v.num() : 0.0; });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_value_str_size(const vapor_value_t* v) {
    return v ? v->v.s.size() : 0;
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_value_str_copy(const vapor_value_t* v,
                                                               char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t { return write_buf(v ? v->v.s : std::string(), buf, cap); });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_value_len(const vapor_value_t* v) {
    return safe<size_t>(0, [&] { return v ? v->v.len() : 0; });
}
VAPOR_EXTERN_C VAPOR_API vapor_value_t* VAPOR_CALL vapor_value_at(const vapor_value_t* v,
                                                                 size_t index) {
    return safe<vapor_value_t*>(nullptr, [&]() -> vapor_value_t* {
        if (!v || v->v.k != Value::K::List || index >= v->v.items().size()) return nullptr;
        return wrap(v->v.items()[index]);
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_value_t* VAPOR_CALL vapor_value_dict_get(const vapor_value_t* v,
                                                                       const char* key) {
    return safe<vapor_value_t*>(nullptr, [&]() -> vapor_value_t* {
        if (!v || !key || v->v.k != Value::K::Dict) return nullptr;
        auto it = v->v.fields().find(key);
        return it == v->v.fields().end() ? nullptr : wrap(it->second);
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_value_list_append(
        vapor_value_t* v, const vapor_value_t* x) {
    if (!v || !x || v->v.k != Value::K::List) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&] {
        v->v.items_mut().push_back(x->v); return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_value_dict_set(
        vapor_value_t* v, const char* key, const vapor_value_t* x) {
    if (!v || !x || !key || v->v.k != Value::K::Dict) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&] {
        v->v.fields_mut()[key] = x->v; return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_value_call(
        const vapor_value_t* fn, const vapor_value_t* const* args, size_t argc,
        vapor_value_t** out) {
    if (!fn || !out || (argc && !args)) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        std::vector<Value> a;
        for (size_t i = 0; i < argc; ++i) a.push_back(args[i] ? args[i]->v : Value());
        *out = wrap(call_value(fn->v, std::move(a)));
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_value_stringify(
        const vapor_value_t* v, int32_t repr, char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        std::string s = v ? (repr ? v->v.repr() : v->v.str()) : std::string();
        return write_buf(s, buf, cap);
    });
}

// ---- 上下文 ----
VAPOR_EXTERN_C VAPOR_API vapor_ctx_t* VAPOR_CALL vapor_ctx_new(void) {
    return safe<vapor_ctx_t*>(nullptr, [] { return new vapor_ctx_s; });
}
VAPOR_EXTERN_C VAPOR_API vapor_ctx_t* VAPOR_CALL vapor_ctx_new_default(void) {
    return safe<vapor_ctx_t*>(nullptr, [] {
        auto* c = new vapor_ctx_s;
        install_builtins(c->c);   // 内部已包含 ext::install
        return c;
    });
}
VAPOR_EXTERN_C VAPOR_API void VAPOR_CALL vapor_ctx_free(vapor_ctx_t* c) { delete c; }
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_ctx_set(
        vapor_ctx_t* c, const char* name, const vapor_value_t* v) {
    if (!c || !name || !*name || !v) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&] {
        c->c[name] = v->v; return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_value_t* VAPOR_CALL vapor_ctx_get(
        const vapor_ctx_t* c, const char* name) {
    return safe<vapor_value_t*>(nullptr, [&]() -> vapor_value_t* {
        if (!c || !name) return nullptr;
        auto it = c->c.find(name);
        return wrap(it == c->c.end() ? Value() : it->second);
    });
}
VAPOR_EXTERN_C VAPOR_API int32_t VAPOR_CALL vapor_ctx_has(const vapor_ctx_t* c, const char* name) {
    return c && name && c->c.count(name) ? 1 : 0;
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_ctx_del(vapor_ctx_t* c, const char* name) {
    if (!c || !name) return VAPOR_ERR_INVALID_ARG;
    return c->c.erase(name) ? VAPOR_OK : VAPOR_ERR_NOT_FOUND;
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_ctx_count(const vapor_ctx_t* c) {
    return c ? c->c.size() : 0;
}

// ---- 求值 / 依赖分析 ----
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_expr_eval(
        const char* expr, vapor_ctx_t* c, vapor_value_t** out) {
    if (!expr || !c || !out) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        *out = wrap(vapor::eval(std::string(expr), c->c));
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_expr_deps(
        const char* expr, char* buf, size_t cap, size_t* needed) {
    return safe<size_t>(0, [&]() -> size_t {
        auto d = expr_deps(expr ? expr : "");
        std::string s;
        for (size_t i = 0; i < d.size(); ++i) { if (i) s += '\n'; s += d[i]; }
        size_t n = write_buf(s, buf, cap);
        if (needed) *needed = n;
        return n;
    });
}

// ---- 扩展注册表 ----
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_ext_register_function(
        const vapor_fn_desc_t* d) {
    if (!d || !d->fn || !valid_name(d->name)) return VAPOR_ERR_INVALID_ARG;
    if (d->struct_size < sizeof(vapor_fn_desc_t) || d->abi_version != VAPOR_ABI_VERSION)
        return VAPOR_ERR_BAD_VERSION;
    if (d->min_args < 0 || (d->max_args >= 0 && d->max_args < d->min_args))
        return VAPOR_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lk(g_mutex);
    auto& r = R();
    auto it = r.entries.find(d->name);
    if (it != r.entries.end()) dispose(it->second);   // 同名覆盖（与 Python dict 语义一致）
    else it = r.entries.emplace(d->name, Entry{}).first;
    Entry& e = it->second;
    vapor_destroy_fn_t dtor = d->destroy;
    e.id = r.next_id++;
    e.name = d->name; e.fn = d->fn; e.user = d->user; e.destroy = d->destroy;
    e.owner = std::shared_ptr<void>(d->user, [dtor](void* u) { if (dtor && u) dtor(u); });
    e.min_args = d->min_args; e.max_args = d->max_args;
    e.doc = cstr(d->doc); e.constant = false;
    return VAPOR_OK;
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_ext_register_constant(
        const char* name, const vapor_value_t* v) {
    if (!valid_name(name) || !v) return VAPOR_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lk(g_mutex);
    auto& r = R();
    auto it = r.entries.find(name);
    if (it != r.entries.end()) dispose(it->second);
    else it = r.entries.emplace(name, Entry{}).first;
    Entry& e = it->second;
    e.id = r.next_id++; e.name = name; e.constant = true; e.value = v->v;
    e.owner.reset();
    e.fn = nullptr; e.user = nullptr; e.destroy = nullptr;
    return VAPOR_OK;
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_ext_register_attr(
        const vapor_attr_desc_t* d) {
    if (!d || !d->fn || !valid_name(d->name)) return VAPOR_ERR_INVALID_ARG;
    if (d->struct_size < sizeof(vapor_attr_desc_t) || d->abi_version != VAPOR_ABI_VERSION)
        return VAPOR_ERR_BAD_VERSION;
    std::lock_guard<std::mutex> lk(g_mutex);
    auto& r = R();
    for (auto it = r.attrs.begin(); it != r.attrs.end(); ++it)
        if (it->type == d->type && it->name == d->name) { dispose(*it); r.attrs.erase(it); break; }
    AttrEntry a;
    vapor_destroy_fn_t dtor = d->destroy;
    a.id = r.next_id++; a.type = d->type; a.name = d->name;
    a.fn = d->fn; a.user = d->user; a.destroy = d->destroy;
    a.owner = std::shared_ptr<void>(d->user, [dtor](void* u) { if (dtor && u) dtor(u); });
    r.attrs.push_back(a);
    return VAPOR_OK;
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_ext_unregister(const char* name) {
    if (!name) return VAPOR_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lk(g_mutex);
    auto& r = R();
    bool found = false;
    auto it = r.entries.find(name);
    if (it != r.entries.end()) { dispose(it->second); r.entries.erase(it); found = true; }
    for (auto jt = r.attrs.begin(); jt != r.attrs.end();)
        if (jt->name == name) { dispose(*jt); jt = r.attrs.erase(jt); found = true; }
        else ++jt;
    return found ? VAPOR_OK : VAPOR_ERR_NOT_FOUND;
}
VAPOR_EXTERN_C VAPOR_API void VAPOR_CALL vapor_ext_clear(void) {
    std::lock_guard<std::mutex> lk(g_mutex);
    auto& r = R();
    for (auto& kv : r.entries) dispose(kv.second);
    r.entries.clear();
    for (auto& a : r.attrs) dispose(a);
    r.attrs.clear();
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_ext_count(void) {
    std::lock_guard<std::mutex> lk(g_mutex);
    return R().entries.size() + R().attrs.size();
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_ext_name_at(size_t i, char* buf, size_t cap) {
    std::lock_guard<std::mutex> lk(g_mutex);
    auto& r = R();
    if (i < r.entries.size()) {
        auto it = r.entries.begin(); std::advance(it, i);
        return write_buf(it->first, buf, cap);
    }
    size_t j = i - r.entries.size();
    if (j < r.attrs.size()) return write_buf(r.attrs[j].name, buf, cap);
    return 0;
}
VAPOR_EXTERN_C VAPOR_API const char* VAPOR_CALL vapor_ext_doc(const char* name) {
    if (!name) return nullptr;
    std::lock_guard<std::mutex> lk(g_mutex);
    static thread_local std::string doc;
    auto it = R().entries.find(name);
    if (it == R().entries.end() || it->second.doc.empty()) return nullptr;
    doc = it->second.doc;       // 稳定存储，返回借用指针
    return doc.c_str();
}

// ---- 插件 ----
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_plugin_load(
        const char* path, vapor_plugin_t** out) {
    if (!path || !out) return VAPOR_ERR_INVALID_ARG;
    *out = nullptr;
#if defined(VAPOR_NO_DLOPEN)
    detail_set_error("plugin support disabled (VAPOR_NO_DLOPEN)");
    return VAPOR_ERR_UNSUPPORTED;
#else
    void* h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!h) { detail_set_error(std::string("dlopen: ") + dlerror()); return VAPOR_ERR_PLUGIN; }
    void* sym = dlsym(h, VAPOR_PLUGIN_INIT_NAME);
    if (!sym) { detail_set_error("dlsym: missing vapor_plugin_init"); dlclose(h); return VAPOR_ERR_PLUGIN; }
    vapor_plugin_init_fn init;
    std::memcpy(&init, &sym, sizeof(init));   // 避免 object↔function pointer 强转告警
    uint64_t begin, end;
    { std::lock_guard<std::mutex> lk(g_mutex); begin = R().next_id; }
    uint64_t comp_begin = appabi::component_checkpoint();
    void* user = nullptr;
    vapor_status_t st = init(vapor_abi_table(), VAPOR_ABI_VERSION, &user);
    { std::lock_guard<std::mutex> lk(g_mutex); end = R().next_id; }
    if (st != VAPOR_OK) {
        detail_set_error("plugin init failed: " + std::string(vapor_status_message(st)));
        // 回滚 init 期间的半注册
        std::lock_guard<std::mutex> lk(g_mutex);
        auto& r = R();
        for (auto it = r.entries.begin(); it != r.entries.end();)
            if (it->second.id >= begin) { dispose(it->second); it = r.entries.erase(it); }
            else ++it;
        appabi::component_rollback(comp_begin);
        dlclose(h);
        return VAPOR_ERR_PLUGIN;
    }
    // R13 D5：插件可导出 vapor_plugin_meta() 返回 const vapor_plugin_meta_t*，
    // 装载时自动登记依赖声明并做能力协商（能力/依赖不满足则拒绝装载并回滚）。
    void* msym = dlsym(h, "vapor_plugin_meta");
    if (msym) {
        typedef const vapor_plugin_meta_t* (*meta_fn)(void);
        meta_fn mf = nullptr;
        std::memcpy(&mf, &msym, sizeof(mf));
        const vapor_plugin_meta_t* meta = mf ? mf() : nullptr;
        if (meta && vapor_plugin_meta_install(meta) != VAPOR_OK) {
            detail_set_error(std::string("plugin capability negotiation failed: ") + path);
            std::lock_guard<std::mutex> lk(g_mutex);
            auto& r = R();
            for (auto it = r.entries.begin(); it != r.entries.end();)
                if (it->second.id >= begin) { dispose(it->second); it = r.entries.erase(it); }
                else ++it;
            appabi::component_rollback(comp_begin);
            dlclose(h);
            return VAPOR_ERR_PLUGIN;
        }
    }
    void* fsym = dlsym(h, VAPOR_PLUGIN_FINI_NAME);
    vapor_plugin_fini_fn fini = nullptr;
    if (fsym) std::memcpy(&fini, &fsym, sizeof(fini));
    auto* p = new vapor_plugin_s;
    p->handle = h; p->path = path; p->user = user; p->fini = fini;
    p->id_begin = begin; p->id_end = end;
    p->comp_id_begin = comp_begin;
    *out = p;
    return VAPOR_OK;
#endif
}
VAPOR_EXTERN_C VAPOR_API void VAPOR_CALL vapor_plugin_unload(vapor_plugin_t* p) {
    if (!p) return;
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        auto& r = R();
        for (auto it = r.entries.begin(); it != r.entries.end();)
            if (it->second.id >= p->id_begin && it->second.id < p->id_end) {
                dispose(it->second); it = r.entries.erase(it);
            } else ++it;
        for (auto it = r.attrs.begin(); it != r.attrs.end();)
            if (it->id >= p->id_begin && it->id < p->id_end) {
                dispose(*it); it = r.attrs.erase(it);
            } else ++it;
    }
    appabi::component_rollback(p->comp_id_begin);
    // R4：fini 之前按插件 owner 区间结算图形 delete
    graphic::rollback_owner(p->id_begin, p->id_end);
    attr::rollback_owner(p->id_begin, p->id_end);   // R5：属性 span/自定义属性按区间回滚
    attention::rollback_owner(p->id_begin, p->id_end);  // R6：注意力 watch 登记按区间回滚
    // R7：fini 之前先按 [id_begin,id_end) 精确区间回收任务（deleter 等任务结束）
    parallel::drain_owner(p->id_begin, p->id_end);
    if (p->fini && p->user) p->fini(p->user);
#if !defined(VAPOR_NO_DLOPEN)
    if (p->handle) dlclose(p->handle);
#endif
    delete p;
}
VAPOR_EXTERN_C VAPOR_API const char* VAPOR_CALL vapor_plugin_path(const vapor_plugin_t* p) {
    return p ? p->path.c_str() : nullptr;
}

// ---- 稳定函数表（字段顺序冻结，只能追加） --------------------------------
VAPOR_EXTERN_C VAPOR_API const vapor_abi_t* VAPOR_CALL vapor_abi_table(void) {
    static const vapor_abi_t t = [] {
        vapor_abi_t a;
        std::memset(&a, 0, sizeof(a));
        a.struct_size = sizeof(vapor_abi_t);
        a.abi_version = VAPOR_ABI_VERSION;
        a.magic = VAPOR_ABI_MAGIC;
        a.version = &vapor_abi_version;
        a.capabilities = &vapor_abi_capabilities;
        a.build_id = &vapor_abi_build_id;
        a.status_message = &vapor_status_message;
        a.last_error = &vapor_last_error;
        a.value_none = &vapor_value_none;
        a.value_bool = &vapor_value_bool;
        a.value_int = &vapor_value_int;
        a.value_real = &vapor_value_real;
        a.value_str = &vapor_value_str;
        a.value_strn = &vapor_value_strn;
        a.value_list = &vapor_value_list;
        a.value_dict = &vapor_value_dict;
        a.value_clone = &vapor_value_clone;
        a.value_release = &vapor_value_release;
        a.value_type = &vapor_value_type;
        a.value_get_bool = &vapor_value_get_bool;
        a.value_get_int = &vapor_value_get_int;
        a.value_get_real = &vapor_value_get_real;
        a.value_str_size = &vapor_value_str_size;
        a.value_str_copy = &vapor_value_str_copy;
        a.value_len = &vapor_value_len;
        a.value_at = &vapor_value_at;
        a.value_dict_get = &vapor_value_dict_get;
        a.value_list_append = &vapor_value_list_append;
        a.value_dict_set = &vapor_value_dict_set;
        a.value_call = &vapor_value_call;
        a.value_stringify = &vapor_value_stringify;
        a.ctx_new = &vapor_ctx_new;
        a.ctx_new_default = &vapor_ctx_new_default;
        a.ctx_free = &vapor_ctx_free;
        a.ctx_set = &vapor_ctx_set;
        a.ctx_get = &vapor_ctx_get;
        a.ctx_has = &vapor_ctx_has;
        a.ctx_del = &vapor_ctx_del;
        a.ctx_count = &vapor_ctx_count;
        a.expr_eval = &vapor_expr_eval;
        a.expr_deps = &vapor_expr_deps;
        a.ext_register_function = &vapor_ext_register_function;
        a.ext_register_constant = &vapor_ext_register_constant;
        a.ext_register_attr = &vapor_ext_register_attr;
        a.ext_unregister = &vapor_ext_unregister;
        a.ext_clear = &vapor_ext_clear;
        a.ext_count = &vapor_ext_count;
        a.ext_name_at = &vapor_ext_name_at;
        a.ext_doc = &vapor_ext_doc;
        a.plugin_load = &vapor_plugin_load;
        a.plugin_unload = &vapor_plugin_unload;
        a.plugin_path = &vapor_plugin_path;
        hostabi::fill_r2(a);       // R2 追加字段只在此处填，不重排已有字段
        appabi::fill_r3(a);        // R3 继续只追加
        graphic::fill_r4(a);       // R4 继续只追加
        attr::fill_r5(a);          // R5 继续只追加
        attention::fill_r6(a);     // R6 继续只追加
        parallel::fill_r7(a);      // R7 继续只追加
        r10::fill_r10(a);          // R10 继续只追加
        r13::fill_r13(a);          // R13 继续只追加（caps 已满，能力名走 abi_revision 查询）
        r14::fill_r14(a);          // R14 继续只追加（动画/页面/CSS/模块）
        r13::declare_capabilities(r14::capability_names());
        r11::fill_r11(a);          // R11 C 组模型升级
        return a;
    }();
    return &t;
}
