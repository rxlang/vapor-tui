// -*- coding: utf-8 -*-
// Vapor C++ — attention_ext.hpp
// R6（组件注意力机制）的 C++ 内部集成点。
// 公共稳定接口全部在 expr_abi.h（纯 C）；本头文件仅引擎各模块接入用。
#pragma once
#include "vapor/expr_abi.h"
#include "vapor/value.hpp"
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace vapor {
struct App;

namespace attention {

uint32_t caps_bits();                 // R6 能力位
void fill_r6(vapor_abi_t& a);         // 填函数表 R6 追加字段

// ---- 安装 / 生命周期 ----
bool installed();
void install(const vapor_attention_t& a);
void clear();
uint64_t epoch();
void rollback_owner(uint64_t begin, uint64_t end);
void rollback_tag(const std::string& tag);
void rollback_app();
void dispose_all();                   // io_clear 时清注意力面

// ---- 焦点注意力（缺的那一刀：可读的 focus owner） ----
std::string focus_owner();
void set_focus(const std::string& key);
void note_focus(const std::string& key);   // hit() / dispatch_key() 命中时调用
void note_key(const std::string& name);
void note_change(const std::string& dep);  // state 变更名 → 计算注意力 deps
void note_dirty_rows(const std::vector<int32_t>& rows);  // patch_spans 等价的行号（零副作用注入）
// R14：动画时间轴只把活动组件塞进脏集合；页面栈白名单让非当前页降权/SKIP
void note_anim_tags(const std::vector<std::string>& tags);
void set_page_scope(const std::string& page, const std::vector<std::string>& tags, int32_t mode);
void clear_page_scope();

// ---- 视口注意力 ----
void viewport(int32_t& top, int32_t& h);
void set_viewport(int32_t top, int32_t h);
void watch(const std::string& key, const std::string& deps_csv, int32_t row, int32_t h);

// ---- 本帧裁决 ----
// 挂 App::do_render 的 render_seq：effect 依赖 + 视口可见区间 + 焦点 + 脏行号
void settle(uint64_t render_seq, App* app);
Value decisions_json();
Value stats_json();
void stats(vapor_attention_stats_t* out);

// ---- 四路真实拦截 ----
bool place_allowed(const std::string& tag);       // 能力注意力：图形 place 绑被注意组件
bool probe_allowed();                            // 昂贵探测绑被注意组件
bool recompute_allowed(const std::string& key);   // 计算注意力：effect 不再平权
std::vector<size_t> effect_order(size_t n, const std::vector<std::string>& keys);
int32_t decision_of(const std::string& key);
int32_t weight_of(const std::string& key);

}  // namespace attention
}  // namespace vapor
