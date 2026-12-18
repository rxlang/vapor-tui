// -*- coding: utf-8 -*-
// R7 核心：固定大小 worker pool。
// 总决断：并行的是「产出副作用之前的昂贵纯计算」，不是渲染本身。
// exec_ops 产行 / join_lines / merge_window / tty_out / commit 五步永远单线程串行；
// 工作线程只产结构化产物，绝不碰 pty。
#include "vapor/parallel_ext.hpp"
#include "vapor/app.hpp"
#include "vapor/attention_ext.hpp"
#include "vapor/attr_ext.hpp"
#include "vapor/expr.hpp"
#include "vapor/graphic_ext.hpp"
#include "vapor/host_ext.hpp"
#include "vapor/json_ir.hpp"
#include "vapor/util.hpp"
#include "vapor/app_ext.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>
#include <vector>

namespace vapor {
namespace parallel {
namespace {

struct Result {
    vapor_task_result_t meta{};
    std::string bytes;
};

struct Task {
    uint64_t id = 0;
    vapor_task_desc_t d{};
    std::string input;             // 不可变输入快照（入队时深拷贝）
    std::string key;
    void* user = nullptr;          // 只读回调借用；由 keepalive 保活
    std::shared_ptr<void> keepalive;
    vapor_component_render_fn plugin_render = nullptr;
    enum St { QUEUED, RUNNING, DONE, CANCELLED } st = QUEUED;
    Result res;
    double enqueued_us = 0;
    uint64_t owner_begin = 0, owner_end = 0;
};

std::mutex g_mu;
std::condition_variable g_cv;       // 队列有活
std::condition_variable g_done_cv;  // 有结果完成（collect 只等 deadline）
std::vector<std::thread> g_workers;
std::vector<std::shared_ptr<Task>> g_queue;
std::map<uint64_t, std::shared_ptr<Task>> g_tasks;
bool g_configured = false, g_stop = false;
vapor_parallel_t g_cfg{};
uint64_t g_next_id = 1, g_epoch = 1;
vapor_task_stats_t g_stats{};
std::vector<std::string> g_trace;
std::vector<uint64_t> g_deferred;
std::atomic<uint64_t> g_worker_write_touches{0};
std::atomic<uint64_t> g_state_write_touches{0};   // R8：写状态 API 在工作线程被明确拒绝
std::atomic<uint64_t> g_budget_deferred{0};       // R8：budget_bytes 截断 place
std::atomic<uint64_t> g_host_calls{0};            // R8：HOST_CALL 真接入
std::atomic<uint64_t> g_epoch_bumps{0};           // R8：epoch 同步递增次数
/* ---- R9 全局状态 ---- */
std::vector<ReplayEntry> g_replay;                // 工作线程只入队，主线程 drain
std::atomic<uint64_t> g_replay_applied{0}, g_replay_dropped{0};
std::map<int32_t, double> g_cost_ema;             // kind → 实测 us 的 EMA
std::map<int32_t, uint64_t> g_cost_samples;
std::map<std::string, std::string> g_effect_owner;  // effect key → 组件 tag
VList g_effect_trace;
thread_local bool t_is_worker = false;
int32_t g_last_deferred = 0, g_last_stale = 0;

double now_us() {
    return (double)std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
void sn(char* dst, size_t cap, const std::string& s) {
    if (!dst || !cap) return;
    size_t n = std::min(cap - 1, s.size());
    if (n) std::memcpy(dst, s.data(), n);
    dst[n] = '\0';
}
// 已持有 g_mu 时用 locked 版本；std::mutex 非递归，持锁再调 trace() 会自锁
void trace_locked(const std::string& s) {
    g_trace.push_back(s);
    if (g_trace.size() > 200) g_trace.erase(g_trace.begin());
}
void trace(const std::string& s) {
    std::lock_guard<std::mutex> lk(g_mu);
    trace_locked(s);
}

// ---- 纯执行：工作线程只产结构化产物，绝不碰 State/App/TTY/io.write --------
// 输入格式（图形编码）：
//   VAPOR7/1\n
//   id row col w h z format source_kind backend cell_px_w cell_px_h sixel_regs sixel_geom tmux max_bitmap_bytes\n
//   source_len\n<source bytes>\n<encode_hint>\n
std::string unpack_and_encode(const std::string& in, std::string* error) {
    std::istringstream is(in);
    std::string magic;
    std::getline(is, magic);
    if (magic != "VAPOR7/1") { *error = "bad task snapshot magic"; return ""; }
    std::string line;
    std::getline(is, line);
    long long v[15] = {0};
    { std::istringstream hs(line);
      for (int i = 0; i < 15 && (hs >> v[i]); ++i) {} }
    graphic::Intent it;
    vapor_caps_t c{};
    it.id = (uint64_t)v[0]; it.row = (int32_t)v[1]; it.col = (int32_t)v[2];
    it.w = (int32_t)v[3]; it.h = (int32_t)v[4]; it.z = (int32_t)v[5];
    it.format = (int32_t)v[6]; it.source_kind = (int32_t)v[7];
    c.backend = (int)v[8]; c.cell_px_w = (int)v[9]; c.cell_px_h = (int)v[10];
    c.sixel_regs = (int)v[11]; c.sixel_geom = (int)v[12];
    c.tmux_passthrough = (uint8_t)v[13]; c.max_bitmap_bytes = (uint64_t)v[14];
    size_t n = 0;
    is >> n;
    is.get();                            // 吃掉 \n
    std::string src(n, '\0');
    if (n) is.read(&src[0], (std::streamsize)n);
    is.get();
    std::getline(is, it.encode_hint);
    it.source = std::move(src);
    c.struct_size = sizeof(c); c.abi_version = VAPOR_ABI_VERSION;
    return graphic::encode_place_quiet(it, c, error);
}

// 通用纯计算：吃冻结的 Ctx 快照 + 任务描述，不拿 State/App/TTY 引用
std::string pure_eval(int32_t kind, const std::string& in, std::string* error) {
    // R8：HOST_CALL / DATA 各有显式魔数格式；其余仍是「Ctx 快照 JSON + 任务描述」
    if (in.rfind("VAPOR8/HOST\n", 0) == 0) {
        std::istringstream is(in);
        std::string magic, group, method, args_json;
        std::getline(is, magic);
        std::getline(is, group);
        std::getline(is, method);
        std::getline(is, args_json);
        try {
            std::vector<Value> args;
            Value av = json_loads(args_json.empty() ? "[]" : args_json);
            if (av.k == Value::K::List) for (auto& x : av.items()) args.push_back(x);
            Value out;
            bool failed = false;
            // 只读重入：host_call 内部已「取表快照再解锁」；写状态 API 由守卫拒绝
            bool served = hostabi::host_call(group, method, args, out, failed);
            note_host_call();
            if (!served) return std::string("fallback:") + group + "." + method;
            if (failed) { *error = "host.call " + group + "." + method + " failed"; return ""; }
            return json_dumps(out);
        } catch (const std::exception& e) { *error = e.what(); return ""; }
        catch (...) { *error = "unknown C++ exception in host task"; return ""; }
    }
    if (in.rfind("VAPOR8/DATA\n", 0) == 0) {
        std::istringstream is(in);
        std::string magic, op;
        std::getline(is, magic);
        std::getline(is, op);
        std::string payload((std::istreambuf_iterator<char>(is)),
                            std::istreambuf_iterator<char>());
        try {
            if (op == "sha256") return sha256_hex(payload);
            if (op == "json_round") return json_dumps(json_loads(payload));  // json_ir 往返
            if (op == "or_verify") {
                size_t n = vapor_or_verify(payload.data(), payload.size(), nullptr, 0);
                std::string buf(n ? n : 1, '\0');
                vapor_or_verify(payload.data(), payload.size(), buf.data(), buf.size());
                return buf.c_str();
            }
            *error = "unsupported:data op=" + op;
            return "";
        } catch (const std::exception& e) { *error = e.what(); return ""; }
        catch (...) { *error = "unknown C++ exception in data task"; return ""; }
    }
    std::istringstream is(in);
    std::string ctx_json, spec;
    std::getline(is, ctx_json);
    std::getline(is, spec);
    try {
        Value cv = json_loads(ctx_json);
        Ctx ctx;
        if (cv.k == Value::K::Dict) for (auto& kv : cv.fields()) ctx[kv.first] = kv.second;
        switch (kind) {
            case VAPOR_TASK_EXPR_EVAL: {
                Value v = eval(spec, ctx);
                return json_dumps(v);
            }
            case VAPOR_TASK_SELECTOR: {
                vapor_attr_bits_t bits = (vapor_attr_bits_t)std::strtoull(spec.c_str(), nullptr, 10);
                return attr::apply_bits(bits) + "|" + attr::off_bits(bits);
            }
            case VAPOR_TASK_ATTR_MASK:
                return attr::apply_bits((vapor_attr_bits_t)std::strtoull(spec.c_str(), nullptr, 10));
            case VAPOR_TASK_DATA:
                return sha256_hex(in);            // R7 旧格式兼容
            case VAPOR_TASK_CAPS_TABLE: {
                static const char* ok[] = {"kitty", "wezterm", "iterm2", "foot", "konsole"};
                for (auto* k : ok) if (spec.find(k) != std::string::npos) return std::string("allow:") + k;
                return "deny";
            }
            default:
                *error = "unsupported:task kind=" + std::to_string(kind) +
                         " (no placeholder JSON; see docs/PARALLEL_ABI.md §9)";
                return "";
        }
    } catch (const std::exception& e) {
        *error = e.what();
        return "";
    } catch (...) {
        *error = "unknown C++ exception in worker";
        return "";
    }
}

Result execute(const std::shared_ptr<Task>& t) {
    Result r;
    r.meta.struct_size = sizeof(r.meta); r.meta.abi_version = VAPOR_ABI_VERSION;
    r.meta.task_id = t->id; r.meta.epoch = t->d.epoch;
    r.meta.kind = t->d.kind; r.meta.lane = t->d.lane; r.meta.cost = t->d.cost;
    sn(r.meta.key, sizeof(r.meta.key), t->key);
    double t0 = now_us();
    std::string error;
    try {
        if (t->d.kind == VAPOR_TASK_GRAPHIC_ENCODE)
            r.bytes = unpack_and_encode(t->input, &error);
        else if (t->d.kind == VAPOR_TASK_HOST_CALL)
            r.bytes = pure_eval(t->d.kind, t->input, &error);   // R8 真接入
        else if (t->d.kind == VAPOR_TASK_PLUGIN_RENDER) {
            // R9 真绑定：VAPOR9/RENDER\n<tag>\n<ctx_json>\n
            // 组件注册表由主线程维护；worker 只取「表快照」再解锁，user 由 shared_ptr 保活。
            std::istringstream is(t->input);
            std::string magic, tag;
            std::getline(is, magic);
            std::getline(is, tag);
            if (magic != "VAPOR9/RENDER") error = "bad render snapshot magic";
            else {
                auto snap = appabi::component_snapshot(tag);
                if (!snap.render) error = "component not registered: " + tag;
                else {
                    vapor_component_ctx_s ctx{nullptr, snap.owner_begin, snap.owner_end};
                    vapor_value_t* out = nullptr;
                    int32_t st = snap.render(snap.owner.get(), &ctx, &out);
                    if (st != VAPOR_OK) error = "plugin render status " + std::to_string(st);
                    if (out) {
                        struct Rel { vapor_value_t* p; ~Rel(){ if(p) vapor_value_release(p); } } rel{out};
                        size_t n = vapor_value_stringify(out, 0, nullptr, 0);
                        std::string b(n ? n : 1, '\0');
                        vapor_value_stringify(out, 0, b.data(), b.size());
                        r.bytes = b.c_str();
                    }
                }
            }
        } else
            r.bytes = pure_eval(t->d.kind, t->input, &error);
    } catch (...) {
        error = "unknown C++ exception in worker";
    }
    r.meta.status = error.empty() ? VAPOR_OK :
                    (error.rfind("unsupported:", 0) == 0 ? VAPOR_ERR_UNSUPPORTED
                                                         : VAPOR_ERR_INTERNAL);
    sn(r.meta.error, sizeof(r.meta.error), error);
    r.meta.bytes_len = r.bytes.size();
    r.meta.us_used = now_us() - t0;
    cost_observe_record(t->d.kind, r.meta.us_used);   // R9：真实耗时喂 EMA
    return r;
}

// lane 决定饥饿顺序：高 lane 空了才给低 lane 放槽；lane 内按 cost 降序
size_t pick_locked() {
    if (g_queue.empty()) return (size_t)-1;
    int best_lane = -1;
    for (auto& t : g_queue) if (t->d.lane > best_lane) best_lane = t->d.lane;
    size_t best = (size_t)-1;
    int best_cost = -1;
    for (size_t i = 0; i < g_queue.size(); ++i) {
        if (g_queue[i]->d.lane != best_lane) continue;
        if (g_queue[i]->d.cost > best_cost) { best_cost = g_queue[i]->d.cost; best = i; }
    }
    return best;
}

void worker_loop() {
    t_is_worker = true;
    for (;;) {
        std::shared_ptr<Task> t;
        {
            std::unique_lock<std::mutex> lk(g_mu);
            g_cv.wait(lk, [] { return g_stop || !g_queue.empty(); });
            if (g_stop && g_queue.empty()) break;
            size_t k = pick_locked();
            if (k == (size_t)-1) { if (g_stop) break; continue; }
            t = g_queue[k];
            g_queue.erase(g_queue.begin() + (long)k);
            // 低 weight 的高 cost 任务一律 defer，不许占满池子
            if ((g_cfg.flags & VAPOR_PARALLEL_FLAG_BIND_COST) &&
                t->d.lane < VAPOR_LANE_VISIBLE && t->d.cost > 4096) {
                t->st = Task::CANCELLED;
                t->res.meta.deferred = 1;
                sn(t->res.meta.error, sizeof(t->res.meta.error), "bind_cost: offscreen high cost deferred");
                g_deferred.push_back(t->id);
                ++g_stats.deferred;
                trace_locked("defer id=" + std::to_string(t->id) + " bind_cost offscreen-high-cost");
                g_done_cv.notify_all();
                continue;
            }
            t->st = Task::RUNNING;
            ++g_stats.running;
            switch (t->d.lane) {
                case VAPOR_LANE_FOCUS:     ++g_stats.lane_focus; break;
                case VAPOR_LANE_VISIBLE:   ++g_stats.lane_visible; break;
                default:                   ++g_stats.lane_offscreen; break;
            }
        }
        Result r = execute(t);          // 纯计算，绝不碰 pty
        {
            std::lock_guard<std::mutex> lk(g_mu);
            --g_stats.running;
            if (t->st != Task::CANCELLED) {          /* 运行中取消：结果不进 commit */
                t->res = std::move(r);
                t->st = Task::DONE;
                ++g_stats.done;
                g_stats.bytes_produced += t->res.bytes.size();
            }
            g_done_cv.notify_all();
        }
    }
    t_is_worker = false;
}

void stop_pool() {
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_stop = true;
        g_queue.clear();      // 退出时不再派活
    }
    g_cv.notify_all();
    for (auto& w : g_workers) if (w.joinable()) w.join();
    g_workers.clear();
}

}  // namespace

// 静态析构兜底：未显式 parallel_clear 时不留 joinable 线程
struct PoolGuard {
    ~PoolGuard() { stop_pool(); }
};
PoolGuard g_pool_guard;

uint32_t caps_bits() {
    return VAPOR_ABI_CAP_PARALLEL | VAPOR_ABI_CAP_TASK | VAPOR_ABI_CAP_REPLAY |
           VAPOR_ABI_CAP_REPLAY_QUEUE | VAPOR_ABI_CAP_COST_PROFILE |
           VAPOR_ABI_CAP_EFFECT_OWNER;
}

bool configured() { std::lock_guard<std::mutex> lk(g_mu); return g_configured; }
bool is_worker_thread() { return t_is_worker; }
void note_write_touch() {
    if (t_is_worker) {
        g_worker_write_touches.fetch_add(1);
        trace("VIOLATION: worker thread touched io.write");
    }
}
uint64_t worker_write_touches() { return g_worker_write_touches.load(); }
void note_state_write(const char* api, const ReplayEntry& e) {
    if (!t_is_worker) return;
    g_state_write_touches.fetch_add(1);
    bool queueable = (e.api == RP_APP_SET || e.api == RP_APP_DISPATCH ||
                      e.api == RP_APP_DISPATCH_KEY || e.api == RP_APP_ON_KEY);
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (queueable) g_replay.push_back(e);
    }
    trace("state_write_defer api=" + std::string(api ? api : "?") +
          (queueable ? " (queued for main-thread replay)"
                     : " (frame/component API: rejected, not replayable)"));
}
uint64_t state_write_touches() { return g_state_write_touches.load(); }

// 主线程重放：只认存活的 opaque app token，参数全是不可变字符串
void drain_replay() {
    if (t_is_worker) return;              // 红线：重放只在主线程
    std::vector<ReplayEntry> batch;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        batch.swap(g_replay);
    }
    for (auto& e : batch) {
        if (!appabi::app_alive((void*)e.app_token)) {
            g_replay_dropped.fetch_add(1);
            trace("replay_drop app_token expired api=" + std::to_string(e.api));
            continue;
        }
        vapor_status_t st = appabi::replay_apply(e);
        if (st == VAPOR_OK) {
            g_replay_applied.fetch_add(1);
            trace("replay_apply api=" + std::to_string(e.api) + " ok");
        } else {
            g_replay_dropped.fetch_add(1);
            trace("replay_drop status=" + std::to_string(st) +
                  " api=" + std::to_string(e.api));
        }
    }
}
uint64_t replay_applied() { return g_replay_applied.load(); }
uint64_t replay_dropped() { return g_replay_dropped.load(); }

// ---- cost 真实耗时剖析：EMA 替代字节启发式 -------------------------------
void cost_observe_record(int32_t kind, double us) {
    std::lock_guard<std::mutex> lk(g_mu);
    auto& ema = g_cost_ema[kind];
    ema = ema <= 0 ? us : ema * 0.7 + us * 0.3;   // EMA，平滑突发
    ++g_cost_samples[kind];
}
void cost_observe_manual(int32_t kind, double us) { cost_observe_record(kind, us); }
int32_t cost_from_profile(int32_t kind, int32_t hint) {
    if (hint > 0) return hint;                     // 显式 cost / cost_hint 优先
    std::lock_guard<std::mutex> lk(g_mu);
    auto it = g_cost_ema.find(kind);
    if (it == g_cost_ema.end() || it->second <= 0) return 1;
    double us = it->second;
    // 1us ≈ 1 cost 单位；上限防止离群样本霸占槽内序
    return (int32_t)std::min(1048576.0, std::max(1.0, us));
}
Value cost_profile_json() {
    std::lock_guard<std::mutex> lk(g_mu);
    VList l;
    for (auto& kv : g_cost_ema) {
        int32_t k = kv.first;
        auto sit = g_cost_samples.find(k);
        l.push_back(Value::dict({
            {"kind", Value((long long)k)},
            {"samples", Value((long long)(sit == g_cost_samples.end() ? 0 : sit->second))},
            {"ema_us", Value(kv.second)},
            {"derived_cost", Value((long long)std::min(1048576.0, std::max(1.0, kv.second)))}}));
    }
    return Value::list(std::move(l));
}
// ---- effect 归属反查 ----
void effect_owner_bind(const std::string& key, const std::string& tag) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_effect_owner[key] = tag;
}
std::string effect_owner_of(const std::string& key) {
    std::lock_guard<std::mutex> lk(g_mu);
    auto it = g_effect_owner.find(key);
    return it == g_effect_owner.end() ? std::string() : it->second;
}
void effect_trace_record(const std::string& key, const std::string& tag,
                         int32_t weight, int32_t decision) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_effect_trace.push_back(Value::dict({
        {"key", Value(key)}, {"owner", Value(tag)},
        {"weight", Value((long long)weight)}, {"decision", Value((long long)decision)}}));
    if (g_effect_trace.size() > 200) g_effect_trace.erase(g_effect_trace.begin());
}
Value effect_trace_json() {
    std::lock_guard<std::mutex> lk(g_mu);
    return Value::list(g_effect_trace);
}
uint64_t place_budget() { std::lock_guard<std::mutex> lk(g_mu); return g_cfg.budget_bytes; }
void note_budget_defer() {
    g_budget_deferred.fetch_add(1);
    trace("budget_defer: place sequence hit budget_bytes cap, id deferred to next frame");
}
uint64_t budget_deferred() { return g_budget_deferred.load(); }
void note_host_call() { g_host_calls.fetch_add(1); }
uint64_t host_calls() { return g_host_calls.load(); }
uint64_t epoch_bumps() { return g_epoch_bumps.load(); }
uint64_t current_epoch() { std::lock_guard<std::mutex> lk(g_mu); return g_epoch; }

void install(const vapor_parallel_t& p) {
    stop_pool();
    std::lock_guard<std::mutex> lk(g_mu);
    g_cfg = p;
    if (!g_cfg.max_workers) g_cfg.max_workers = (int32_t)std::min(4u, std::thread::hardware_concurrency());
    if (g_cfg.max_workers <= 0) g_cfg.max_workers = 1;
    if (!g_cfg.deadline_ms) g_cfg.deadline_ms = 100;
    if (!g_cfg.queue_capacity) g_cfg.queue_capacity = 256;
    g_configured = true;
    g_stop = false;
    ++g_epoch;
    g_epoch_bumps.fetch_add(1);
    g_cfg.epoch = g_epoch;
    g_stats = vapor_task_stats_t{};
    g_stats.struct_size = sizeof(g_stats); g_stats.abi_version = VAPOR_ABI_VERSION;
    g_stats.epoch = g_epoch;
    g_trace.clear(); g_deferred.clear(); g_tasks.clear(); g_queue.clear();
    g_next_id = 1; g_last_deferred = g_last_stale = 0;
    g_worker_write_touches.store(0);
    g_state_write_touches.store(0);
    g_budget_deferred.store(0);
    g_host_calls.store(0);
    g_replay_applied.store(0); g_replay_dropped.store(0);
    g_replay.clear();   // install 已持 g_mu
    g_stats.workers = (g_cfg.flags & VAPOR_PARALLEL_FLAG_NO_WORKERS) ? 0 : g_cfg.max_workers;
    // 固定大小 worker pool：平台层已有 pthread，不每帧起线程
    if (!(g_cfg.flags & VAPOR_PARALLEL_FLAG_NO_WORKERS))
        for (int i = 0; i < g_cfg.max_workers; ++i)
            g_workers.emplace_back(&worker_loop);
    trace_locked("parallel_install workers=" + std::to_string(g_stats.workers) +
          " deadline_ms=" + std::to_string(g_cfg.deadline_ms));
}

void clear() { drain_all(); }
void drain_all() {
    stop_pool();
    std::lock_guard<std::mutex> lk(g_mu);
    g_configured = false;
    g_queue.clear(); g_deferred.clear(); g_tasks.clear(); g_replay.clear();
    ++g_epoch;
    g_epoch_bumps.fetch_add(1);
}
uint64_t epoch() { std::lock_guard<std::mutex> lk(g_mu); return g_epoch; }
void epoch_bump() {
    std::lock_guard<std::mutex> lk(g_mu);
    ++g_epoch; g_stats.epoch = g_epoch;
    g_epoch_bumps.fetch_add(1);        // R8：可观测的代际递增次数
    trace_locked("epoch_bump -> " + std::to_string(g_epoch));
}

// 精确区间回收：plugin_unload 在 fini 之前调用
void drain_owner(uint64_t begin, uint64_t end) {
    std::unique_lock<std::mutex> lk(g_mu);
    std::vector<uint64_t> ids;
    for (auto& kv : g_tasks)
        if (kv.second->owner_begin >= begin && kv.second->owner_begin < end) ids.push_back(kv.first);
    for (uint64_t id : ids) {
        auto it = g_tasks.find(id);
        if (it == g_tasks.end()) continue;
        if (it->second->st == Task::QUEUED) {
            it->second->st = Task::CANCELLED;
            ++g_stats.cancelled;
            g_queue.erase(std::remove_if(g_queue.begin(), g_queue.end(),
                [id](const std::shared_ptr<Task>& t){ return t->id == id; }), g_queue.end());
        }
        // RUNNING 的任务不强杀：结果按 epoch 判定，晚到直接丢弃
        g_tasks.erase(it);
        ++g_stats.drained;
    }
    g_deferred.erase(std::remove_if(g_deferred.begin(), g_deferred.end(),
        [&](uint64_t id){ return std::find(ids.begin(), ids.end(), id) != ids.end(); }),
        g_deferred.end());
    lk.unlock();
    trace("task_drain owner [" + std::to_string(begin) + "," +
          std::to_string(end) + ") drained=" + std::to_string(ids.size()));
}

void set_budget(uint64_t bytes, uint32_t deadline_ms) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_cfg.budget_bytes = bytes;
    if (deadline_ms) g_cfg.deadline_ms = deadline_ms;
    g_stats.last_deadline_us = (double)g_cfg.deadline_ms * 1000.0;
    trace_locked("parallel_budget bytes=" + std::to_string(bytes) +
          " deadline_ms=" + std::to_string(g_cfg.deadline_ms));
}

void stats(vapor_task_stats_t* out) {
    std::lock_guard<std::mutex> lk(g_mu);
    // 固定写完整描述符，不依赖调用方预先初始化 struct_size；恒写 sizeof(*out)，不越界。
    vapor_task_stats_t v = g_stats;
    v.queued = (int32_t)g_queue.size();
    v.epoch = g_epoch;
    std::memcpy(out, &v, sizeof(v));
    out->struct_size = sizeof(*out);
    out->abi_version = VAPOR_ABI_VERSION;
}
Value stats_json() {
    vapor_task_stats_t st{};
    stats(&st);
    return Value::dict({
        {"workers", Value((long long)st.workers)},
        {"queued", Value((long long)st.queued)},
        {"running", Value((long long)st.running)},
        {"done", Value((long long)st.done)},
        {"deferred", Value((long long)st.deferred)},
        {"stale", Value((long long)st.stale)},
        {"cancelled", Value((long long)st.cancelled)},
        {"lane_focus", Value((long long)st.lane_focus)},
        {"lane_visible", Value((long long)st.lane_visible)},
        {"lane_offscreen", Value((long long)st.lane_offscreen)},
        {"submitted", Value((long long)st.submitted)},
        {"drained", Value((long long)st.drained)},
        {"epoch", Value((long long)st.epoch)},
        {"last_deadline_us", Value(st.last_deadline_us)},
        {"last_wait_us", Value(st.last_wait_us)},
        {"bytes_produced", Value((long long)st.bytes_produced)},
        {"worker_write_touches", Value((long long)worker_write_touches())},
        {"state_write_touches", Value((long long)state_write_touches())},
        {"budget_deferred", Value((long long)budget_deferred())},
        {"host_calls", Value((long long)host_calls())},
        {"epoch_bumps", Value((long long)epoch_bumps())},
        {"place_budget", Value((long long)place_budget())},
        {"replay_applied", Value((long long)replay_applied())},
        {"replay_dropped", Value((long long)replay_dropped())},
        {"cost_profile", cost_profile_json()},
        {"effect_trace", effect_trace_json()}});
}
Value trace_json() {
    std::lock_guard<std::mutex> lk(g_mu);
    VList l;
    for (auto& s : g_trace) l.push_back(Value(s));
    return Value::list(std::move(l));
}
std::string trace_dump() { return json_dumps(trace_json()); }
std::string results_json() {
    std::lock_guard<std::mutex> lk(g_mu);
    VList l;
    for (auto& kv : g_tasks) {
        auto& t = kv.second;
        auto& m = t->res.meta;
        l.push_back(Value::dict({
            {"task_id", Value((long long)t->id)},
            {"epoch", Value((long long)t->d.epoch)},
            {"kind", Value((long long)t->d.kind)},
            {"lane", Value((long long)t->d.lane)},
            {"cost", Value((long long)t->d.cost)},
            {"status", Value((long long)m.status)},
            {"deferred", Value((long long)m.deferred)},
            {"stale", Value((long long)m.stale)},
            {"bytes_len", Value((long long)m.bytes_len)},
            {"us_used", Value(m.us_used)},
            {"key", Value(std::string(t->key))},
            {"error", Value(std::string(m.error))},
            {"state", Value((long long)t->st)}}));
    }
    return json_dumps(Value::list(std::move(l)));
}

// ---- 任务提交 --------------------------------------------------------------
vapor_status_t submit(const vapor_task_desc_t* d, uint64_t* out_id) {
    if (!d) return VAPOR_ERR_INVALID_ARG;
    if (d->struct_size < sizeof(vapor_task_desc_t) || d->abi_version != VAPOR_ABI_VERSION)
        return VAPOR_ERR_BAD_VERSION;
    if (d->input && d->input_len == 0) return VAPOR_ERR_INVALID_ARG;
    // R9：cost 剖析自身要取 g_mu，必须在 submit 持锁之前算好，否则 std::mutex 非递归会自锁
    int32_t derived_cost = cost_from_profile(d->kind, d->cost);
    std::unique_lock<std::mutex> lk(g_mu);
    if (!g_configured) return VAPOR_ERR_UNSUPPORTED;
    if (g_queue.size() >= g_cfg.queue_capacity) return VAPOR_ERR_BUFFER_TOO_SMALL;
    auto t = std::make_shared<Task>();
    t->id = g_next_id++;
    t->d = *d;
    t->d.cost = derived_cost;                       // R9：未填 cost 时用实测 EMA
    t->key = d->key[0] ? std::string(d->key) : std::string();
    t->owner_begin = d->owner_begin; t->owner_end = d->owner_end;
    t->enqueued_us = now_us();
    if (d->input && d->input_len)
        t->input.assign((const char*)d->input, d->input_len);   // 深拷贝成不可变快照
    // 任务带 epoch：代际过期的结果直接丢弃
    if (!t->d.epoch) t->d.epoch = g_epoch;
    t->res.meta.struct_size = sizeof(t->res.meta);
    t->res.meta.abi_version = VAPOR_ABI_VERSION;
    t->res.meta.task_id = t->id; t->res.meta.epoch = t->d.epoch;
    t->res.meta.kind = d->kind; t->res.meta.lane = d->lane; t->res.meta.cost = d->cost;
    sn(t->res.meta.key, sizeof(t->res.meta.key), t->key);
    if (!(g_cfg.flags & VAPOR_PARALLEL_FLAG_NO_WORKERS)) g_queue.push_back(t);
    else { t->st = Task::QUEUED; ++g_stats.queued; }
    g_tasks[t->id] = t;
    ++g_stats.submitted;
    io_stats().parallel_submits += 1;
    if (out_id) *out_id = t->id;
    lk.unlock();
    g_cv.notify_one();
    return VAPOR_OK;
}
vapor_status_t cancel(uint64_t id) {
    std::lock_guard<std::mutex> lk(g_mu);
    auto it = g_tasks.find(id);
    if (it == g_tasks.end()) return VAPOR_ERR_NOT_FOUND;
    /* QUEUED 与 RUNNING 都可取消：worker 可能已在 cancel 前把任务取走，
       这时标 CANCELLED 并在完成时丢弃结果，避免「取消不了」的竞态。 */
    if (it->second->st != Task::QUEUED && it->second->st != Task::RUNNING)
        return VAPOR_ERR_ALREADY_EXISTS;
    it->second->st = Task::CANCELLED;
    ++g_stats.cancelled;
    g_queue.erase(std::remove_if(g_queue.begin(), g_queue.end(),
        [id](const std::shared_ptr<Task>& t){ return t->id == id; }), g_queue.end());
    return VAPOR_OK;
}

// 只等 deadline 内已完成的结果，不 join 全池；未完成的按 attention defer
void collect(uint32_t deadline_ms) {
    uint32_t ms = deadline_ms ? deadline_ms : g_cfg.deadline_ms;
    double t0 = now_us();
    int32_t deferred = 0, stale = 0;
    {
        std::unique_lock<std::mutex> lk(g_mu);
        if (!g_configured) return;
        g_done_cv.wait_for(lk, std::chrono::milliseconds(ms), [&] {
            return g_queue.empty() && g_stats.running == 0;
        });
        // 超时即放行 commit；工作线程继续跑完，结果按 epoch 判定下帧可用或丢弃
        g_deferred.clear();
        for (auto& kv : g_tasks) {
            auto& t = kv.second;
            if (t->d.epoch != g_epoch) {             // 代际失效 → 丢弃（不是 defer）
                t->res.meta.stale = 1;
                ++stale; ++g_stats.stale;
                trace_locked("epoch stale id=" + std::to_string(t->id) +
                      " task_epoch=" + std::to_string(t->d.epoch) +
                      " cur=" + std::to_string(g_epoch));
                continue;
            }
            if (t->st != Task::DONE) {
                t->res.meta.deferred = 1;
                g_deferred.push_back(t->id);
                ++deferred;
            }
        }
        g_stats.deferred += deferred;
        g_stats.last_wait_us = now_us() - t0;
        g_stats.last_deadline_us = (double)ms * 1000.0;
    }
    g_last_deferred = deferred; g_last_stale = stale;
    trace("collect deadline_ms=" + std::to_string(ms) +
          " deferred=" + std::to_string(deferred) + " stale=" + std::to_string(stale));
}

vapor_status_t wait_deadline(double now, uint32_t timeout_ms) {
    (void)now;
    collect(timeout_ms ? timeout_ms : g_cfg.deadline_ms);
    return VAPOR_OK;
}

vapor_status_t take(uint64_t id, vapor_task_result_t* out, char* bytes,
                    size_t cap, size_t* needed) {
    std::lock_guard<std::mutex> lk(g_mu);
    auto it = g_tasks.find(id);
    if (it == g_tasks.end()) return VAPOR_ERR_NOT_FOUND;
    auto& t = it->second;
    if (out) *out = t->res.meta;
    if (needed) *needed = t->res.bytes.size() + 1;
    if (bytes && cap) {
        size_t n = std::min(cap - 1, t->res.bytes.size());
        if (n) std::memcpy(bytes, t->res.bytes.data(), n);
        bytes[n] = '\0';
    }
    return VAPOR_OK;
}

// 取某个图形 intent 的已完成编码结果
bool take_encode(uint64_t intent_id, std::string& bytes, bool& stale) {
    std::lock_guard<std::mutex> lk(g_mu);
    for (auto& kv : g_tasks) {
        auto& t = kv.second;
        if (t->d.kind != VAPOR_TASK_GRAPHIC_ENCODE) continue;
        if (t->key != std::to_string(intent_id)) continue;
        if (t->d.epoch != g_epoch) { stale = true; return false; }
        if (t->st != Task::DONE || t->res.meta.status != VAPOR_OK) return false;
        bytes = t->res.bytes;
        return true;
    }
    return false;
}

// defer 与 frame_hooks 捞回：frame_tick 里把已完成但上帧超时的结果收编
void reap_deferred() {
    std::lock_guard<std::mutex> lk(g_mu);
    int n = 0;
    for (uint64_t id : g_deferred) {
        auto it = g_tasks.find(id);
        if (it == g_tasks.end()) continue;
        if (it->second->st == Task::DONE && it->second->d.epoch == g_epoch) {
            it->second->res.meta.deferred = 0;
            ++n;
        }
    }
    if (n) trace_locked("reap_deferred recovered=" + std::to_string(n));
}

int32_t last_deferred() { return g_last_deferred; }
int32_t last_stale() { return g_last_stale; }

// ---- 帧内任务图：intent 集合 + 属性选择器 + 表达式节点 --------------------
void frame_submit(uint64_t render_seq, App* app) {
    (void)render_seq; (void)app;
    std::unique_lock<std::mutex> lk(g_mu);
    if (!g_configured) return;
    uint64_t ep = g_epoch;
    uint32_t qcap = g_cfg.queue_capacity;
    lk.unlock();

    auto intents = graphic::declared_snapshot();   // 主线程取不可变副本
    vapor_caps_t c = graphic::caps();
    for (auto& it : intents) {
        // lane 由 attention.weight 决定；cost 由 source 字节数估算，定槽内序
        int32_t w = attention::weight_of(it.tag);
        int32_t lane = (it.tag == attention::focus_owner()) ? VAPOR_LANE_FOCUS :
                       (w > 0 ? VAPOR_LANE_VISIBLE : VAPOR_LANE_OFFSCREEN);
        size_t cost = it.source.size() + 64;
        std::ostringstream os;
        os << "VAPOR7/1\n"
           << it.id << ' ' << it.row << ' ' << it.col << ' ' << it.w << ' ' << it.h
           << ' ' << it.z << ' ' << it.format << ' ' << it.source_kind << ' '
           << (int)c.backend << ' ' << c.cell_px_w << ' ' << c.cell_px_h << ' '
           << c.sixel_regs << ' ' << c.sixel_geom << ' '
           << (int)c.tmux_passthrough << ' ' << c.max_bitmap_bytes << '\n'
           << it.source.size() << '\n' << it.source << '\n' << it.encode_hint << '\n';
        std::string packed = os.str();
        vapor_task_desc_t d{};
        d.struct_size = sizeof(d); d.abi_version = VAPOR_ABI_VERSION;
        d.kind = VAPOR_TASK_GRAPHIC_ENCODE;
        d.lane = lane; d.cost = (int32_t)std::min<size_t>(cost, 1u << 30);
        d.epoch = ep;
        sn(d.key, sizeof(d.key), std::to_string(it.id));
        d.input = packed.data(); d.input_len = packed.size();
        submit(&d, nullptr);
    }
    // 步骤 2：Ctx 快照 + 属性选择器 / 表达式求值入池
    // 快照在入队前由主线程一次性冻结（computed_ 惰性共享缓存写是竞态点）
    std::string ctx_json = "{}";
    if (app && app->state) ctx_json = json_dumps(Value::dict(app->state->ctx()));
    {
        std::string in = ctx_json + "\n" + "1|2\n";   // bits 数值（选择器谓词）
        vapor_task_desc_t d{};
        d.struct_size = sizeof(d); d.abi_version = VAPOR_ABI_VERSION;
        d.kind = VAPOR_TASK_SELECTOR; d.lane = VAPOR_LANE_VISIBLE;
        d.cost = (int32_t)in.size(); d.epoch = ep;
        sn(d.key, sizeof(d.key), "selector");
        d.input = in.data(); d.input_len = in.size();
        submit(&d, nullptr);
    }
    {
        std::string in = ctx_json + "\n" + "1 + 2\n";
        vapor_task_desc_t d{};
        d.struct_size = sizeof(d); d.abi_version = VAPOR_ABI_VERSION;
        d.kind = VAPOR_TASK_EXPR_EVAL; d.lane = VAPOR_LANE_FOCUS;
        d.cost = (int32_t)in.size(); d.epoch = ep;
        sn(d.key, sizeof(d.key), "eval");
        d.input = in.data(); d.input_len = in.size();
        submit(&d, nullptr);
    }
    {
        std::string in = ctx_json + "\n" + "kitty\n";
        vapor_task_desc_t d{};
        d.struct_size = sizeof(d); d.abi_version = VAPOR_ABI_VERSION;
        d.kind = VAPOR_TASK_CAPS_TABLE; d.lane = VAPOR_LANE_OFFSCREEN;
        d.cost = (int32_t)in.size(); d.epoch = ep;
        sn(d.key, sizeof(d.key), "caps_table");
        d.input = in.data(); d.input_len = in.size();
        submit(&d, nullptr);
    }
    // R9：PLUGIN_RENDER 真绑定 —— 从已注册 ABI 组件生成任务，吃组件快照 + Ctx 快照
    for (const auto& tag : appabi::abi_component_names()) {
        auto snap = appabi::component_snapshot(tag);
        std::string in = "VAPOR9/RENDER\n" + tag + "\n" + ctx_json + "\n";
        vapor_task_desc_t d{};
        d.struct_size = sizeof(d); d.abi_version = VAPOR_ABI_VERSION;
        d.kind = VAPOR_TASK_PLUGIN_RENDER;
        d.lane = (tag == attention::focus_owner()) ? VAPOR_LANE_FOCUS : VAPOR_LANE_VISIBLE;
        d.cost = cost_from_profile(VAPOR_TASK_PLUGIN_RENDER, snap.cost_hint);
        d.epoch = ep;
        sn(d.key, sizeof(d.key), tag);
        d.input = in.data(); d.input_len = in.size();
        submit(&d, nullptr);
    }
    // budget 定槽数 / deadline；队列容量是槽数上界之一
    (void)qcap;
    trace("frame_submit intents=" + std::to_string(intents.size()) + " epoch=" + std::to_string(ep));
}

}  // namespace parallel
}  // namespace vapor
