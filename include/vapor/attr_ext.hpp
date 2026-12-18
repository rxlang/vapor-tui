// -*- coding: utf-8 -*-
// Vapor C++ — attr_ext.hpp
// R5（命名属性 / 属性选择器 / 列级脏区 diff）的 C++ 内部集成点。
// 公共稳定接口全部在 expr_abi.h（纯 C）；本头文件仅引擎各模块接入用。
#pragma once
#include "vapor/expr_abi.h"
#include "vapor/value.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace vapor {
namespace attr {

uint32_t caps_bits();                // R5 能力位
void fill_r5(vapor_abi_t& a);        // 填函数表 R5 追加字段

// ---- 命名属性注册表 --------------------------------------------------------
struct AttrDef {
    std::string name, on_params, off_params, doc;
    vapor_attr_bits_t bit = 0;
    uint64_t owner_begin = 0, owner_end = 0;
};
vapor_attr_bits_t bit_of(const std::string& name);
std::string apply_bits(vapor_attr_bits_t bits);   // → SGR 开序列
std::string off_bits(vapor_attr_bits_t bits);     // → SGR 关序列
Value attrs_json();
vapor_status_t register_def(const vapor_attr_def_t* d, vapor_attr_bits_t* out_bit);
vapor_status_t unregister_name(const char* name);
size_t attr_count();
std::string name_at(size_t i);
std::string info_json(const std::string& name);

// ---- 属性 span 表 ----------------------------------------------------------
struct Span {
    int32_t row = 1, col = 1, w = 1;
    vapor_attr_bits_t bits = 0;
    std::string tag;
    uint64_t owner_begin = 0, owner_end = 0;
    uint64_t epoch = 0;
};
void place(const vapor_attr_span_t& d);
void place_span(const Span& s);
void place_live(const vapor_attr_span_t& d);
Value spans_json();
Value select_json(const vapor_attr_selector_t& sel);
void tag_current_span(uint64_t id, const std::string& tag);

// ---- 选择器 ----------------------------------------------------------------
void selector_compile(const char* spec, vapor_attr_selector_t* out);

// ---- 列级脏区 diff ---------------------------------------------------------
int32_t diff_mode();
void set_diff_mode(int32_t m);
vapor_attr_bits_t bits_of_tag(const std::string& tag);
void frame_diff_begin(uint64_t render_seq);
// 按 diff_mode 产出行级或列级字节串；commit 第 3 步原样接收
std::string frame_diff(const std::string& prev, const std::string& next);
std::string column_bytes(const std::string& prev, const std::string& next);
std::string hybrid_bytes(const std::string& prev, const std::string& next);
void stats(vapor_col_stats_t* out);

// ---- 生命周期结算（与 graphic 注册表同构） --------------------------------
uint64_t checkpoint();
void rollback_owner(uint64_t begin, uint64_t end);
void rollback_tag(const std::string& tag);
void rollback_app();
void dispose_all();
void clear_spans();
size_t span_count();

}  // namespace attr
}  // namespace vapor
