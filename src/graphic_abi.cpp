// -*- coding: utf-8 -*-
// R4 C ABI：caps_install/clear/installed/detect、frame_begin/commit、
// 组件 ctx 图形访问器、fill_r4，以及 halfblock 默认后端的产行函数。
#include "vapor/graphic_ext.hpp"
#include "vapor/parallel_ext.hpp"
#include "vapor/abi_handles.hpp"
#include "vapor/app.hpp"
#include "vapor/components.hpp"
#include "vapor/host_ext.hpp"
#include "vapor/json_ir.hpp"
#include "vapor/util.hpp"
#include <algorithm>
#include <cstring>
#include <mutex>
#include <string>

namespace vapor {
namespace ext { void set_error(const std::string&); }
namespace graphic {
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
inline vapor_value_t* wrap(const Value& v) { return new vapor_value_s{v}; }

}  // namespace

void fill_r4(vapor_abi_t& a) {
    a.caps_install       = &vapor_caps_install;
    a.caps_clear         = &vapor_caps_clear;
    a.caps_installed     = &vapor_caps_installed;
    a.caps_detect        = &vapor_caps_detect;
    a.frame_begin        = &vapor_frame_begin;
    a.frame_commit       = &vapor_frame_commit;
    a.ctx_caps           = &vapor_ctx_caps;
    a.ctx_graphic_place  = &vapor_ctx_graphic_place;
    a.ctx_graphic_delete = &vapor_ctx_graphic_delete;
    a.ctx_graphic_key    = &vapor_ctx_graphic_key;
}

void install_caps(const vapor_caps_t& c) {
    vapor_caps_t fixed = c;
    fixed.kitty_placeholders = 0;
    fixed.kitty_inband_only = 1;
    if (!fixed.probe_epoch) fixed.probe_epoch = 1;
    set_caps_direct(fixed);
    vapor::provide("caps", caps_value());
}
void clear_caps() {
    set_caps_off();
    vapor::provide("caps", Value());
}

// halfblock：▀ + 24 位 fg/bg + disp_width/clip/pad；零重构覆盖无能力终端
std::vector<std::string> halfblock_lines(const std::string& source,
                                         int w, int h, int width) {
    w = std::max(1, std::min(w, width));
    h = std::max(1, h);
    std::string s = source.empty() ? "img" : source;
    unsigned seed = 0;
    for (unsigned char ch : s) seed = seed * 131u + ch;
    std::vector<std::string> out;
    for (int r = 0; r < h; ++r) {
        std::string line;
        for (int c = 0; c < w; ++c) {
            unsigned x = seed + (unsigned)(r * 73 + c * 37);
            int fg_r = x & 255, fg_g = (x >> 8) & 255, fg_b = (x >> 16) & 255;
            int bg_r = 255 - fg_r, bg_g = 255 - fg_g, bg_b = 255 - fg_b;
            line += "\033[38;2;" + std::to_string(fg_r) + ";" +
                    std::to_string(fg_g) + ";" + std::to_string(fg_b) + "m";
            line += "\033[48;2;" + std::to_string(bg_r) + ";" +
                    std::to_string(bg_g) + ";" + std::to_string(bg_b) + "m";
            line += "▀";
        }
        line += "\033[0m";
        out.push_back(clip(line, width));
    }
    return out;
}

}  // namespace graphic
}  // namespace vapor

// ---------------------------------------------------------------------------
// R4 C 导出符号
// ---------------------------------------------------------------------------
using namespace vapor;
using namespace vapor::graphic;
#define VAPOR_EXTERN_C extern "C"

VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_caps_install(const vapor_caps_t* caps) {
    if (!caps) return VAPOR_ERR_INVALID_ARG;
    if (caps->struct_size < sizeof(vapor_caps_t) || caps->abi_version != VAPOR_ABI_VERSION)
        return VAPOR_ERR_BAD_VERSION;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        vapor_caps_t c = *caps;
        c.kitty_placeholders = 0;         // R4 恒 false
        c.kitty_inband_only = 1;          // R4 恒 true
        bool implicit_probe = (c.probe_epoch == 0);
        if (implicit_probe) c.probe_epoch = 1;
        set_caps_direct(c);
        vapor::parallel::epoch_bump();   // R8：换 backend / tmux 进出 → 旧代际结果直接丢弃
        // 宿主直接填了 probe_epoch 的结果则照单全收；否则隐式跑一次探测
        if (implicit_probe) run_probe(nullptr);
        vapor::provide("caps", caps_value());
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API void VAPOR_CALL vapor_caps_clear(void) {
    set_caps_off();
    vapor::parallel::epoch_bump();      // R8：能力面撤销也是代际变化
    vapor::provide("caps", Value());
}
VAPOR_EXTERN_C VAPOR_API int32_t VAPOR_CALL vapor_caps_installed(void) {
    return caps_installed() ? 1 : 0;
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_caps_detect(vapor_caps_t* out) {
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        run_probe(out);
        vapor::parallel::epoch_bump();  // R8：probe_epoch 递增同步 bump
        vapor::provide("caps", caps_value());
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_frame_begin(
        uint64_t render_seq, vapor_frame_t** out) {
    if (!out) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        vapor_frame_t* f = new vapor_frame_t{};
        f->struct_size = sizeof(vapor_frame_t);
        f->abi_version = VAPOR_ABI_VERSION;
        f->render_seq = render_seq;
        f->epoch = probe_epoch();
        f->sync_output = caps_installed() && caps().sync_output != 0 ? 1 : 0;
        begin_frame(render_seq);
        *out = f;
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API size_t VAPOR_CALL vapor_frame_commit(
        vapor_frame_t* f, char* buf, size_t cap) {
    return safe<size_t>(0, [&]() -> size_t {
        if (!f) return 0;
        // 两段式：buf=NULL 只查所需字节数，不 commit、不释放句柄
        std::string diag = last_commit_diag() + " sent=0 live=" + std::to_string(live_count());
        if (!buf || cap == 0) return diag.size() + 1;
        bool dirty = frame_has_pending(f->render_seq);
        bool sent = commit_frame(f->render_seq, std::string(), dirty);
        diag = last_commit_diag() + " sent=" + (sent ? "1" : "0") +
               " live=" + std::to_string(live_count());
        delete f;                         // 一次提交即释放帧句柄
        return write_buf(diag, buf, cap);
    });
}

// ---- 组件 ctx 图形访问器 --------------------------------------------------
static const vapor::RenderContext* rc_of(vapor_component_ctx_t* c) { return c ? c->rc : nullptr; }

VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_ctx_caps(
        vapor_component_ctx_t* c, vapor_value_t** out) {
    if (!c || !out || !rc_of(c)) return VAPOR_ERR_INVALID_ARG;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        *out = wrap(caps_value());
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_ctx_graphic_place(
        vapor_component_ctx_t* c, const vapor_graphic_intent_t* it) {
    if (!c || !it || !rc_of(c)) return VAPOR_ERR_INVALID_ARG;
    if (it->struct_size < sizeof(vapor_graphic_intent_t) || it->abi_version != VAPOR_ABI_VERSION)
        return VAPOR_ERR_BAD_VERSION;
    return safe<vapor_status_t>(VAPOR_ERR_INTERNAL, [&]() -> vapor_status_t {
        vapor_graphic_intent_t d = *it;
        // owner 区间：插件来源按 [id_begin,id_end) 登记，供精确回滚
        if (!d.owner_begin && !d.owner_end) {
            d.owner_begin = c->owner_begin;
            d.owner_end = c->owner_end;
        }
        if (!d.epoch) d.epoch = probe_epoch();
        place(d);
        // tag 用于 component_unregister 按名结算
        tag_current_intent(d.id, rc_of(c)->tag);
        return VAPOR_OK;
    });
}
VAPOR_EXTERN_C VAPOR_API vapor_status_t VAPOR_CALL vapor_ctx_graphic_delete(
        vapor_component_ctx_t* c, uint64_t id) {
    if (!c || !rc_of(c)) return VAPOR_ERR_INVALID_ARG;
    remove(id);
    return VAPOR_OK;
}
VAPOR_EXTERN_C VAPOR_API uint64_t VAPOR_CALL vapor_ctx_graphic_key(
        vapor_component_ctx_t* c, const char* key) {
    if (!c || !rc_of(c) || !key) return 0;
    return key_id(std::string(key));
}
