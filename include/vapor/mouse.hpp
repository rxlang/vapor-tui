// -*- coding: utf-8 -*-
// Vapor C++ — mouse.hpp
// 对应 parts/40_mouse.py：Termux / MouseEvent / 协议
#pragma once
#include "vapor/value.hpp"
#include <string>
#include <vector>

namespace vapor {

struct MouseEvent {
    std::string key;                 // "MOUSE_LEFT:5:12"，向后兼容字符串值
    std::string button = "LEFT";
    int row = 1, col = 1;
    std::vector<std::string> modifiers;
    bool drag = false, press = true, release = false, wheel = false;
    std::string protocol = "sgr";
    int click_count = 1;
    std::string raw;
    bool termux = false;
    std::string coords = "cell";
    int x() const { return col; }
    int y() const { return row; }
    std::vector<int> pos() const { return {row, col}; }
    bool has_mod(const std::string& m) const;
    bool shift() const { return has_mod("SHIFT"); }
    bool alt() const { return has_mod("ALT"); }
    bool ctrl() const { return has_mod("CTRL"); }
    // X10/SGR 1006 的 bit 3 (8) 在 xterm 文档里称 Meta、在多数 TUI 里称 Alt，
    // 引擎统一记为 ALT；meta() 与 alt() 同源。
    bool meta() const { return has_mod("META") || has_mod("ALT"); }
    bool move() const { return drag; }
    std::string type() const;
    Value to_dict() const;
    std::string repr() const;
    Value get(const std::string& k) const;
};

MouseEvent mouse_event(const std::string& button = "LEFT", int row = 1, int col = 1,
                       const std::vector<std::string>& modifiers = {});
// 解析 SGR(1006/1016) / X10 鼠标序列；无法解析返回空
MouseEvent parse_mouse_seq(const std::string& seq, bool termux = false);
// 把 read_key 归一后的 "MOUSE_<BUTTON>:<row>:<col>" 还原成事件对象，
// 供 dispatch_key 派发到 mouse_handlers / HitRegion；无法识别时 key 为空。
MouseEvent mouse_event_from_key(const std::string& key);
std::string mouse_enable(const std::string& protocol = "sgr");
std::string mouse_disable();
std::string mouse_protocol();

bool termux();
bool termux(const Value& enable);           // "auto" / true / false
Value termux_caps();
Value termux_info();
std::pair<bool, std::string> detect_termux();

}  // namespace vapor
