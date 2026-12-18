// -*- coding: utf-8 -*-
// Vapor C++ — graphic_ext.hpp
// R4（图形意图旁路 + 帧边界 + 能力探测）的 C++ 内部集成点。
// 公共稳定接口全部在 expr_abi.h（纯 C）；本头文件仅引擎各模块接入用。
#pragma once
#include "vapor/expr_abi.h"
#include "vapor/value.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace vapor {
namespace graphic {

// ---- 出口层能力单例（宿主/出口层写，组件只读） ------------------------------
bool caps_installed();
const vapor_caps_t& caps();
Value caps_value();                  // dict，供 R3 provide inject
uint64_t probe_epoch();
uint32_t caps_bits();                // R4 能力位
void fill_r4(vapor_abi_t& a);        // 填函数表 R4 追加字段
void install_caps(const vapor_caps_t& c);   // 写单例 + provide inject
void clear_caps();
void set_caps_direct(const vapor_caps_t& c); // 仅供 R4 C 导出内部使用
void set_caps_off();
void tag_current_intent(uint64_t id, const std::string& tag);

// 探测状态机：查询批次 → DA1 屏障 → 短超时；残留字节归还输入队列
void run_probe(vapor_caps_t* out_or_null);
// 供 TTY::read_key 优先取回探测残留（返回 true 表示已消费一个字节序列）
bool take_pending_input(std::string& out);
void push_pending_input(const std::string& bytes);
// resize 重取 cell 像素尺寸
void on_resize();

// ---- intent / epoch 注册表 -------------------------------------------------
struct Intent {
    uint64_t id = 0;
    int32_t  z = 0;
    int32_t  row = 1, col = 1, w = 1, h = 1;
    std::string source;
    int32_t  source_kind = 0, format = 0;
    uint64_t owner_begin = 0, owner_end = 0;
    uint64_t epoch = 0;
    std::string encode_hint;
    std::string tag;                 // 组件 tag（component_unregister 回滚用）
    vapor_destroy_fn_t delete_cb = nullptr;
    void* user = nullptr;
};

// 当前帧收集（由 ctx_graphic_place / delete / <Image> / Op::Graphic 调用）
void place(const vapor_graphic_intent_t& it);
void place_intent(const Intent& it);
void remove(uint64_t id);
uint64_t key_id(const std::string& key);   // For 用项 key 生成稳定 id
void replay_placement(uint64_t id);        // Reuse / Cond 切回：重放不新建 id

// 帧边界：挂 App::do_render 的 render_seq
void begin_frame(uint64_t render_seq);
// 返回是否真的发了序列（caps 未装时恒 false，默认路径零变化）
bool commit_frame(uint64_t render_seq, const std::string& line_diff,
                  bool graphic_dirty);
bool frame_has_pending(uint64_t render_seq);
std::string last_commit_diag();
Value caps_debug_view();           // app_json 三视图的扩列内容

// 生命周期结算（按 owner 区间）
uint64_t intent_checkpoint();
void intent_rollback(uint64_t begin);
void rollback_owner(uint64_t begin, uint64_t end);
void rollback_tag(const std::string& tag);
void rollback_app();
void dispose_all();                // io_clear 时清注册表
size_t live_count();
Value intents_json(uint64_t epoch = 0);   // 诊断/回放
void replay_epoch(uint64_t epoch);         // replay：按 epoch 取存活集合重放 place
uint64_t epoch_for_frame(size_t index);    // frame index → epoch（与 App::frames 对齐）

// halfblock 默认后端：产 ▀ + 24 位 fg/bg 的渲染行（引擎内，无编码器）
std::vector<std::string> halfblock_lines(const std::string& source,
                                         int w, int h, int width);

// 编码器（出口层；引擎不知道协议存在，失败返回空串触发回落）
std::string encode_place(const Intent& it, const vapor_caps_t& c);
/* R7：工作线程用的纯编码入口 —— 不写全局 last_error / 不碰注册表，错误回传 error */
std::string encode_place_quiet(const Intent& it, const vapor_caps_t& c,
                               std::string* error);
/* R7：本帧 declared intent 快照（主线程调用，供任务图打包不可变输入） */
std::vector<Intent> declared_snapshot();
std::string encode_delete(const Intent& it, const vapor_caps_t& c);
std::string tmux_envelope(const std::string& payload, const vapor_caps_t& c);

}  // namespace graphic
}  // namespace vapor
