// -*- coding: utf-8 -*-
#include "vapor/mouse.hpp"
#include "vapor/util.hpp"
#include <algorithm>
#include <cstdlib>
#include <map>

namespace vapor {

bool MouseEvent::has_mod(const std::string& m) const {
    return std::find(modifiers.begin(), modifiers.end(), upper(m)) != modifiers.end();
}
std::string MouseEvent::type() const {
    if (wheel) return "wheel";
    if (drag) return "drag";
    if (release) return "release";
    return "press";
}
Value MouseEvent::to_dict() const {
    VList mods;
    for (auto& m : modifiers) mods.push_back(Value(m));
    return Value::dict({{"key", Value(key)}, {"button", Value(button)},
        {"row", Value(row)}, {"col", Value(col)}, {"modifiers", Value::list(mods)},
        {"drag", Value(drag)}, {"press", Value(press)}, {"release", Value(release)},
        {"wheel", Value(wheel)}, {"protocol", Value(protocol)},
        {"click_count", Value(click_count)}, {"termux", Value(termux)}});
}
std::string MouseEvent::repr() const {
    return "<MouseEvent " + key + " button=" + button + " type=" + type() + ">";
}
Value MouseEvent::get(const std::string& k) const {
    if (k == "key") return Value(key);
    if (k == "button") return Value(button);
    if (k == "row" || k == "y") return Value(row);
    if (k == "col" || k == "x") return Value(col);
    if (k == "modifiers") { VList o; for (auto& m : modifiers) o.push_back(Value(m)); return Value::list(o); }
    if (k == "type") return Value(type());
    if (k == "protocol") return Value(protocol);
    if (k == "termux") return Value(termux);
    return Value();
}

MouseEvent mouse_event(const std::string& button, int row, int col,
                       const std::vector<std::string>& modifiers) {
    MouseEvent e;
    e.button = upper(button);
    e.row = row; e.col = col;
    for (auto& m : modifiers) e.modifiers.push_back(upper(m));
    e.key = "MOUSE_" + e.button + ":" + std::to_string(row) + ":" + std::to_string(col);
    e.raw = e.key;
    return e;
}

static std::vector<std::string> mouse_mods(int cb) {
    std::vector<std::string> m;
    // X10/SGR 1006 修饰位：4=Shift, 8=Alt(旧称 Meta), 16=Ctrl；
    // 32 是 motion/drag 标志、64 是 wheel，都不是修饰键，不能混进 modifiers。
    if (cb & 0x04) m.push_back("SHIFT");
    if (cb & 0x08) m.push_back("ALT");
    if (cb & 0x10) m.push_back("CTRL");
    return m;
}

MouseEvent parse_mouse_seq(const std::string& seq, bool is_termux) {
    MouseEvent e;
    e.raw = seq;
    e.termux = is_termux;
    size_t p = seq.find("\033[<");
    if (p != std::string::npos) {                     // SGR 1006 / 1016
        size_t q = p + 3, end = q;
        while (end < seq.size() && seq[end] != 'M' && seq[end] != 'm') ++end;
        if (end >= seq.size()) return e;
        // 参数区只能是数字与分号；否则这个 M/m 不是本序列的结束符，
        // 不能拿后面的字节硬解析（会造出错误的 key 并把协议字节带进输出）。
        for (size_t i = q; i < end; ++i)
            if (!((seq[i] >= '0' && seq[i] <= '9') || seq[i] == ';')) return e;
        auto parts = split(seq.substr(q, end - q), ';');
        if (parts.size() < 3) return e;
        int cb = std::atoi(parts[0].c_str());
        int cx = std::atoi(parts[1].c_str()), cy = std::atoi(parts[2].c_str());
        e.protocol = cb & 0x80 ? "sgr-pixel" : "sgr";
        e.coords = (cb & 0x80) ? "pixel" : "cell";
        e.modifiers = mouse_mods(cb);
        e.drag = bool(cb & 0x20) && !(cb & 0x40);
        e.wheel = bool(cb & 0x40);
        e.press = seq[end] == 'M' && !e.wheel;
        e.release = seq[end] == 'm';
        int btn = cb & 0x03;
        if (e.wheel) {
            const char* names[4] = {"WHEEL_UP", "WHEEL_DOWN", "WHEEL_LEFT", "WHEEL_RIGHT"};
            e.button = names[btn];
            e.press = false;
        } else {
            const char* names[4] = {"LEFT", "MIDDLE", "RIGHT", "RELEASE"};
            e.button = names[btn];
            if (cb & 0x80) e.button = "EXTRA";
        }
        e.col = cx; e.row = cy;
        if (e.coords == "pixel") { e.col = cx / 10 + 1; e.row = cy / 10 + 1; }
        e.key = "MOUSE_" + e.button + ":" + std::to_string(e.row) + ":" + std::to_string(e.col);
        return e;
    }
    p = seq.find("\033[M");                            // X10
    if (p != std::string::npos && p + 5 < seq.size()) {
        int cb = (unsigned char)seq[p+2] - 32;
        int cx = (unsigned char)seq[p+3] - 32, cy = (unsigned char)seq[p+4] - 32;
        e.protocol = "x10";
        e.button = (cb & 3) == 0 ? "LEFT" : ((cb & 3) == 1 ? "MIDDLE" : "RIGHT");
        e.wheel = bool(cb & 0x40);
        e.press = !e.wheel;
        e.modifiers = mouse_mods(cb);
        e.col = cx; e.row = cy;
        e.key = "MOUSE_" + e.button + ":" + std::to_string(e.row) + ":" + std::to_string(e.col);
        return e;
    }
    return e;
}

MouseEvent mouse_event_from_key(const std::string& key) {
    MouseEvent e;
    if (key.rfind("MOUSE_", 0) != 0) return e;
    auto parts = split(key.substr(6), ':');
    if (parts.size() != 3) return e;
    for (auto& c : parts[1] + parts[2])
        if (c < '0' || c > '9') return e;
    e = mouse_event(parts[0], std::atoi(parts[1].c_str()), std::atoi(parts[2].c_str()));
    // mouse_event 生成的 key 已经是规范形式；这里只补回事件类型标志
    if (e.button.rfind("WHEEL_", 0) == 0) { e.wheel = true; e.press = false; }
    else if (e.button == "RELEASE") { e.release = true; e.press = false; }
    e.termux = termux();
    return e;
}

std::string mouse_enable(const std::string& protocol) {
    return "\033[?1000h\033[?1002h" + std::string(protocol == "x10" ? "" : "\033[?1006h");
}
std::string mouse_disable() { return "\033[?1006l\033[?1002l\033[?1000l"; }
std::string mouse_protocol() { return termux() ? "termux" : "sgr"; }

static Value g_termux_force = Value();  // None=auto
static const std::vector<std::string> kTermuxKeys = {
    "TERMUX_VERSION", "TERMUX_APP_PID", "TERMUX_APP_PACKAGE_NAME",
    "TERMUX_APP__DATA_DIR", "TERMUX_MAIN_PACKAGE_FORMAT"};

std::pair<bool, std::string> detect_termux() {
    const char* v0 = std::getenv("VAPOR_TERMUX");
    std::string v = lower(trim(v0 ? v0 : ""));
    if (v == "1" || v == "true" || v == "yes" || v == "on" || v == "termux") return {true, "VAPOR_TERMUX=1"};
    if (v == "0" || v == "false" || v == "no" || v == "off") return {false, "VAPOR_TERMUX=0"};
    for (auto& k : kTermuxKeys) if (std::getenv(k.c_str())) return {true, k};
    for (const char* k : {"PREFIX", "HOME", "SHELL", "TMPDIR", "LD_LIBRARY_PATH"}) {
        const char* x = std::getenv(k);
        if (x && (std::string(x).find("com.termux") != std::string::npos)) return {true, k};
    }
    return {false, "default (desktop / unknown)"};
}
bool termux() {
    if (!g_termux_force.is_none()) return g_termux_force.truthy();
    return detect_termux().first;
}
bool termux(const Value& enable) {
    if (enable.k == Value::K::Str) {
        std::string s = lower(trim(enable.s));
        if (s == "auto" || s == "detect" || s == "none" || s == "default") g_termux_force = Value();
        else g_termux_force = Value(enable.truthy());
    } else g_termux_force = Value(enable.truthy());
    return termux();
}
Value termux_caps() {
    return Value::dict({{"press", Value(true)}, {"release", Value(true)},
        {"wheel_up", Value(true)}, {"wheel_down", Value(true)}, {"left", Value(true)},
        {"middle", Value(false)}, {"right", Value(false)}, {"extra_buttons", Value(false)},
        {"drag", Value(false)}, {"move", Value(false)}, {"hover", Value(false)},
        {"enter", Value(false)}, {"leave", Value(false)}, {"pixel", Value(false)},
        {"modifiers", Value(true)}, {"coords", Value("cell (1-based, already converted by Termux)")}});
}
Value termux_info() {
    auto det = detect_termux();
    return Value::dict({{"detected", Value(det.first)},
        {"forced", g_termux_force.is_none() ? Value() : Value(g_termux_force.truthy())},
        {"active", Value(termux())}, {"source", Value(det.second)},
        {"protocol", termux() ? Value("termux") : Value()},
        {"enable", Value("\\x1b[?1000h\\x1b[?1002h\\x1b[?1006h")},
        {"disable", Value("\\x1b[?1006l\\x1b[?1002l\\x1b[?1000l")},
        {"sgr", Value("ESC [ < b ; x ; y (M|m)   wheel = bool(b & 0x40)")},
        {"x10", Value("ESC [ M Cb Cx Cy  (Cb/Cx/Cy each +32)")},
        {"caps", termux_caps()},
        {"note", Value("Termux touch -> left press/release + wheel up/down only; "
                       "no drag/motion events. x/y are terminal cell coordinates.")}});
}

}  // namespace vapor
