// tty.hpp - TTY 生命周期 / 差分刷帧 / 键鼠读取窄腰
//
// 来源于配套的 vaportui 薄扩展，已并入官方 @rxlang/vapor 包统一导出。
// 纯 POSIX + 少量字符串处理：不链接 libvapor.a、不含引擎源码，只做 TTY 窄腰。
//
// draw() 直接收 LaxValue* 列表，用 lax_list_len / lax_list_get /
// lax_value_string_data / lax_value_release 解包，走 ABI2 容器直达，
// 不需要「x 侧拼成换行字符串、C++ 侧再拆行」的退化写法。
//
// 所有函数签名由 XEN_EXPORT_FN 自动推导（见 vapor.cpp），零手写 LaxValue* 包装。
#pragma once
#include <string>
#include <vector>
#include <unistd.h>
#include <termios.h>
#include <sys/select.h>
#include <sys/ioctl.h>
#include <cstdio>
#include <cstring>
#include <cstdlib>

namespace vaportui_detail {

int  g_w = 80, g_h = 24;
bool g_live = false;
bool g_autosize = true;                 // 自适应终端（设置项）
bool g_mouse_on = false;                // SGR 鼠标模式（设置项）
std::vector<std::string> g_prev;        // 上一帧，用于差分刷帧
std::string g_pending;                  // 非 TTY 下批量读入的按键缓冲

// ---- ANSI 感知的显示宽度：跳过 CSI，UTF-8 按常见终端列宽估算 ----
int char_cols(unsigned char b) {
    if (b < 0x80) return 1;
    if (b < 0xE0) return 1;            // 2 字节：· × § 等，单列
    if (b < 0xF0) return b == 0xE2 ? 1 : 2;  // U+2000–2FFF 符号单列，CJK 双列
    return 2;
}
// UTF-8 序列长度（前导字节）；续字节不单独计宽
int seq_len(unsigned char c) {
    if (c < 0x80) return 1;
    if (c < 0xE0) return 2;
    if (c < 0xF0) return 3;
    return 4;
}
int disp_width(const std::string& s) {
    int w = 0;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        if (c == 0x1B && i + 1 < s.size() && s[i+1] == '[') {   // CSI ... 终止符
            size_t j = i + 2;
            while (j < s.size() && !((unsigned char)s[j] >= 0x40 && (unsigned char)s[j] <= 0x7E)) ++j;
            i = j + 1;
            continue;
        }
        w += char_cols(c);
        size_t len = (size_t)seq_len(c);
        if (i + len > s.size()) len = s.size() - i;
        i += len;
    }
    return w;
}
std::string repeat(const std::string& s, int n) {
    std::string o;
    for (int i = 0; i < n; ++i) o += s;
    return o;
}
std::string pad_ansi(const std::string& s, int n) {
    int d = n - disp_width(s);
    return d > 0 ? s + std::string((size_t)d, ' ') : s;
}
std::string clip_ansi(const std::string& s, int n) {
    std::string o;
    int w = 0;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        if (c == 0x1B && i + 1 < s.size() && s[i+1] == '[') {
            size_t j = i + 2;
            while (j < s.size() && !((unsigned char)s[j] >= 0x40 && (unsigned char)s[j] <= 0x7E)) ++j;
            o.append(s, i, j + 1 - i);
            i = j + 1;
            continue;
        }
        int cw = char_cols(c);
        size_t len = (size_t)seq_len(c);
        if (w + cw > n) break;
        if (i + len > s.size()) len = s.size() - i;
        o.append(s, i, len);
        i += len;
        w += cw;
    }
    return o;
}

// ---- 边框排版（对齐官方 tty.frame 的行为：标题/页脚横线 + 垂直居中）----
std::string hline(const char* l, const char* r, const std::string& label, int w) {
    std::string mid = label.empty() ? "" : " " + label + " ";
    int room = w - 2;
    if (room < 1) room = 1;
    mid = clip_ansi(mid, room);          // 标题/页脚超长必须先截断，否则整行折行
    int fill = room - disp_width(mid);
    if (fill < 0) fill = 0;
    return std::string(l) + mid + repeat("─", fill) + r;
}
std::vector<std::string> make_frame(const std::vector<std::string>& body,
                                    const std::string& title, const std::string& footer) {
    int inner = g_w - 4;
    if (inner < 1) inner = 1;
    int avail = g_h - 2;
    if (avail < 1) avail = 1;
    std::vector<std::string> b = body;
    if ((int)b.size() > avail) b.resize((size_t)avail);
    int top = (avail - (int)b.size()) / 2;
    if (top < 0) top = 0;
    std::vector<std::string> out;
    out.push_back(hline("┌", "┐", title, g_w));
    for (int i = 0; i < top; ++i) out.push_back("│ " + repeat(" ", inner) + " │");
    for (auto& s : b) out.push_back("│ " + pad_ansi(clip_ansi(s, inner), inner) + " │");
    while ((int)out.size() < g_h - 1) out.push_back("│ " + repeat(" ", inner) + " │");
    out.push_back(hline("└", "┘", footer, g_w));
    return out;
}

// 每次刷帧前复查终端尺寸：SIGWINCH 之后无需重启即可自适应
void refresh_size() {
    if (!g_live || !g_autosize) return;
    struct winsize ws{};
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        int nw = (int)ws.ws_col, nh = (int)ws.ws_row;
        if (nw < 40) nw = 40;
        if (nh < 12) nh = 12;
        if (nw != g_w || nh != g_h) {
            g_w = nw; g_h = nh;
            g_prev.clear();            // 列数变了必须整帧重画
        }
    }
}

void paint(const std::vector<std::string>& lines) {
    if (!g_live) {                     // 非 TTY：逐行打印，便于重定向 / 自检
        for (auto& s : lines) { fputs(s.c_str(), stdout); fputc('\n', stdout); }
        fflush(stdout);
        return;
    }
    std::string out;
    bool full = g_prev.size() != lines.size();
    if (!full) {
        for (size_t i = 0; i < lines.size(); ++i) {
            if (g_prev[i] == lines[i]) continue;
            out += "\033[" + std::to_string(i + 1) + ";1H\033[2K" + lines[i];
            g_prev[i] = lines[i];
        }
    } else {
        out += "\033[r\033[H";
        for (size_t i = 0; i < lines.size(); ++i) {
            out += "\033[2K" + lines[i];
            if (i + 1 < lines.size()) out += "\r\n";
        }
        out += "\033[0J";
        g_prev = lines;
    }
    if (!out.empty()) { fputs(out.c_str(), stdout); fflush(stdout); }
}

// ---------------------------------------------------------------- 生命周期
// 尺寸自适应：TTY 下以 ioctl(TIOCGWINSZ) 的实际列/行为准。写死 80×24 在窄终端
// （Termux 手机屏常见 40–60 列）上会让每行折行，差分刷帧的 \033[row;1H 就
// 全部定位到错误的物理行，画面错乱、随后重绘/键盘路径还可能崩。
void set_autosize(bool on) { g_autosize = on; }

bool init(int w, int h) {
    struct winsize ws{};
    bool got = g_autosize && ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 &&
               ws.ws_col > 0 && ws.ws_row > 0;
    g_w = got ? (int)ws.ws_col : (w >= 40 ? w : 80);
    g_h = got ? (int)ws.ws_row : (h >= 10 ? h : 24);
    if (g_w < 40) g_w = 40;      // 下限：再窄也只能截断内容，不能让排版自己折行
    if (g_h < 12) g_h = 12;
    g_live = isatty(STDOUT_FILENO) != 0;
    g_prev.clear();
    g_pending.clear();
    if (!g_live) return true;
    fputs("\033[?1049h\033[2J\033[H\033[?25l", stdout);
    fputs("\033]0;搜打撤 · Vapor TUI × x-lang\007", stdout);
    fflush(stdout);
    return true;
}

void finish() {
    g_prev.clear();
    if (g_live) {
        if (g_mouse_on) fputs("\033[?1006l\033[?1000l", stdout);
        fputs("\033[?1049l\033[?25h\033[r", stdout);
        fflush(stdout);
    }
    g_mouse_on = false;
}

// SGR 鼠标模式：\033[<b;col;rowM（按下）/ m（释放），col/row 为 1-based 终端坐标。
// 只在 TTY 且有设置开关时生效；非 TTY 下仍可解析回放序列，便于无头自检。
void mouse(bool on) {
    g_mouse_on = on;
    if (!g_live) return;
    if (on) fputs("\033[?1000h\033[?1006h\033[?1015h", stdout);
    else    fputs("\033[?1015l\033[?1006l\033[?1000l", stdout);
    fflush(stdout);
}

// 实际生效的画布尺寸，view.x 的 init() 用它重算分栏宽度
int cols() { return g_w; }
int rows() { return g_h; }

// ---------------------------------------------------------------- 渲染
// draw(list[str], title, footer)：ABI2 容器直达，排版 + 差分刷帧
void draw(LaxValue* lines, std::string title, std::string footer) {
    std::vector<std::string> body;
    int n = lax_list_len(lines);
    for (int i = 0; i < n; ++i) {
        LaxValue* e = lax_list_get(lines, i);
        int len = 0;
        const char* p = lax_value_string_data(e, &len);
        body.emplace_back(p ? p : "", p && len > 0 ? (size_t)len : 0);
        lax_value_release(e);
    }
    refresh_size();
    paint(make_frame(body, title, footer));
}

// ANSI 感知的对齐 / 截断（着色由官方 vapor.vp_paint 负责）
std::string pad(std::string s, int n)  { return pad_ansi(s, n); }
std::string clip(std::string s, int n) { return clip_ansi(s, n); }
void beep()                                { if (g_live) { fputc('\007', stdout); fflush(stdout); } }

// ---------------------------------------------------------------- 键盘 / 鼠标
// 从缓冲里取一个逻辑事件：
//   · \033[<...M/m  → "MOUSE,<col>,<row>,<btn>"（SGR 1006 完整 CSI）
//   · \033[A 等     → 三字节方向键
//   · 其余          → 单字节
std::string take_one(std::string& buf) {
    if (buf.size() >= 2 && buf[0] == '\033' && buf[1] == '[') {
        size_t j = 2;
        while (j < buf.size() && !((unsigned char)buf[j] >= 0x40 && (unsigned char)buf[j] <= 0x7E)) ++j;
        if (j < buf.size()) {
            std::string seq = buf.substr(0, j + 1);
            buf.erase(0, j + 1);
            if (seq.size() > 3 && seq[2] == '<') {          // SGR 鼠标
                // \033[<btn;col;row(M|m)
                std::string body = seq.substr(3, seq.size() - 4);
                size_t p1 = body.find(';'), p2 = body.rfind(';');
                if (p1 != std::string::npos && p2 != std::string::npos && p2 > p1) {
                    int btn = atoi(body.substr(0, p1).c_str());
                    int col = atoi(body.substr(p1 + 1, p2 - p1 - 1).c_str());
                    int row = atoi(body.substr(p2 + 1).c_str());
                    return "MOUSE," + std::to_string(col) + "," +
                           std::to_string(row) + "," + std::to_string(btn);
                }
            }
            // 方向键 / 功能键：保持既有三字节约定
            return seq.size() >= 3 ? seq.substr(0, 3) : seq;
        }
        return "";   // CSI 未收全（管道分包极少见），留在缓冲等下一次
    }
    std::string k = buf.substr(0, 1);
    buf.erase(0, 1);
    return k;
}

// TTY：termios 原始模式 + select(timeout)，事件整体返回。
// 非 TTY：逐批读 stdin 不阻塞，按键留在缓冲里逐键返回，EOF 等价 'q'。
std::string getkey(double timeout) {
    if (!g_pending.empty()) {
        std::string k = take_one(g_pending);
        if (!k.empty()) return k;
    }

    std::string k;
    if (g_live) {
        struct termios old{}, raw{};
        if (tcgetattr(STDIN_FILENO, &old) != 0) return "";
        raw = old;
        raw.c_lflag &= ~(ICANON | ECHO);
        raw.c_cc[VMIN] = 0; raw.c_cc[VTIME] = 0;
        tcsetattr(STDIN_FILENO, TCSANOW, &raw);
        fd_set fds; FD_ZERO(&fds); FD_SET(STDIN_FILENO, &fds);
        struct timeval tv{(long)timeout, (long)((timeout - (long)timeout) * 1e6)};
        if (select(STDIN_FILENO + 1, &fds, nullptr, nullptr, timeout > 0 ? &tv : nullptr) > 0) {
            char buf[256];
            ssize_t r = ::read(STDIN_FILENO, buf, sizeof(buf));
            if (r > 0) k.assign(buf, (size_t)r);
            else if (r == 0) k = "q";   // 伪终端/回放输入结束：等价于按 Q
        }
        tcsetattr(STDIN_FILENO, TCSANOW, &old);
    } else {
        fd_set fds; FD_ZERO(&fds); FD_SET(STDIN_FILENO, &fds);
        struct timeval tv{0, 0};
        if (select(STDIN_FILENO + 1, &fds, nullptr, nullptr, &tv) > 0) {
            char buf[256];
            ssize_t r = ::read(STDIN_FILENO, buf, sizeof(buf));
            if (r > 0) k.assign(buf, (size_t)r);
            else k = "q";
        }
    }
    if (k.empty()) return "";
    g_pending += k;
    return take_one(g_pending);
}

} // namespace vaportui_detail
