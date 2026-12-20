// -*- coding: utf-8 -*-
// R2 实现：IO/终端后端表、宿主服务表、数据面编解码入口。
// 复用 expr_abi.cpp 的句柄实体、safe()/错误通道与函数表填充钩子。
#include "vapor/host_ext.hpp"
#include "vapor/graphic_ext.hpp"
#include "vapor/attr_ext.hpp"
#include "vapor/attention_ext.hpp"
#include "vapor/parallel_ext.hpp"
#include "vapor/expr.hpp"
#include "vapor/bindings.hpp"
#include "vapor/host.hpp"
#include "vapor/json_ir.hpp"
#include "vapor/or_ir.hpp"
#include "vapor/util.hpp"
#include "vapor/tty.hpp"
#include <cstdlib>
#include <unistd.h>
#include <algorithm>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace vapor {
namespace ext {
// 与 expr_abi.cpp 的线程局部错误通道共用（实现在 expr_abi.cpp）
void set_error(const std::string& s);
}  // namespace ext
}  // namespace vapor

namespace vapor {
namespace hostabi {
namespace {

template <class Rt, class F>
Rt safe(Rt fallback, F&& f) noexcept {
    try { return f(); }
    catch (const std::exception& e) { ext::set_error(e.what()); return fallback; }
    catch (...) { ext::set_error("unknown C++ exception"); return fallback; }
}

struct IoSlot {
    vapor_io_t io{};
    std::shared_ptr<void> owner;   // 持有 user，deleter 调 destroy
};
struct HostSlot {
    vapor_host_t host{};
    std::shared_ptr<void> owner;
};

std::mutex g_mutex;
IoSlot g_io;
HostSlot g_host;

/* 取快照后解锁再回调：回调内可重新进入任意 vapor_* API，不会死锁；
 * owner 在栈上保活，保证 user 在整个回调期间有效。 */
IoSlot io_snapshot() { std::lock_guard<std::mutex> lk(g_mutex); return g_io; }
HostSlot host_snapshot() { std::lock_guard<std::mutex> lk(g_mutex); return g_host; }

size_t write_buf(const std::string& s, char* buf, size_t cap) {
    size_t need = s.size() + 1;
    if (buf && cap > 0) {
        size_t n = std::min(cap - 1, s.size());
        if (n) std::memcpy(buf, s.data(), n);
        buf[n] = '\0';
    }
    return need;
}
/* 二进制编码统一写盘：返回 OK / BUFFER_TOO_SMALL，needed 恒为所需字节数 */
vapor_status_t write_bytes(const std::string& s, char* buf, size_t cap, size_t* needed) {
    if (needed) *needed = s.size();
    if (!buf || cap < s.size()) return VAPOR_ERR_BUFFER_TOO_SMALL;
    if (!s.empty()) std::memcpy(buf, s.data(), s.size());
    return VAPOR_OK;
}
std::string cbin(const char* p, size_t n) { return (p && n) ? std::string(p, n) : std::string(); }

/* 已知宿主 group 列表（与 _bindings.py 注入面 / host::api 一致） */
const char* const kGroups[] = {
    "vfs", "pkg", "mpx", "debug", "host", "cfg", "terminal", "time",
    "release", "source", "registry", "packages", "commands", "fs", nullptr};
}  // namespace

// ---- 函数表 / 能力位 -------------------------------------------------------
void fill_r2(vapor_abi_t& a) {
    a.io_install       = &vapor_io_install;
    a.io_clear         = &vapor_io_clear;
    a.io_installed     = &vapor_io_installed;
    a.host_install     = &vapor_host_install;
    a.host_clear       = &vapor_host_clear;
    a.host_installed   = &vapor_host_installed;
    a.host_groups      = &vapor_host_groups;
    a.value_from_json  = &vapor_value_from_json;
    a.value_to_json    = &vapor_value_to_json;
    a.value_encode     = &vapor_value_encode;
    a.value_decode     = &vapor_value_decode;
    a.sha256_hex       = &vapor_sha256_hex;
    a.or_verify        = &vapor_or_verify;
    a.configure        = &vapor_configure;
    a.get_json         = &vapor_get_json;
    a.or_build         = &vapor_or_build;
}
uint32_t caps_r2() { return VAPOR_ABI_CAP_IO | VAPOR_ABI_CAP_HOST | VAPOR_ABI_CAP_DATA; }

// ---- IO 接入点 -------------------------------------------------------------
bool io_installed() {
    auto s = io_snapshot();
    return s.io.write || s.io.flush || s.io.read_key || s.io.dimensions ||
           s.io.is_tty || s.io.now;
}
bool io_write(const std::string& bytes) {
    parallel::note_write_touch();   // R7 红线守卫
    auto s = io_snapshot();
    if (!s.io.write) return false;
    vapor_status_t st = s.io.write(s.owner.get(), bytes.data(), bytes.size());
    if (st != VAPOR_OK) {
        ext::set_error("io.write failed: " + std::string(vapor_status_message(st)));
        return false;   // 回落 stdout，不让渲染失败
    }
    return true;
}
bool io_flush() {
    auto s = io_snapshot();
    if (!s.io.flush) return false;
    return s.io.flush(s.owner.get()) == VAPOR_OK;
}
bool io_dimensions(int& w, int& h) {
    auto s = io_snapshot();
    if (!s.io.dimensions) return false;
    int32_t a = 0, b = 0;
    if (s.io.dimensions(s.owner.get(), &a, &b) != VAPOR_OK || a <= 0 || b <= 0) return false;
    w = a; h = b; return true;
}
bool io_is_tty(bool& live) {
    auto s = io_snapshot();
    if (!s.io.is_tty) return false;
    live = s.io.is_tty(s.owner.get()) != 0;
    return true;
}
bool io_read_key(double timeout, std::string& out) {
    auto s = io_snapshot();
    if (!s.io.read_key) return false;
    std::vector<char> buf(256);
    size_t n = s.io.read_key(s.owner.get(), buf.data(), buf.size(), timeout);
    if (!n) return true;            // 已由后端处理，但无输入
    out.assign(buf.data(), std::min(n, buf.size()));
    return true;
}
bool io_now(double& seconds) {
    auto s = io_snapshot();
    if (!s.io.now) return false;
    seconds = s.io.now(s.owner.get());
    return true;
}

// ---- 宿主服务接入点 --------------------------------------------------------
bool host_installed() { return host_snapshot().host.call != nullptr; }
bool host_has_group(const std::string& group) {
    auto s = host_snapshot();
    if (!s.host.call) return false;
    if (s.host.probe) return s.host.probe(s.owner.get(), group.c_str()) != 0;
    // 无 probe 时乐观认为支持，由 call 返回 NOT_FOUND 决定回落
    return true;
}
bool host_call(const std::string& group, const std::string& method,
               const std::vector<Value>& args, Value& out, bool& failed) {
    failed = false;
    auto s = host_snapshot();
    if (!s.host.call) return false;
    std::vector<vapor_value_t*> borrowed;
    borrowed.reserve(args.size());
    for (auto& a : args) borrowed.push_back(new vapor_value_s{a});
    vapor_value_t* result = nullptr;
    vapor_status_t st = s.host.call(s.owner.get(), group.c_str(), method.c_str(),
                                    borrowed.data(), borrowed.size(), &result);
    for (auto* h : borrowed) delete h;
    if (st == VAPOR_ERR_NOT_FOUND) return false;
    if (st != VAPOR_OK || !result) {
        if (result) delete result;
        ext::set_error("host.call " + group + "." + method + " failed: " +
                       vapor_status_message(st));
        failed = true;
        return true;                // 已由宿主接管，但渲染成错误而非回落
    }
    out = result->v;
    delete result;
    return true;
}
std::vector<std::string> host_groups() {
    std::vector<std::string> out;
    for (auto p = kGroups; *p; ++p) if (host_has_group(*p)) out.push_back(*p);
    return out;
}

}  // namespace hostabi
}  // namespace vapor

// ---------------------------------------------------------------------------
// R2 C 导出符号
// ---------------------------------------------------------------------------
using namespace vapor;
using namespace vapor::hostabi;

#define VAPOR_EXTERN_C extern "C"

VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_io_install(const vapor_io_t* io) {
    if (!io) return VAPOR_ERR_INVALID_ARG;
    if (io->struct_size < sizeof(vapor_io_t) || io->abi_version != VAPOR_ABI_VERSION)
        return VAPOR_ERR_BAD_VERSION;
    vapor_destroy_fn_t dtor = io->destroy;
    IoSlot slot;
    slot.io = *io;
    slot.owner = std::shared_ptr<void>(io->user, [dtor](void* u) { if (dtor && u) dtor(u); });
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        g_io = std::move(slot);   // 旧 owner 在此释放（若无其他快照存活）
    }
    parallel::epoch_bump();       // R8：换 IO 宿主，旧代际结果直接丢弃
    // 全局 TTY 对象构造早于安装，这里同步 is_tty 判定与帧缓冲状态
    bool live = false;
    if (io_is_tty(live)) {
        tty.live = live;
        const char* force = std::getenv("VAPOR_FORCE_COLOR");
        tty.color = live || (force && *force);
        tty._frame_valid = false;
        // 宿主注入 read_key 时库无法在回调内部改 termios；装表时若 stdin 是真 tty，
        // 直接切持久 non-ECHO，堵住鼠标追踪序列被内核回显的窗口。
        if (live) tty.enable_raw();
    }
    return VAPOR_OK;
}
VAPOR_EXTERN_C VAPOR_API int32_t VAPOR_CALL vapor_tty_raw(int32_t enable) {
    if (enable > 0) tty.enable_raw();
    else if (enable == 0) tty.disable_raw();
    return tty.raw_persistent() ? 1 : 0;
}
VAPOR_EXTERN_C VAPOR_API void VAPOR_CALL vapor_io_clear(void) {
    { std::lock_guard<std::mutex> lk(g_mutex); g_io = IoSlot{}; }
    tty.disable_raw();
    tty.live = isatty(STDOUT_FILENO) != 0;
    const char* force = std::getenv("VAPOR_FORCE_COLOR");
    tty.color = tty.live || (force && *force);
    tty._frame_valid = false;
    // R4：同步 TTY 的帧缓冲有效性时，注册表一并 dispose（按 owner 区间结算）
    graphic::dispose_all();
    attr::dispose_all();    // R5：属性 span 表一并 dispose（内建属性保留）
    attention::dispose_all();  // R6：注意力面一并 dispose
    parallel::drain_all();     // R7：io_clear 时 drain 全池
}
VAPOR_EXTERN_C VAPOR_API int32_t VAPOR_CALL vapor_io_installed(void) {
    return io_installed() ? 1 : 0;
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_host_install(const vapor_host_t* host) {
    if (!host || !host->call) return VAPOR_ERR_INVALID_ARG;
    if (host->struct_size < sizeof(vapor_host_t) || host->abi_version != VAPOR_ABI_VERSION)
        return VAPOR_ERR_BAD_VERSION;
    vapor_destroy_fn_t dtor = host->destroy;
    HostSlot slot;
    slot.host = *host;
    slot.owner = std::shared_ptr<void>(host->user, [dtor](void* u) { if (dtor && u) dtor(u); });
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        g_host = std::move(slot);
    }
    parallel::epoch_bump();       // R8：换 host 服务表，旧代际结果直接丢弃
    // 立即让 bindings.B / 表达式 ctx 反映新的宿主服务
    host::api();
    return VAPOR_OK;
}
VAPOR_EXTERN_C VAPOR_API void VAPOR_CALL vapor_host_clear(void) {
    { std::lock_guard<std::mutex> lk(g_mutex); g_host = HostSlot{}; }
    host::api();
}
VAPOR_EXTERN_C VAPOR_API int32_t VAPOR_CALL vapor_host_installed(void) {
    return host_installed() ? 1 : 0;
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_host_groups(char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        std::string s;
        for (auto& g : host_groups()) { if (!s.empty()) s += '\n'; s += g; }
        return write_buf(s, buf, cap);
    });
}

// ---- 数据面 ---------------------------------------------------------------
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_value_from_json(
        const char* text, vapor_value_t** out) {
    if (!text || !out) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        *out = new vapor_value_s{json_loads(text)};
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_value_to_json(
        const vapor_value_t* v, int32_t pretty, char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        std::string s = v ? json_dumps(v->v, pretty != 0, false) : std::string("null");
        return write_buf(s, buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_value_encode(
        const vapor_value_t* v, int32_t format, char* buf, size_t cap, size_t* needed) {
    if (!v) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        std::string s;
        switch ((vapor_data_format_t)format) {
            case VAPOR_DATA_JSON:    s = json_dumps(v->v, false, false); break;
            case VAPOR_DATA_CBOR:    s = cbor_encode(v->v); break;
            case VAPOR_DATA_MSGPACK: s = msgpack_encode(v->v); break;
            case VAPOR_DATA_UBJSON:  s = ubjson_encode(v->v); break;
            case VAPOR_DATA_BASE64:  s = b64_encode(v->v.s); break;
            case VAPOR_DATA_REPR:    s = v->v.repr(); break;
            default: return VAPOR_ERR_UNSUPPORTED;
        }
        return write_bytes(s, buf, cap, needed);
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_value_decode(
        int32_t format, const char* bytes, size_t n, vapor_value_t** out) {
    if (!out || (n && !bytes)) return VAPOR_ERR_INVALID_ARG;
    if ((vapor_data_format_t)format == VAPOR_DATA_REPR) return VAPOR_ERR_UNSUPPORTED;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        std::string b = cbin(bytes, n);
        Value v;
        switch ((vapor_data_format_t)format) {
            case VAPOR_DATA_JSON:    v = json_loads(b); break;
            case VAPOR_DATA_CBOR:    v = cbor_decode(b); break;
            case VAPOR_DATA_MSGPACK: v = msgpack_decode(b); break;
            case VAPOR_DATA_UBJSON:  v = ubjson_decode(b); break;
            case VAPOR_DATA_BASE64:  v = Value(b64_decode(b)); break;
            default: return VAPOR_ERR_UNSUPPORTED;
        }
        *out = new vapor_value_s{v};
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_sha256_hex(
        const char* data, size_t n, char out[65]) {
    if (!out) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        std::string h = sha256_hex(cbin(data, n));
        std::memcpy(out, h.c_str(), 65);
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_or_verify(
        const char* src, size_t n, char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        Value r = verify_or(cbin(src, n));
        return write_buf(json_dumps(r, false, false), buf, cap);
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_configure(const char* json) {
    if (!json) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        Value r = host::configure_json(json);
        return r.truthy() ? VAPOR_OK : VAPOR_ERR_INVALID_ARG;
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_get_json(
        const char* name, char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        Value v = name ? get(name) : Value();
        return write_buf(json_dumps(v, false, false), buf, cap);
    });
}

VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_or_build(
        const char* tpl, char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        std::string src = build(tpl ? tpl : "");
        return write_buf(src, buf, cap);
    });
}
