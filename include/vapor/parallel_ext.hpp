// -*- coding: utf-8 -*-
// Vapor C++ — parallel_ext.hpp
// R7（固定 worker pool：并行昂贵纯计算）的 C++ 内部集成点。
// 公共稳定接口全部在 expr_abi.h（纯 C）；本头文件仅引擎各模块接入用。
#pragma once
#include "vapor/expr_abi.h"
#include "vapor/value.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace vapor {
struct App;

namespace parallel {

uint32_t caps_bits();                 // R7 两个 + R8 一个 + R9 三个能力位
void fill_r7(vapor_abi_t& a);         // 填函数表 R7 + R8 + R9 追加字段

// ---- 安装 / 生命周期 ----
bool configured();
void install(const vapor_parallel_t& p);
void clear();                         // drain 全池后关能力
uint64_t epoch();
void epoch_bump();                    // resize / 换宿主 / tmux / probe_epoch 递增
void drain_all();                     // io_clear / app_free 兜底
void drain_owner(uint64_t begin, uint64_t end);   // plugin_unload 在 fini 之前
void stats(vapor_task_stats_t* out);
Value stats_json();
Value trace_json();

// ---- 工作线程身份（红线 2 的守卫） ----
bool is_worker_thread();
void note_write_touch();              // io.write 侧调用：若来worker线程即记违规
uint64_t worker_write_touches();
// ---- R9：写状态 API 主线程重放队列 -------------------------------------
enum ReplayApi {
    RP_NONE = 0, RP_APP_SET = 1, RP_APP_DISPATCH = 2,
    RP_APP_DISPATCH_KEY = 3, RP_APP_ON_KEY = 4,
    RP_APP_RENDER = 5, RP_APP_MOUNT = 6, RP_COMPONENT_REGISTER = 7
};
struct ReplayEntry {
    int32_t  api = RP_NONE;
    uintptr_t app_token = 0;       // 只记 opaque 句柄值，worker 绝不 deref
    std::string a, b, c;           // 序列化参数，不持 Value / 句柄引用
};
void note_state_write(const char* api, const ReplayEntry& e);
uint64_t state_write_touches();
void drain_replay();                 // 主线程：frame_tick / app_render 入口调用
uint64_t replay_applied();
uint64_t replay_dropped();

// ---- 帧内时序 ----
// 由 intent 集合 + 属性选择器 + 表达式节点生成任务图 → 按 lane/cost/budget 提交 pool
void frame_submit(uint64_t render_seq, App* app);
// commit 只等 deadline 内已完成结果，不 join 全池；超时项按 attention defer
void collect(uint32_t deadline_ms);
// 取某个图形 intent 的已完成编码结果；返回 false = defer（下帧仍可用）
bool take_encode(uint64_t intent_id, std::string& bytes, bool& stale);
// frame_tick 里捞回 defer 项（已完成但上帧超时的结果）
void reap_deferred();
// 本帧超时/丢弃原因写 debug_trace 用的 deferred/stale 计数
int32_t last_deferred();
int32_t last_stale();

// ---- C ABI 内部入口（供 parallel_abi.cpp 复用） ----
vapor_status_t submit(const vapor_task_desc_t* d, uint64_t* out_id);
vapor_status_t cancel(uint64_t id);
vapor_status_t wait_deadline(double now, uint32_t timeout_ms);
vapor_status_t take(uint64_t id, vapor_task_result_t* out, char* bytes,
                    size_t cap, size_t* needed);
std::string results_json();
std::string trace_dump();
void set_budget(uint64_t bytes, uint32_t deadline_ms);
// ---- R8 边界补齐 ----
uint64_t place_budget();              // g_cfg.budget_bytes（0 = 不限）
void note_budget_defer();             // 第 4 步因预算截断而 defer
uint64_t budget_deferred();
void note_host_call();                // HOST_CALL 真接入计数
uint64_t host_calls();
uint64_t epoch_bumps();
uint64_t current_epoch();
// ---- R9：真实耗时剖析（EMA 替代字节启发式） ----
int32_t cost_from_profile(int32_t kind, int32_t hint);   // hint<=0 时用 EMA 折算
void cost_observe_record(int32_t kind, double us);       // execute 完成时自动喂样本
Value cost_profile_json();
void cost_observe_manual(int32_t kind, double us);
// ---- R9：effect 归属反查 ----
void effect_owner_bind(const std::string& key, const std::string& tag);
std::string effect_owner_of(const std::string& key);
Value effect_trace_json();
void effect_trace_record(const std::string& key, const std::string& tag,
                         int32_t weight, int32_t decision);
// ---- R9：组件回调绑定输入格式 ----
// 输入快照格式：VAPOR9/RENDER + tag + ctx_json（不改 vapor_task_desc_t）

}  // namespace parallel
}  // namespace vapor

/* ---- app_abi.cpp 提供给 parallel.cpp 的内部集成点（主线程侧） ---- */
namespace vapor {
namespace appabi {
bool app_alive(void* token);                       // vapor_app_t* 存活检查，不 deref
vapor_status_t replay_apply(const parallel::ReplayEntry& e);   // 主线程重放
struct CompSnapshot {
    vapor_component_render_fn render = nullptr;
    std::shared_ptr<void> owner;
    uint64_t owner_begin = 0, owner_end = 0;
    int32_t cost_hint = 0;
};
CompSnapshot component_snapshot(const std::string& tag);  // 取表快照再解锁
std::vector<std::string> abi_component_names();          // 主线程生成任务图用
}  // namespace appabi
}  // namespace vapor
