// -*- coding: utf-8 -*-
#include "vapor/tty.hpp"
#include "vapor/host_ext.hpp"
#include "vapor/graphic_ext.hpp"
#include "vapor/parallel_ext.hpp"
#include "vapor/color.hpp"
#include "vapor/mouse.hpp"
#include "vapor/util.hpp"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#include <cstdio>
#include <fcntl.h>
#include <sys/select.h>

namespace vapor {

TTY tty;

static std::string genv(const char* k) { const char* v = std::getenv(k); return v ? v : ""; }

TTY::TTY() {
    live = isatty(STDOUT_FILENO) != 0;
    hostabi::io_is_tty(live);          // R2：宿主可覆盖 isatty 判定
    color = live || !genv("VAPOR_FORCE_COLOR").empty();
    std::string a = lower(genv("VAPOR_AUTO_RESIZE"));
    _auto = !(a == "0" || a == "false" || a == "no" || a == "off");
}

std::string TTY::csi(const std::string& seq) { return esc + "[" + seq; }
std::string TTY::clear() { return color ? std::string("\033[2J\033[H") : ""; }
std::string TTY::home() { return color ? std::string("\033[H") : ""; }
std::string TTY::goto_rc(int row, int col) { return color ? csi(std::to_string(row) + ";" + std::to_string(col) + "H") : ""; }
std::string TTY::goto_line(int row) { return color ? csi(std::to_string(row) + ";1H") : ""; }
std::string TTY::move(int dx, int dy) {
    if (!color) return "";
    std::string out;
    if (dx > 0) out += csi(std::to_string(dx) + "C");
    if (dx < 0) out += csi(std::to_string(-dx) + "D");
    if (dy > 0) out += csi(std::to_string(dy) + "B");
    if (dy < 0) out += csi(std::to_string(-dy) + "A");
    return out;
}
std::string TTY::hide_cursor() { return color ? std::string("\033[?25l") : ""; }
std::string TTY::show_cursor() { return color ? std::string("\033[?25h") : ""; }
std::string TTY::save_cursor() { return color ? std::string("\033[s") : ""; }
std::string TTY::restore_cursor() { return color ? std::string("\033[u") : ""; }
std::string TTY::reset() { return color ? std::string("\033[0m") : ""; }
std::string TTY::bell() { return color ? std::string("\007") : ""; }
std::string TTY::title(const std::string& text) {
    return color ? (esc + "]0;" + text + "\007") : "";
}

static Size probe() {
    int iw = 0, ih = 0;
    if (hostabi::io_dimensions(iw, ih)) return Size(iw, ih);  // R2：宿主尺寸
    struct winsize ws{};
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0)
        return Size(ws.ws_col, ws.ws_row);
    int w = 0, h = 0;
    try { w = std::stoi(genv("COLUMNS")); } catch (...) {}
    try { h = std::stoi(genv("LINES")); } catch (...) {}
    if (!w || !h) return Size(80, 24);
    return Size(w, h);
}

Size TTY::dimensions(bool refresh) {
    int w, h;
    if (_has_override) { w = _override.width; h = _override.height; }
    else if (_auto) {
        Size p = probe();
        if (refresh || !_w) { _w = p.width; _h = p.height; }
        w = _w; h = _h;
    } else {
        if (!_w) { Size p = probe(); _w = p.width; _h = p.height; }
        w = _w; h = _h;
    }
    int l = _length ? _length : (_has_override ? _override.length : h);
    return Size(w, h, l);
}
Size TTY::size() { return dimensions(false); }

Size TTY::set_size(int w, int h, int length) {
    Size cur = size();
    _override = Size(w ? w : cur.width, h ? h : cur.height,
                     length ? length : (cur.length ? cur.length : cur.height));
    _has_override = true;
    return _override;
}
Size TTY::clear_size() {
    _has_override = false;
    _length = 0;
    _w = _h = 0;
    return dimensions(true);
}
bool TTY::auto_resize() { return _auto; }
bool TTY::auto_resize(bool enable) {
    _auto = enable;
    if (!enable) { Size p = probe(); _w = p.width; _h = p.height; }
    else { _w = _h = 0; }
    _resize_flag = false;
    return _auto;
}
bool TTY::watch_resize(bool enable) {
    // SIGWINCH 由应用层探测尺寸；这里记录开关，check_resize 负责比较
    return enable;
}
std::pair<bool, Size> TTY::check_resize() {
    if (!_auto || _has_override) return {false, size()};
    Size p = probe();
    bool changed = (p.width != _w || p.height != _h);
    if (changed) {
        _w = p.width; _h = p.height; _resize_flag = true;
        graphic::on_resize();     // R4：cell 像素尺寸重取，probe_epoch 递增
        parallel::epoch_bump();   // R7：resize 代际递增，晚到计算结果直接丢弃
    }
    return {changed, size()};
}

int TTY::disp_width(const std::string& s) { return vapor::disp_width(s); }
std::string TTY::strip(const std::string& s) { return strip_ansi(s); }
std::string TTY::pad(const std::string& s, int n) { return vapor::pad(s, n); }
std::string TTY::pad_right(const std::string& s, int n) { return vapor::pad_right(s, n); }
std::string TTY::clip(const std::string& s, int n) { return vapor::clip(s, n); }
std::string TTY::rgb(const std::string& text, int r, int g, int b, bool fg) {
    if (!color) return text;
    return esc + "[" + (fg ? "38;2;" : "48;2;") + std::to_string(r) + ";" +
           std::to_string(g) + ";" + std::to_string(b) + "m" + text + esc + "[0m";
}
std::string TTY::write(const std::string& text, const std::string& code, bool bold, bool dim) {
    std::string pre = color ? (code + (bold ? std::string("\033[1m") : "") + (dim ? std::string("\033[2m") : "")) : "";
    return pre + text + (color && !pre.empty() ? std::string("\033[0m") : "");
}
std::string TTY::println(const std::string& text, const std::string& code, bool bold, bool dim) {
    return write(text, code, bold, dim) + "\n";
}

static std::vector<std::string> as_rows(const Value& v) {
    std::vector<std::string> out;
    for (auto& r : v.iterable()) {
        if (r.k == Value::K::List) {
            std::string line;
            auto& a = r.items();
            for (size_t j = 0; j < a.size(); ++j) { if (j) line += "  "; line += a[j].str(); }
            out.push_back(line);
        } else out.push_back(r.str());
    }
    return out;
}

std::string TTY::table(const Value& rows, const Value& headers) {
    std::vector<std::string> lines;
    if (!headers.is_none()) {
        auto hs = as_rows(headers);
        if (!hs.empty()) lines.push_back(hs[0]);
    }
    for (auto& l : as_rows(rows)) lines.push_back(l);
    return join_lines(lines) + "\n";
}
std::string TTY::progress(double value, double total, const std::string& label, int width) {
    width = std::max(4, width);
    double pct = total ? std::max(0.0, std::min(1.0, value / total)) : 0.0;
    int n = (int)(width * pct);
    char buf[32];
    std::snprintf(buf, sizeof(buf), " %3d%%", (int)(pct * 100));
    return "\r" + label + " [" + repeat("█", n) + repeat("░", width - n) + "]" + buf;
}
std::string TTY::_hline(const std::string& lch, const std::string& rch,
                        const std::string& fill, int w, const std::string& label) {
    int inner = std::max(0, w - 2);
    std::string mid;
    if (!label.empty()) mid = " " + label + " ";
    int filln = std::max(0, inner - (int)vapor::disp_width(mid));
    return lch + mid + repeat(fill, filln) + rch;
}
std::vector<std::string> TTY::frame(const Value& lines, int w, int h, int length,
                                    const std::string& title, const std::string& footer, bool border) {
    w = std::max(24, w ? w : width());
    h = std::max(6, h ? h : height());
    int cap = std::max(1, length ? length : h - 2);
    std::vector<std::string> body;
    for (auto& v : lines.iterable()) body.push_back(clip(v.str(), std::max(1, border ? w - 4 : w)));
    if (!border) {
        while ((int)body.size() < cap) body.push_back("");
        if ((int)body.size() > h) body.resize(h);
        std::vector<std::string> out;
        for (auto& x : body) out.push_back(clip(pad(x, w), w));
        return out;
    }
    std::string top = _hline("┌", "┐", "─", w, title);
    std::string bot = _hline("└", "┘", "─", w, footer);
    int avail = std::max(1, h - 2);
    if ((int)body.size() > cap) body.resize(cap);
    int pad_top = std::max(0, (avail - (int)body.size()) / 2);
    std::vector<std::string> b2(pad_top, "");
    b2.insert(b2.end(), body.begin(), body.end());
    while ((int)b2.size() < avail) b2.push_back("");
    if ((int)b2.size() > avail) b2.resize(avail);
    int inner = std::max(1, w - 4);
    std::vector<std::string> out = {top};
    for (auto& x : b2) out.push_back("│ " + pad(x, inner) + " │");
    out.push_back(bot);
    for (auto& x : out) if (disp_width(x) > w) x = clip(x, w);
    return out;
}

void TTY::paint_frame(const std::vector<std::string>& lines, bool diff, bool force) {
    if (!live) {
        std::string payload = enc(join_lines(lines));
        _last_frame_bytes = (long long)payload.size();
        io_stats().frames += 1;
        tty_out(payload + "\n");
        return;
    }
    Size s = size();
    bool size_changed = (_frame_w != s.width || _frame_h != s.height);
    bool full = force || size_changed || !_frame_valid || !diff;
    std::string out;
    if (full) {
        out += "\033[r";                 // 恢复滚动区
        out += "\033[H";
        for (size_t i = 0; i < lines.size(); ++i) {
            out += "\033[2K" + lines[i];
            if (i + 1 < lines.size()) out += "\r\n";
        }
        out += "\033[0J";
        _frame_buf = lines;
        _frame_valid = true;
    } else {
        auto& prev = _frame_buf;
        size_t plen = prev.size();
        for (size_t i = 0; i < lines.size(); ++i) {
            if (i < plen && prev[i] == lines[i]) continue;
            out += "\033[" + std::to_string(i + 1) + ";1H\033[2K" + lines[i];
            if (i < plen) prev[i] = lines[i];
            else prev.push_back(lines[i]);
        }
        if (lines.size() < plen) {
            prev.resize(lines.size());
            out += "\033[" + std::to_string(lines.size() + 1) + ";1H\033[0J";
        }
    }
    _frame_w = s.width; _frame_h = s.height;
    if (!out.empty()) {
        out = fold_sgr(out);
        _last_frame_bytes = (long long)out.size();
        io_stats().frames += 1;
        tty_out(out);
    }
}
void TTY::clear_frame() {
    _frame_valid = false;
    _frame_buf.clear();
    _frame_w = _frame_h = 0;
    _last_frame_bytes = 0;
    if (live) tty_out("\033[r");
}
Value TTY::frame_stats() {
    return Value::dict({{"frames", Value((long long)io_stats().frames)},
        {"last_frame_bytes", Value(_last_frame_bytes)},
        {"width", Value(_frame_w)}, {"height", Value(_frame_h)}});
}
std::string TTY::fullscreen() {
    if (!color) return "";
    std::string s = "\033[?1049h\033[2J\033[H" + hide_cursor();
    tty_out(s);
    return s;
}
std::string TTY::read_key(double timeout) {
    // R2：宿主提供键盘后端时，仍复用引擎的鼠标序列归一化
    auto mouse_or_raw = [this](const std::string& s) {
        if (s.rfind("\033[<", 0) == 0 || s.rfind("\033[M", 0) == 0) {
            MouseEvent e = parse_mouse_seq(s, termux());
            return e.key.empty() ? s : e.key;
        }
        return s;
    };
    // R4：探测残留字节按序归还输入队列，优先于新键盘输入
    std::string pending;
    if (graphic::take_pending_input(pending)) return mouse_or_raw(pending);
    std::string host_key;
    if (hostabi::io_read_key(timeout, host_key)) return mouse_or_raw(host_key);
    if (!isatty(STDIN_FILENO)) return "";
    struct termios old{}, raw{};
    if (tcgetattr(STDIN_FILENO, &old) != 0) return "";
    raw = old;
    raw.c_lflag &= ~(ICANON | ECHO);
    raw.c_cc[VMIN] = 0; raw.c_cc[VTIME] = 0;
    tcsetattr(STDIN_FILENO, TCSANOW, &raw);
    std::string out;
    fd_set fds; FD_ZERO(&fds); FD_SET(STDIN_FILENO, &fds);
    struct timeval tv{(long)timeout, (long)((timeout - (long)timeout) * 1e6)};
    if (select(STDIN_FILENO + 1, &fds, nullptr, nullptr, timeout > 0 ? &tv : nullptr) > 0) {
        char buf[64];
        ssize_t n = ::read(STDIN_FILENO, buf, sizeof(buf));
        if (n > 0) out.assign(buf, (size_t)n);
    }
    tcsetattr(STDIN_FILENO, TCSANOW, &old);
    return mouse_or_raw(out);
}

void paint_frame(const std::vector<std::string>& lines, bool diff, bool force) { tty.paint_frame(lines, diff, force); }
std::string fullscreen() { return tty.fullscreen(); }
std::string read_key(double timeout) { return tty.read_key(timeout); }

}  // namespace vapor
