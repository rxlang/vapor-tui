// -*- coding: utf-8 -*-
// R4 核心：出口层能力单例 + 探测状态机 + intent/epoch 注册表 + 帧 commit 顺序
// + 四个 backend 编码器（出口层；引擎不知道协议存在）。
#include "vapor/graphic_ext.hpp"
#include "vapor/attention_ext.hpp"
#include "vapor/parallel_ext.hpp"
#include "vapor/r10_ext.hpp"
#include "vapor/r13_ext.hpp"
#include "vapor/r11_ext.hpp"
#include "vapor/util.hpp"
#include "vapor/app_ext.hpp"
#include "vapor/host_ext.hpp"
#include "vapor/util.hpp"
#include "vapor/json_ir.hpp"
#include "vapor/tty.hpp"
#include <algorithm>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <sstream>

namespace vapor {
namespace ext { void set_error(const std::string&); }

namespace graphic {
namespace {

std::mutex g_mutex;
vapor_caps_t g_caps{};
bool g_caps_on = false;
uint64_t g_probe_epoch = 0;
std::deque<std::string> g_pending_input;      // 探测残留，按序归还输入队列
std::vector<std::string> g_graphic_errors;    // <GraphicError> 只进 debug_trace

// ---- intent / epoch 注册表 -------------------------------------------------
std::map<uint64_t, Intent> g_live;            // 当前存活
std::map<uint64_t, std::vector<Intent>> g_epoch_intents;  // epoch -> 存活集合
std::deque<uint64_t> g_frame_epochs;      // 与 App::frames 对齐（上限 200）
uint64_t g_next_intent_id = 1;
uint64_t g_epoch = 0;
constexpr size_t kMaxEpochs = 200;             // 与 App::frames 上限对齐

// 本帧状态
uint64_t g_frame_seq = 0;
std::map<uint64_t, Intent> g_frame_declared;   // 本帧声明存活（place / replay）
std::set<uint64_t> g_frame_removed;            // 本帧显式删除
bool g_frame_sync = false;
std::string g_last_commit_diag;

uint64_t fnv1a(const std::string& s) {
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ull; }
    return h ? h : 1;
}
void err(const std::string& msg) {
    ext::set_error(msg);
    std::lock_guard<std::mutex> lk(g_mutex);
    g_graphic_errors.push_back("<GraphicError: " + msg + ">");
    // R13 D4：不再只留 debug_trace，升格为统一 trace 总线的 graphic_error 来源
    r13::trace_graphic_error(msg);
    if (g_graphic_errors.size() > 200) g_graphic_errors.erase(g_graphic_errors.begin());
}
std::string tmux_wrap(const std::string& payload, const vapor_caps_t& c) {
    if (!c.tmux_passthrough) return payload;
    std::string inner;
    for (char ch : payload) { inner += ch; if (ch == '\033') inner += '\033'; }
    return "\033Ptmux;" + inner + "\033\\";
}
// 确定性 base64（编码器用，避免把任意二进制塞进 ANSI）
std::string b64(const std::string& in) {
    static const char* T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    size_t i = 0;
    while (i + 2 < in.size()) {
        uint32_t v = ((uint8_t)in[i] << 16) | ((uint8_t)in[i+1] << 8) | (uint8_t)in[i+2];
        out += T[(v >> 18) & 63]; out += T[(v >> 12) & 63];
        out += T[(v >> 6) & 63];  out += T[v & 63];
        i += 3;
    }
    if (i < in.size()) {
        uint32_t v = (uint8_t)in[i] << 16;
        if (i + 1 < in.size()) v |= (uint8_t)in[i+1] << 8;
        out += T[(v >> 18) & 63]; out += T[(v >> 12) & 63];
        out += (i + 1 < in.size()) ? T[(v >> 6) & 63] : '=';
        out += '=';
    }
    return out;
}
// 用 source 生成确定性载荷（R4 不做真实图像解码；编码器只负责出口字节形状）
std::string payload_of(const Intent& it) {
    std::string s = it.source.empty() ? ("g" + std::to_string(it.id)) : it.source;
    if (it.encode_hint == "empty") return "";
    return s;
}
size_t bitmap_estimate(const Intent& it, const vapor_caps_t& c) {
    size_t pxw = (size_t)(c.cell_px_w > 0 ? c.cell_px_w : 8) * (size_t)std::max(1, it.w);
    size_t pxh = (size_t)(c.cell_px_h > 0 ? c.cell_px_h : 16) * (size_t)std::max(1, it.h);
    return pxw * pxh * 4;
}

}  // namespace

// ---- caps 单例 -------------------------------------------------------------
void set_caps_direct(const vapor_caps_t& c) {
    std::lock_guard<std::mutex> lk(g_mutex);
    g_caps = c; g_caps_on = true;
}
void set_caps_off() {
    std::lock_guard<std::mutex> lk(g_mutex);
    g_caps = vapor_caps_t{}; g_caps_on = false;
}
void tag_current_intent(uint64_t id, const std::string& tag) {
    std::lock_guard<std::mutex> lk(g_mutex);
    auto it = g_frame_declared.find(id);
    if (it != g_frame_declared.end()) it->second.tag = tag;
}
bool caps_installed() { std::lock_guard<std::mutex> lk(g_mutex); return g_caps_on; }
const vapor_caps_t& caps() { return g_caps; }   // 只读单例，调用方自行取快照
uint64_t probe_epoch() { std::lock_guard<std::mutex> lk(g_mutex); return g_probe_epoch; }
uint32_t caps_bits() { return VAPOR_ABI_CAP_GRAPHIC | VAPOR_ABI_CAP_FRAME | VAPOR_ABI_CAP_CAPS; }

Value caps_value() {
    vapor_caps_t c;
    { std::lock_guard<std::mutex> lk(g_mutex); c = g_caps; }
    const char* bn = "none";
    switch (c.backend) {
        case VAPOR_GB_HALFBLOCK: bn = "halfblock"; break;
        case VAPOR_GB_SIXEL: bn = "sixel"; break;
        case VAPOR_GB_KITTY_GRAPHICS: bn = "kitty_graphics"; break;
        case VAPOR_GB_ITERM2: bn = "iterm2"; break;
        default: break;
    }
    return Value::dict({
        {"backend", Value(bn)}, {"backend_id", Value((long long)c.backend)},
        {"cell_px_w", Value((long long)c.cell_px_w)},
        {"cell_px_h", Value((long long)c.cell_px_h)},
        {"sixel_regs", Value((long long)c.sixel_regs)},
        {"sixel_geom", Value((long long)c.sixel_geom)},
        {"kitty_placeholders", Value(c.kitty_placeholders != 0)},
        {"kitty_inband_only", Value(c.kitty_inband_only != 0)},
        {"sync_output", Value(c.sync_output != 0)},
        {"tmux_passthrough", Value(c.tmux_passthrough != 0)},
        {"max_bitmap_bytes", Value((long long)c.max_bitmap_bytes)},
        {"clipboard_osc52", Value(c.clipboard_osc52 != 0)},
        {"kbd_csi_u", Value(c.kbd_csi_u != 0)},
        {"probe_epoch", Value((long long)c.probe_epoch)},
        {"installed", Value(g_caps_on)}});
}

Value caps_debug_view() {
    std::vector<std::string> es;
    { std::lock_guard<std::mutex> lk(g_mutex); es = g_graphic_errors; }
    VList l;
    for (auto& e : es) l.push_back(Value(e));
    return Value::dict({{"caps", caps_value()},
                        {"probe_epoch", Value((long long)probe_epoch())},
                        {"graphic_live", Value((long long)live_count())},
                        {"graphic_errors", Value::list(std::move(l))}});
}

// ---- 探测状态机（宿主/出口层） ---------------------------------------------
void push_pending_input(const std::string& bytes) {
    if (bytes.empty()) return;
    std::lock_guard<std::mutex> lk(g_mutex);
    g_pending_input.push_back(bytes);
}
bool take_pending_input(std::string& out) {
    std::lock_guard<std::mutex> lk(g_mutex);
    if (g_pending_input.empty()) return false;
    out = g_pending_input.front(); g_pending_input.pop_front();
    return true;
}

void run_probe(vapor_caps_t* out_or_null) {
    if (!attention::probe_allowed()) return;   // R6：探测绑被注意的组件
    vapor_caps_t c;
    { std::lock_guard<std::mutex> lk(g_mutex); c = g_caps; }
    c.kitty_placeholders = 0;      // R4 恒 false
    c.kitty_inband_only = 1;       // R4 恒 true（Android 无共享内存/文件命名空间）
    { std::lock_guard<std::mutex> lk(g_mutex); c.probe_epoch = ++g_probe_epoch; }

    // 硬规则：tmux 下不发查询（DA1 恒谎报属性 4），直接保守降级
    const char* tmux = std::getenv("TMUX");
    if (c.tmux_passthrough || (tmux && *tmux)) {
        c.tmux_passthrough = 1;
        c.sync_output = 0;
        c.backend = VAPOR_GB_HALFBLOCK;     // 保守降级；宿主显式装 sixel 时再升级
        { std::lock_guard<std::mutex> lk(g_mutex); g_caps = c; }
        if (out_or_null) *out_or_null = c;
        return;
    }
    // 不按 TERM_PROGRAM 分支（ssh 不转发环境变量，伪装成 kitty 会让对端以为支持 shm）
    // 查询批次：kitty a=q → XTVERSION → XTSMGRAPHICS → CSI 16 t → DA1 作终止屏障
    std::string q = vapor::r11::probe_queries();   // R11 D3：宿主自定义查询序列
    if (q.empty()) {
        q += "\033_G a=q,t=d,f=24\033\\";      // kitty graphics 能力
        q += "\033[>0q";                        // XTVERSION
        q += "\033_G ?\033\\";                  // XTSMGRAPHICS（sixel 几何/寄存器）
        q += "\033[16t";                        // cell 像素尺寸
        q += "\033[c";                          // DA1 终止屏障
    }
    bool wrote = hostabi::io_write(q);
    std::string buf;
    bool barrier = false;
    if (wrote) {
        // 短超时 100–200ms，DA1 到达即收工，接受部分应答
        int32_t tmo = vapor::r11::probe_timeout_ms();
        double wait_s = tmo > 0 ? std::min(0.4, (double)tmo / 1000.0) : 0.06;
        (void)tmo;
        for (int i = 0; i < 3 && !barrier; ++i) {
            std::string chunk;
            if (!hostabi::io_read_key(wait_s, chunk) || chunk.empty()) continue;
            buf += chunk;
            size_t p = buf.find("\033[?");
            while (p != std::string::npos) {
                size_t e = buf.find('c', p + 2);
                if (e == std::string::npos) break;
                barrier = true;                 // DA1 到达
                buf.erase(p, e - p + 1);
                p = buf.find("\033[?", p);
            }
        }
    }
    // 解析部分应答
    // CSI 16 ; h ; w t
    size_t p = 0;
    while ((p = buf.find("\033[16;", p)) != std::string::npos) {
        size_t e = buf.find('t', p + 5);
        if (e == std::string::npos) break;
        auto nums = split(buf.substr(p + 5, e - p - 5), ';');
        if (nums.size() >= 2) {
            c.cell_px_h = std::atoi(nums[0].c_str());
            c.cell_px_w = std::atoi(nums[1].c_str());
        }
        p = e + 1;
    }
    // XTSMGRAPHICS / kitty 应答里带 sixel 寄存器/几何
    if (buf.find("_G") != std::string::npos || buf.find("Sixel") != std::string::npos) {
        c.sixel_regs = c.sixel_regs ? c.sixel_regs : 256;
        c.sixel_geom = c.sixel_geom ? c.sixel_geom : 1024;
    }
    // XTVERSION 只用于 backend 判定；绝不读 TERM_PROGRAM
    std::string ver;
    size_t vp = buf.find("\033P>|");
    if (vp != std::string::npos) {
        size_t ve = buf.find("\033\\", vp + 4);
        if (ve != std::string::npos) ver = buf.substr(vp + 4, ve - vp - 4);
    }
    if (c.backend == VAPOR_GB_NONE || c.backend == VAPOR_GB_HALFBLOCK) {
        std::string lv = lower(ver);
        int32_t hint = vapor::r11::whitelist_backend(lv);   // R11 D3：XTVERSION 白名单可配
        if (hint) c.backend = hint;
        else if (c.sixel_regs) c.backend = VAPOR_GB_SIXEL;
        else c.backend = VAPOR_GB_HALFBLOCK;   // 无应答 → 默认 halfblock
    }
    // 残留字节按序归还输入队列；超时后晚到的字节绝不当用户输入
    if (barrier && !buf.empty()) push_pending_input(buf);
    { std::lock_guard<std::mutex> lk(g_mutex); g_caps = c; }
    if (out_or_null) *out_or_null = c;
}

void on_resize() {
    std::lock_guard<std::mutex> lk(g_mutex);
    if (g_caps_on) ++g_probe_epoch, ++g_caps.probe_epoch;
}

// ---- intent 收集 -----------------------------------------------------------
uint64_t key_id(const std::string& key) { return fnv1a("for:" + key); }

void place_intent(const Intent& it) {
    std::lock_guard<std::mutex> lk(g_mutex);
    g_frame_declared[it.id] = it;
    g_frame_removed.erase(it.id);
}
void place(const vapor_graphic_intent_t& d) {
    if (d.id == 0) { err("graphic_place: id must be non-zero"); return; }
    Intent it;
    it.id = d.id; it.z = d.z;
    it.row = std::max(1, d.row); it.col = std::max(1, d.col);
    it.w = std::max(1, d.w); it.h = std::max(1, d.h);
    it.source = d.source ? d.source : "";
    it.source_kind = d.source_kind; it.format = d.format;
    it.owner_begin = d.owner_begin; it.owner_end = d.owner_end;
    it.epoch = d.epoch;
    it.encode_hint = d.encode_hint ? d.encode_hint : "";
    it.user = d.user; it.delete_cb = d.delete_cb;
    place_intent(it);
}
void remove(uint64_t id) {
    if (!id) return;
    std::lock_guard<std::mutex> lk(g_mutex);
    g_frame_removed.insert(id);
    g_frame_declared.erase(id);
}
void replay_placement(uint64_t id) {
    std::lock_guard<std::mutex> lk(g_mutex);
    auto it = g_live.find(id);
    if (it != g_live.end()) {
        g_frame_declared[id] = it->second;      // 重放 place，不新建 id
        g_frame_removed.erase(id);
    }
}

// ---- 编码器（出口层） ------------------------------------------------------
std::string tmux_envelope(const std::string& payload, const vapor_caps_t& c) {
    return tmux_wrap(payload, c);
}
bool too_big(const Intent& it, const vapor_caps_t& c) {
    if (!c.max_bitmap_bytes) return false;
    return bitmap_estimate(it, c) > c.max_bitmap_bytes;
}

// R7：纯编码体。error 非空时只写传出参数，绝不写线程局部/全局诊断状态。
std::string encode_place_quiet(const Intent& it, const vapor_caps_t& c,
                               std::string* error) {
    auto fail = [&](const std::string& m) -> std::string {
        if (error) *error = m;
        return std::string();
    };
    if (too_big(it, c)) return fail("encode_place: bitmap exceeds max_bitmap_bytes, fallback halfblock");
    std::string data = payload_of(it);
    if (data.empty()) return fail("encode_place: empty source, fallback halfblock");
    std::string out;
    switch (c.backend) {
        case VAPOR_GB_HALFBLOCK:
            return "";                          // 引擎内 <Image> 产行，无编码器
        case VAPOR_GB_SIXEL: {
            // DCS q：调色板 + RGB 定义，按 cell_px_w/h 换算；载荷未压缩、无缩放、无 alpha
            int pw = (c.cell_px_w > 0 ? c.cell_px_w : 8) * it.w;
            int ph = (c.cell_px_h > 0 ? c.cell_px_h : 16) * it.h;
            int regs = c.sixel_regs > 0 ? c.sixel_regs : 256;
            int geom = c.sixel_geom > 0 ? c.sixel_geom : 1024;
            std::string d = "\033Pq\"1;1;" + std::to_string(std::min(pw, geom)) + ";" +
                            std::to_string(std::min(ph, geom));
            d += "#0;2;0;0;0";
            int n = std::min(regs, (int)data.size());
            for (int i = 0; i < n; ++i) {
                int v = (unsigned char)data[i];
                d += "#" + std::to_string(i % std::max(1, regs)) + ";2;" +
                     std::to_string(v) + ";" + std::to_string(v) + ";" + std::to_string(v);
            }
            d += "#0" + std::string((size_t)std::min(pw * ph, 4096), '?');
            d += "\033\\";
            out = tmux_wrap(d, c);
            break;
        }
        case VAPOR_GB_KITTY_GRAPHICS: {
            // 必须 t=d in-band；禁 shm / 文件路径；a=T 传数据 → a=p 按 id 放置
            std::string enc = b64(data);
            out = "\033_G a=T,i=" + std::to_string(it.id) + ",t=d,f=100;" + enc + "\033\\";
            out += "\033_G a=p,i=" + std::to_string(it.id) +
                   ",r=" + std::to_string(it.row) + ",c=" + std::to_string(it.col) +
                   ",w=" + std::to_string(it.w) + ",h=" + std::to_string(it.h) +
                   ",z=" + std::to_string(it.z) + "\033\\";
            out = tmux_wrap(out, c);
            break;
        }
        case VAPOR_GB_ITERM2: {
            // OSC 1337 + File= + 整段 base64；无 id、无 placement
            std::string enc = b64(data);
            out = "\033]1337;File=inline=1;size=" + std::to_string(enc.size()) +
                  ":" + enc + "\007";
            break;                              // tmux 下不可用（见 run_probe 的保守降级）
        }
        default:
            return "";
    }
    return out;
}
std::string encode_place(const Intent& it, const vapor_caps_t& c) {
    std::string error;
    std::string out = encode_place_quiet(it, c, &error);
    if (!error.empty()) err(error);
    return out;
}
// 主线程取本帧 declared 的不可变副本（工作线程绝不摸 g_mutex/g_frame_declared）
std::vector<Intent> declared_snapshot() {
    std::lock_guard<std::mutex> lk(g_mutex);
    std::vector<Intent> out;
    for (auto& kv : g_frame_declared) out.push_back(kv.second);
    return out;
}
std::string encode_delete(const Intent& it, const vapor_caps_t& c) {
    switch (c.backend) {
        case VAPOR_GB_HALFBLOCK: return "";
        case VAPOR_GB_KITTY_GRAPHICS:
            return tmux_wrap("\033_G a=d,i=" + std::to_string(it.id) + "\033\\", c);
        case VAPOR_GB_SIXEL:
            // Sixel 无 id：靠 CSI K 擦行 + 重画，返回空（残影由行 diff 覆盖）
            return "";
        case VAPOR_GB_ITERM2:
            return "";                          // 无 id：每帧全删全放
        default: return "";
    }
}

// ---- 帧边界与 commit 顺序 --------------------------------------------------
void begin_frame(uint64_t render_seq) {
    std::lock_guard<std::mutex> lk(g_mutex);
    g_frame_seq = render_seq;
    g_frame_declared.clear();
    g_frame_removed.clear();
    g_frame_sync = g_caps_on && g_caps.sync_output != 0;
    ++g_epoch;
}
bool frame_has_pending(uint64_t render_seq) {
    (void)render_seq;
    std::lock_guard<std::mutex> lk(g_mutex);
    if (!g_frame_declared.empty() || !g_frame_removed.empty()) return true;
    // 差集：g_live 中本帧未声明的 → 需删除
    for (auto& kv : g_live) if (!g_frame_declared.count(kv.first)) return true;
    return false;
}

bool commit_frame(uint64_t render_seq, const std::string& line_diff, bool graphic_dirty) {
    // R13 / R11 §7：装了结构化绘制面时 commit 五步整体迁到结构化主线，
    // 不再拼 ANSI 字节；未装配才回落 R4 字节路径。
    if (r13::structured_default()) {
        vapor_commit_structured(render_seq, line_diff.c_str(), graphic_dirty ? 1 : 0);
        return graphic_dirty;
    }
    vapor_caps_t c;
    std::map<uint64_t, Intent> declared;
    std::set<uint64_t> removed;
    std::map<uint64_t, Intent> live;
    bool sync = false;
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        if (!g_caps_on) {                     // 未装 caps → 默认路径零变化
            g_frame_declared.clear(); g_frame_removed.clear();
            return false;
        }
        c = g_caps; declared = g_frame_declared; removed = g_frame_removed;
        live = g_live; sync = g_frame_sync;
    }
    // 三集合结算：新增 / 需重放 / 需删除
    std::vector<Intent> deletes;
    for (auto& kv : live)
        if (!declared.count(kv.first) || removed.count(kv.first)) deletes.push_back(kv.second);
    std::vector<Intent> places;
    for (auto& kv : declared) {
        if (!live.count(kv.first)) places.push_back(kv.second);        // 新增
        else if (kv.second.epoch != g_epoch || c.backend == VAPOR_GB_ITERM2)
            places.push_back(kv.second);                                // 需重放 / 全删全放
    }
    // iTerm2：注册表退化为「每帧全删全放」
    if (c.backend == VAPOR_GB_ITERM2) { deletes = {}; places.clear(); for (auto& kv : declared) places.push_back(kv.second); }
    std::sort(places.begin(), places.end(), [](const Intent& a, const Intent& b) {
        if (a.row != b.row) return a.row < b.row;
        return a.z != b.z ? a.z < b.z : a.id < b.id;
    });
    std::sort(deletes.begin(), deletes.end(), [](const Intent& a, const Intent& b) { return a.id < b.id; });

    // R7：只等 deadline 内已完成的结果，不 join 全池；超时项按 attention defer
    parallel::collect(0);
    io_stats().parallel_deferred += parallel::last_deferred();
    io_stats().parallel_stale += parallel::last_stale();
    // commit 一次性按此顺序发；任何路径都必须发 sync l 释放冻结帧
    std::string out;
    uint64_t place_budget = parallel::configured() ? parallel::place_budget() : 0;
    uint64_t place_bytes = 0;   // R8：只算第 4 步的「定位 + 编码产物」，不算 sync/delete/行 diff
    if (sync) out += "\033[?2026h";                        // 1. 开启同步输出
    for (auto& d : deletes) out += encode_delete(d, c);    // 2. delete 先于行 diff
    out += line_diff;                                      // 3. merge_window 产物，原样
    for (auto& p : places) {
        // R6 能力注意力：昂贵 place 只绑「被注意」的组件；defer 的保留 id 下帧重放
        if (!attention::place_allowed(p.tag)) {
            replay_placement(p.id);
            continue;
        }
        // R7 4. place 后于行 diff：优先用池中已完成的结构化编码产物
        // 未配置并行时完全回落 R4 原路径（默认关闭，旧行为零变化）
        std::string enc;
        if (parallel::configured()) {
            bool stale = false;
            bool pooled = parallel::take_encode(p.id, enc, stale);
            if (stale) {                   // 代际过期：直接丢弃，不进 commit/frames/replay
                err("commit: stale encode result dropped for id=" + std::to_string(p.id));
                continue;
            }
            if (!pooled) {
                // 超时未完成 → defer（下帧仍可用），不阻塞帧
                replay_placement(p.id);
                continue;
            }
            ++io_stats().parallel_pooled_places;   // R7：本帧用了池中已完成结果
        } else {
            enc = encode_place(p, c);              // R4 串行编码，原样
        }
        if (enc.empty() && c.backend != VAPOR_GB_HALFBLOCK && c.backend != VAPOR_GB_NONE) {
            err("commit: encoder failed for id=" + std::to_string(p.id) + ", fallback halfblock");
            if (parallel::configured()) continue;
        }
        std::string loc = "\033[" + std::to_string(p.row) + ";" + std::to_string(p.col) + "H";
        // R8：budget_bytes 真正逐条截断本帧 place 序列，超预算的 defer 到下帧
        if (place_budget && place_bytes + loc.size() + enc.size() > place_budget) {
            parallel::note_budget_defer();
            ++io_stats().parallel_budget_deferred;
            replay_placement(p.id);
            continue;
        }
        place_bytes += loc.size() + enc.size();
        out += loc;
        out += enc;
    }
    if (sync) out += "\033[?2026l";                        // 5. 释放冻结帧

    // 结算注册表与 epoch 快照
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        for (auto& d : deletes) {
            if (d.delete_cb && d.user) d.delete_cb(d.user);
            g_live.erase(d.id);
        }
        for (auto& kv : declared) g_live[kv.first] = kv.second;
        if (g_live.empty()) g_epoch_intents[g_epoch] = {};
        else {
            std::vector<Intent> snap;
            for (auto& kv : g_live) snap.push_back(kv.second);
            g_epoch_intents[g_epoch] = std::move(snap);
        }
        while (g_epoch_intents.size() > kMaxEpochs) {
            auto oldest = g_epoch_intents.begin();
            // 快照淘汰时触发对应 delete（按 id，仅淘汰帧独有者）
            std::set<uint64_t> still;
            for (auto& e : g_epoch_intents) if (e.first != oldest->first)
                for (auto& i : e.second) still.insert(i.id);
            for (auto& i : oldest->second) if (!still.count(i.id)) {
                auto it = g_live.find(i.id);
                if (it != g_live.end()) {
                    if (it->second.delete_cb && it->second.user) it->second.delete_cb(it->second.user);
                    g_live.erase(it);
                }
            }
            g_epoch_intents.erase(oldest);
        }
        g_frame_epochs.push_back(g_epoch);
        while (g_frame_epochs.size() > kMaxEpochs) g_frame_epochs.pop_front();
        g_frame_declared.clear(); g_frame_removed.clear();
        g_last_commit_diag = "seq=" + std::to_string(render_seq) +
            " epoch=" + std::to_string(g_epoch) +
            " added=" + std::to_string(places.size()) +
            " deleted=" + std::to_string(deletes.size()) +
            " dirty=" + (graphic_dirty ? "1" : "0") + " sync=" + (sync ? "1" : "0");
    }
    if (!out.empty()) tty_out(out);       // 新增出口；tty_out 既有 7 个调用点一个都不动
    return !out.empty();
}
std::string last_commit_diag() {
    std::lock_guard<std::mutex> lk(g_mutex); return g_last_commit_diag;
}

// ---- 生命周期结算 ----------------------------------------------------------
uint64_t intent_checkpoint() { std::lock_guard<std::mutex> lk(g_mutex); return g_next_intent_id; }
void intent_rollback(uint64_t begin) { (void)begin; rollback_owner(begin, UINT64_MAX); }
void rollback_owner(uint64_t begin, uint64_t end) {
    std::vector<Intent> ds;
    vapor_caps_t c;
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        c = g_caps;
        for (auto it = g_live.begin(); it != g_live.end();)
            if (it->second.owner_begin >= begin && it->second.owner_begin < end) {
                ds.push_back(it->second); it = g_live.erase(it);
            } else ++it;
        for (auto it = g_frame_declared.begin(); it != g_frame_declared.end();)
            if (it->second.owner_begin >= begin && it->second.owner_begin < end) it = g_frame_declared.erase(it);
            else ++it;
        for (auto& e : g_epoch_intents)
            e.second.erase(std::remove_if(e.second.begin(), e.second.end(),
                [&](const Intent& i){ return i.owner_begin >= begin && i.owner_begin < end; }), e.second.end());
    }
    std::string out;
    for (auto& d : ds) {
        out += encode_delete(d, c);
        if (d.delete_cb && d.user) d.delete_cb(d.user);
    }
    if (!out.empty()) tty_out(out);       // fini / unload 之前发 delete
}
void rollback_tag(const std::string& tag) {
    std::vector<Intent> ds;
    vapor_caps_t c;
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        c = g_caps;
        for (auto it = g_live.begin(); it != g_live.end();)
            if (it->second.tag == tag) { ds.push_back(it->second); it = g_live.erase(it); }
            else ++it;
    }
    std::string out;
    for (auto& d : ds) { out += encode_delete(d, c); if (d.delete_cb && d.user) d.delete_cb(d.user); }
    if (!out.empty()) tty_out(out);
}
void rollback_app() {
    // app_free：按 app 存活期结算，保留插件来源（由 plugin_unload 精确回滚）
    std::lock_guard<std::mutex> lk(g_mutex);
    g_frame_declared.clear(); g_frame_removed.clear();
}
void dispose_all() {
    std::vector<Intent> ds;
    vapor_caps_t c;
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        c = g_caps;
        for (auto& kv : g_live) ds.push_back(kv.second);
        g_live.clear(); g_frame_declared.clear(); g_frame_removed.clear();
        g_epoch_intents.clear(); g_pending_input.clear(); g_frame_epochs.clear();
    }
    std::string out;
    for (auto& d : ds) { out += encode_delete(d, c); if (d.delete_cb && d.user) d.delete_cb(d.user); }
    if (!out.empty()) tty_out(out);
}
size_t live_count() { std::lock_guard<std::mutex> lk(g_mutex); return g_live.size(); }
Value intents_json(uint64_t epoch) {
    std::vector<Intent> v;
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        if (epoch) { auto it = g_epoch_intents.find(epoch); if (it != g_epoch_intents.end()) v = it->second; }
        else for (auto& kv : g_live) v.push_back(kv.second);
    }
    VList l;
    for (auto& i : v) l.push_back(Value::dict({
        {"id", Value((long long)i.id)}, {"z", Value((long long)i.z)},
        {"row", Value((long long)i.row)}, {"col", Value((long long)i.col)},
        {"w", Value((long long)i.w)}, {"h", Value((long long)i.h)},
        {"source", Value(i.source)}, {"tag", Value(i.tag)},
        {"epoch", Value((long long)i.epoch)},
        {"owner", Value((long long)i.owner_begin)}}));
    return Value::list(std::move(l));
}

uint64_t epoch_for_frame(size_t index) {
    std::lock_guard<std::mutex> lk(g_mutex);
    return index < g_frame_epochs.size() ? g_frame_epochs[index] : 0;
}

// replay：按该帧 epoch 从注册表取存活 intent 集合，重放 place（绝不反解字节）
void replay_epoch(uint64_t epoch) {
    std::vector<Intent> v;
    vapor_caps_t c;
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        if (!g_caps_on) return;
        c = g_caps;
        auto it = g_epoch_intents.find(epoch);
        if (it != g_epoch_intents.end()) v = it->second;
    }
    std::sort(v.begin(), v.end(), [](const Intent& a, const Intent& b){ return a.row < b.row; });
    std::string out;
    for (auto& i : v) {
        out += "\033[" + std::to_string(i.row) + ";" + std::to_string(i.col) + "H";
        out += encode_place(i, c);
    }
    if (!out.empty()) tty_out(out);
}

}  // namespace graphic
}  // namespace vapor
