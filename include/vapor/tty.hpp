// -*- coding: utf-8 -*-
// Vapor C++ — tty.hpp
// 对应 parts/50_tty.py + 30_size.py 的 _tty_size_patch：
// paint_frame / _TTY / read_key / 实时尺寸 / frame 全屏布局
#pragma once
#include "vapor/size.hpp"
#include <termios.h>
#include <string>
#include <utility>
#include <vector>

namespace vapor {

struct TTY {
    bool color = false;           // 等价 Python `tty.color`（能否发控制符）
    bool live = false;            // stdout 是否 TTY
    std::string esc = "\033";
    // 尺寸状态
    int _w = 0, _h = 0;
    Size _override;
    bool _has_override = false;
    bool _auto = true;
    int _length = 0;             // 0 = 跟随高
    bool _resize_flag = false;
    // 帧缓冲
    std::vector<std::string> _frame_buf;
    bool _frame_valid = false;
    int _frame_w = 0, _frame_h = 0;
    long long _last_frame_bytes = 0;
    // 输入字节缓冲：一次 read 可能粘多个鼠标事件或夹带探测残留，
    // read_key 按事件边界切分消费，未消费字节留到下一次调用。
    std::string _input_buf;
    // 持久 non-ECHO 模式：开启鼠标追踪后必须保持 ICANON/ECHO 关闭，
    // 否则终端内核会把到达的 SGR 鼠标序列回显到屏幕（协议字节原样穿透）。
    // read_key 原本「读前临时关、读完立即恢复」的窗口式切换对此无效。
    bool _raw_persistent = false;
    struct termios _raw_saved{};

    TTY();
    ~TTY();
    bool enable_raw();        // 进入持久 non-ECHO；非 tty 返回 false
    bool disable_raw();       // 恢复安装前的 termios
    bool raw_persistent() const { return _raw_persistent; }
    std::string csi(const std::string& seq);
    std::string clear();
    std::string home();
    std::string goto_rc(int row, int col);
    std::string goto_line(int row);
    std::string move(int dx, int dy);
    std::string hide_cursor();
    std::string show_cursor();
    std::string save_cursor();
    std::string restore_cursor();
    std::string reset();
    std::string bell();
    std::string title(const std::string& text);
    std::string set_title(const std::string& text) { return title(text); }

    Size dimensions(bool refresh = false);
    Size size();
    std::vector<int> pair() { auto s = size(); return {s.width, s.height}; }
    int width() { return size().width; }
    int height() { return size().height; }
    Size set_size(int w = 0, int h = 0, int length = 0);
    Size clear_size();
    bool auto_resize();
    bool auto_resize(bool enable);
    bool watch_resize(bool enable = true);
    std::pair<bool, Size> check_resize();

    int disp_width(const std::string& s);
    std::string strip(const std::string& s);
    std::string pad(const std::string& s, int n);
    std::string pad_right(const std::string& s, int n);
    std::string clip(const std::string& s, int n);
    std::string rgb(const std::string& text, int r, int g, int b, bool fg = true);
    std::string write(const std::string& text = "", const std::string& code = "",
                      bool bold = false, bool dim = false);
    std::string println(const std::string& text = "", const std::string& code = "",
                        bool bold = false, bool dim = false);
    std::string table(const Value& rows, const Value& headers = Value());
    std::string progress(double value, double total, const std::string& label = "", int width = 28);
    std::string _hline(const std::string& lch, const std::string& rch,
                       const std::string& fill, int w, const std::string& label = "");
    std::vector<std::string> frame(const Value& lines, int w = 0, int h = 0,
                                   int length = 0, const std::string& title = "",
                                   const std::string& footer = "", bool border = true);
    void paint_frame(const std::vector<std::string>& lines, bool diff = true, bool force = false);
    void clear_frame();
    Value frame_stats();
    std::string fullscreen();
    std::string read_key(double timeout = 0.0);
};

extern TTY tty;

// 顶层等价入口
void paint_frame(const std::vector<std::string>& lines, bool diff = true, bool force = false);
std::string fullscreen();
std::string read_key(double timeout = 0.0);

}  // namespace vapor
