// -*- coding: utf-8 -*-
#include "vapor/unicode.hpp"
#include "../third_party/utf8proc.h"
#include "../third_party/utf8.h"
#include <algorithm>
#include <cstring>
#include <iterator>

namespace vapor {

static std::string map_utf8(const std::string& s, unsigned int opts) {
    utf8proc_uint8_t* dst = nullptr;
    utf8proc_ssize_t n = utf8proc_map(
        reinterpret_cast<const utf8proc_uint8_t*>(s.data()),
        (utf8proc_ssize_t)s.size(), &dst, opts);
    if (n < 0 || !dst) return s;
    std::string out(reinterpret_cast<const char*>(dst), (size_t)n);
    free(dst);
    return out;
}

std::string normalize(const std::string& s, const std::string& form) {
    unsigned int o = UTF8PROC_STABLE;
    std::string f = form;
    std::transform(f.begin(), f.end(), f.begin(), [](unsigned char c){ return (char)std::toupper(c); });
    if (f == "NFD") o |= UTF8PROC_DECOMPOSE;
    else if (f == "NFKC") o |= UTF8PROC_COMPOSE | UTF8PROC_COMPAT;
    else if (f == "NFKD") o |= UTF8PROC_DECOMPOSE | UTF8PROC_COMPAT;
    else o |= UTF8PROC_COMPOSE;                 // NFC
    return map_utf8(s, o);
}
std::string casefold(const std::string& s) {
    return map_utf8(s, UTF8PROC_STABLE | UTF8PROC_CASEFOLD | UTF8PROC_COMPOSE);
}
std::string to_upper_utf8(const std::string& s) {
    std::string out;
    for (uint32_t cp : codepoints(s)) {
        uint8_t buf[4];
        auto n = utf8proc_encode_char(utf8proc_toupper((utf8proc_int32_t)cp), buf);
        out.append(reinterpret_cast<const char*>(buf), (size_t)n);
    }
    return out;
}
std::string to_lower_utf8(const std::string& s) {
    std::string out;
    for (uint32_t cp : codepoints(s)) {
        uint8_t buf[4];
        auto n = utf8proc_encode_char(utf8proc_tolower((utf8proc_int32_t)cp), buf);
        out.append(reinterpret_cast<const char*>(buf), (size_t)n);
    }
    return out;
}

bool is_valid_utf8(const std::string& s) { return utf8::is_valid(s.begin(), s.end()); }
size_t unicode_len(const std::string& s) {
    if (!is_valid_utf8(s)) return s.size();
    return (size_t)utf8::distance(s.begin(), s.end());
}
std::vector<uint32_t> codepoints(const std::string& s) {
    std::vector<uint32_t> out;
    const uint8_t* p = reinterpret_cast<const uint8_t*>(s.data());
    size_t left = s.size();
    while (left > 0) {
        utf8proc_int32_t cp = 0;
        utf8proc_ssize_t n = utf8proc_iterate(p, (utf8proc_ssize_t)left, &cp);
        if (n <= 0) { cp = *p; n = 1; }
        out.push_back((uint32_t)cp);
        p += n; left -= (size_t)n;
    }
    return out;
}
std::vector<std::string> graphemes(const std::string& s) {
    // CHARBOUND 在每个字素簇起始插入 0xFF 标记
    std::string marked = map_utf8(s, UTF8PROC_STABLE | UTF8PROC_CHARBOUND);
    std::vector<std::string> out;
    std::string cur;
    for (unsigned char c : marked) {
        if (c == 0xff && !cur.empty()) { out.push_back(cur); cur.clear(); }
        else cur += (char)c;
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}
int char_width(uint32_t cp) {
    int w = utf8proc_charwidth((utf8proc_int32_t)cp);
    return w < 0 ? 1 : w;
}
std::u16string utf8_to_utf16(const std::string& s) {
    if (!is_valid_utf8(s)) return {};
    return utf8::utf8to16(s);
}
std::string utf16_to_utf8(const std::u16string& s) { return utf8::utf16to8(s); }

}  // namespace vapor
