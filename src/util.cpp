// -*- coding: utf-8 -*-
#include "vapor/util.hpp"
#include "vapor/parallel_ext.hpp"
#include "vapor/host_ext.hpp"
#include "vapor/unicode.hpp"
#include <algorithm>
#include <cstdio>
#include <regex>
#include <sstream>

namespace vapor {

static IoStats g_io;
IoStats& io_stats() { return g_io; }

// utf8proc 数据表 + utf8cpp 校验：与 Python str 的码点语义、wcwidth 宽度一致
std::vector<uint32_t> utf8_codepoints(const std::string& s) { return codepoints(s); }

int cp_width(uint32_t cp) { return char_width(cp); }

// 跳过 ANSI CSI / OSC，返回可见字符段
static std::string visible_chars(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        if (c == 0x1b) {
            if (i + 1 < s.size() && s[i + 1] == '[') {
                size_t j = i + 2;
                while (j < s.size() && !((unsigned char)s[j] >= 0x40 && (unsigned char)s[j] <= 0x7e)) ++j;
                i = j + 1;
                continue;
            }
            if (i + 1 < s.size() && s[i + 1] == ']') {
                size_t j = i + 2;
                while (j < s.size()) {
                    if (s[j] == 0x07) { ++j; break; }
                    if (s[j] == 0x1b && j + 1 < s.size() && s[j + 1] == '\\') { j += 2; break; }
                    ++j;
                }
                i = j;
                continue;
            }
            ++i;
            continue;
        }
        size_t n = c < 0x80 ? 1 : (c < 0xE0 ? 2 : (c < 0xF0 ? 3 : 4));
        n = std::min(n, s.size() - i);
        out.append(s, i, n);
        i += n;
    }
    return out;
}

int disp_width(const std::string& s) {
    int n = 0;
    for (uint32_t cp : utf8_codepoints(visible_chars(s))) n += cp_width(cp);
    return n;
}

std::string clip(const std::string& s, int n) {
    if (n <= 0) return "";
    std::string out;
    int used = 0;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        if (c == 0x1b) {
            size_t j = i + 1;
            if (j < s.size() && s[j] == '[') {
                ++j;
                while (j < s.size() && !((unsigned char)s[j] >= 0x40 && (unsigned char)s[j] <= 0x7e)) ++j;
                j = std::min(j + 1, s.size());
            } else if (j < s.size() && s[j] == ']') {
                while (j < s.size() && s[j] != 0x07 && !(s[j] == 0x1b && j + 1 < s.size() && s[j + 1] == '\\')) ++j;
                if (j < s.size()) j += (s[j] == 0x07 ? 1 : 2);
            } else j++;
            out.append(s, i, j - i);
            i = j;
            continue;
        }
        size_t len = c < 0x80 ? 1 : (c < 0xE0 ? 2 : (c < 0xF0 ? 3 : 4));
        len = std::min(len, s.size() - i);
        auto cps = utf8_codepoints(s.substr(i, len));
        int w = cps.empty() ? 0 : cp_width(cps[0]);
        if (used + w > n) break;
        out.append(s, i, len);
        used += w;
        i += len;
    }
    return out;
}

std::string pad(const std::string& s, int n) {
    int d = n - disp_width(s);
    return d > 0 ? s + std::string(d, ' ') : s;
}
std::string pad_right(const std::string& s, int n) {
    int d = n - disp_width(s);
    return d > 0 ? std::string(d, ' ') + s : s;
}
std::string repeat(const std::string& s, int n) {
    std::string o;
    for (int i = 0; i < n; ++i) o += s;
    return o;
}

std::string strip_ansi(const std::string& s) { return visible_chars(s); }

std::string sgr_norm_params(const std::string& raw) {
    std::vector<std::string> parts = split(raw, ';');
    std::vector<std::string> out;
    for (auto& p : parts) {
        if (p.empty()) { out.push_back("0"); continue; }
        long long v = 0;
        try { v = std::stoll(p); } catch (...) { continue; }
        out.push_back(std::to_string(v));
    }
    // 去掉重复的 0 参数
    std::vector<std::string> compact;
    for (auto& p : out) if (!(p == "0" && !compact.empty() && compact.back() == "0")) compact.push_back(p);
    std::string r;
    for (size_t i = 0; i < compact.size(); ++i) { if (i) r += ";"; r += compact[i]; }
    return r.empty() ? "0" : r;
}

std::string normalize_sgr(const std::string& text) {
    static const std::regex re("\x1b\\[([0-9;]*)m");
    std::string out;
    std::sregex_iterator it(text.begin(), text.end(), re), end;
    size_t last = 0;
    for (; it != end; ++it) {
        out.append(text, last, (size_t)it->position() - last);
        out += std::string("\x1b[") + sgr_norm_params((*it)[1].str()) + "m";
        last = (size_t)it->position() + (size_t)it->length();
    }
    out.append(text, last, std::string::npos);
    return out;
}

std::string fold_sgr(const std::string& data) {
    // 与 _fold_sgr 等价：折叠连续的 SGR 序列，去掉空/冗余重置
    static const std::regex re("(?:\x1b\\[[0-9;]*m)+");
    std::string out;
    std::sregex_iterator it(data.begin(), data.end(), re), end;
    size_t last = 0;
    long long saved = 0;
    for (; it != end; ++it) {
        out.append(data, last, (size_t)it->position() - last);
        std::string block = it->str();
        std::string params;
        size_t j = 0;
        while (j + 2 < block.size()) {
            if (block[j] != 0x1b || block[j + 1] != '[') break;
            size_t k = j + 2;
            while (k < block.size() && block[k] != 'm') ++k;
            std::string raw = block.substr(j + 2, k - (j + 2));
            std::string p = sgr_norm_params(raw);
            if (params.empty()) params = p;
            else if (p == "0") params = "0";  // 重置清空之前的属性
            else params += ";" + p;
            j = k + 1;
        }
        std::string folded = std::string("\x1b[") + params + "m";
        saved += (long long)block.size() - (long long)folded.size();
        out += folded;
        last = (size_t)it->position() + (size_t)it->length();
    }
    out.append(data, last, std::string::npos);
    io_stats().fold_saved += std::max(0LL, saved);
    return out;
}

std::string enc(const std::string& s) { return s; }  // 内部统一 UTF-8

void tty_out(const std::string& bytes) {
    // R7 红线守卫：工作线程绝不碰任何 pty 出口
    parallel::note_write_touch();
    if (bytes.empty()) return;
    io_stats().bytes_out += (long long)bytes.size();
    // R2：宿主安装了 IO 后端就改走后端（含 flush），失败自动回落 stdout
    if (hostabi::io_write(bytes)) { hostabi::io_flush(); return; }
    std::fwrite(bytes.data(), 1, bytes.size(), stdout);
    std::fflush(stdout);
}

std::vector<std::string> split_lines(const std::string& s) {
    std::vector<std::string> out;
    size_t p = 0;
    while (true) {
        size_t q = s.find('\n', p);
        if (q == std::string::npos) { out.push_back(s.substr(p)); break; }
        out.push_back(s.substr(p, q - p));
        p = q + 1;
    }
    return out;
}
std::string join_lines(const std::vector<std::string>& lines) {
    std::string out;
    for (size_t i = 0; i < lines.size(); ++i) { if (i) out += "\n"; out += lines[i]; }
    return out;
}

std::string merge_window(const std::string& prev, const std::string& next, int* changed) {
    auto a = split_lines(prev), b = split_lines(next);
    if (changed) *changed = 0;
    std::string out;
    size_t n = std::max(a.size(), b.size());
    for (size_t i = 0; i < n; ++i) {
        std::string x = i < a.size() ? a[i] : std::string();
        std::string y = i < b.size() ? b[i] : std::string();
        if (x != y) {
            if (changed) ++*changed;
            out += std::string("\033[") + std::to_string(i + 1) + ";1H" + y + "\033[K";
            io_stats().lines_saved += 0;
        } else io_stats().lines_saved += 1;
    }
    io_stats().frames += 1;
    return out;
}

std::string decstbm(int top, int bottom) {
    return std::string("\033[") + std::to_string(top) + ";" + std::to_string(bottom) + "r";
}

std::string scroll_shift(const std::string& prev, const std::vector<std::string>& lines, bool down) {
    auto a = split_lines(prev);
    if (a.empty() || lines.empty()) return "";
    std::string out = decstbm(1, (int)std::max(a.size(), lines.size()));
    size_t common = 0;
    while (common < a.size() && common < lines.size() && a[common] == lines[common]) ++common;
    if (common >= lines.size()) { io_stats().scroll_ops += 0; return ""; }
    out += std::string(down ? "\033[" : "\033[") + std::to_string(lines.size() - common) + (down ? "T" : "S");
    out += "\033[1;1H";
    for (size_t i = common; i < lines.size(); ++i) out += lines[i] + "\033[K\n";
    io_stats().scroll_ops += 1;
    return out;
}

std::string lower(std::string s) { for (char& c : s) if (c >= 'A' && c <= 'Z') c += 32; return s; }
std::string upper(std::string s) { for (char& c : s) if (c >= 'a' && c <= 'z') c -= 32; return s; }
std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b-1] == ' ' || s[b-1] == '\t' || s[b-1] == '\r' || s[b-1] == '\n')) --b;
    return s.substr(a, b - a);
}
std::string rstrip(const std::string& s, const std::string& chars) {
    size_t b = s.size();
    while (b > 0 && chars.find(s[b-1]) != std::string::npos) --b;
    return s.substr(0, b);
}
std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> out;
    size_t p = 0;
    while (true) {
        size_t q = s.find(sep, p);
        if (q == std::string::npos) { out.push_back(s.substr(p)); break; }
        out.push_back(s.substr(p, q - p));
        p = q + 1;
    }
    return out;
}
std::string replace_all(std::string s, const std::string& a, const std::string& b) {
    if (a.empty()) return s;
    size_t p = 0;
    while ((p = s.find(a, p)) != std::string::npos) { s.replace(p, a.size(), b); p += b.size(); }
    return s;
}

}  // namespace vapor
