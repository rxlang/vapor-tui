// -*- coding: utf-8 -*-
// Vapor C++ — util.hpp / runtime.hpp
// 对应 parts/00_runtime.py：字节输出 / ANSI / 合并窗口 / 滚动平移 / 统计。
#pragma once
#include "vapor/value.hpp"
#include <string>
#include <vector>

namespace vapor {

inline constexpr const char* ESC = "\033";
inline constexpr const char* RESET = "\033[0m";

// ---- UTF-8 / 显示宽度 ------------------------------------------------------
std::vector<uint32_t> utf8_codepoints(const std::string& s);
int cp_width(uint32_t cp);                 // CJK=2，组合/控制=0，其余=1
int disp_width(const std::string& s);      // ANSI 不占宽
std::string clip(const std::string& s, int n);        // 按显示宽度截断
std::string pad(const std::string& s, int n);         // 右侧补空格到 n 列
std::string pad_right(const std::string& s, int n);   // 左侧补空格到 n 列
std::string repeat(const std::string& s, int n);
std::string strip_ansi(const std::string& s);        // 去 CSI / OSC
std::string fold_sgr(const std::string& data);       // 折叠冗余 SGR
std::string sgr_norm_params(const std::string& raw); // 去前导 0 / 空参数 / 重复 0
std::string normalize_sgr(const std::string& text);
std::string enc(const std::string& s);               // Python 侧 _enc：utf-8 bytes

// ---- 输出 / 统计 ----------------------------------------------------------
struct IoStats {
    long long bytes_out = 0;
    long long frames = 0;
    long long lines_saved = 0;
    long long fold_saved = 0;
    long long scroll_ops = 0;
    double frame_interval = 0;
    /* ---- R7 并行真实计数（全部有调用点，不悬空） ---- */
    long long parallel_submits = 0;
    long long parallel_deferred = 0;
    long long parallel_stale = 0;
    long long parallel_pooled_places = 0;
    long long parallel_budget_deferred = 0;   // R8：budget_bytes 逐条截断 place
};
IoStats& io_stats();
void tty_out(const std::string& bytes);
std::string merge_window(const std::string& prev, const std::string& next,
                         int* changed_lines = nullptr);
std::string scroll_shift(const std::string& prev, const std::vector<std::string>& lines,
                         bool down = false);
std::string decstbm(int top, int bottom);
std::vector<std::string> split_lines(const std::string& s);
std::string join_lines(const std::vector<std::string>& lines);
std::string lower(std::string s);
std::string upper(std::string s);
std::string trim(const std::string& s);
std::string rstrip(const std::string& s, const std::string& chars = " \t\r\n");
std::vector<std::string> split(const std::string& s, char sep);
std::string replace_all(std::string s, const std::string& a, const std::string& b);

}  // namespace vapor
