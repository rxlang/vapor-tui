// -*- coding: utf-8 -*-
// Vapor C++ — unicode.hpp
// 基于 utf8proc + utf8cpp 单头/轻量库：归一化、码点、字素、大小写与显示宽度。
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace vapor {

// Unicode 归一化：NFC / NFD / NFKC / NFKD（默认 NFC）
std::string normalize(const std::string& s, const std::string& form = "NFC");
std::string casefold(const std::string& s);
std::string to_upper_utf8(const std::string& s);
std::string to_lower_utf8(const std::string& s);

bool is_valid_utf8(const std::string& s);
size_t unicode_len(const std::string& s);                 // 码点数（Python len(str)）
std::vector<uint32_t> codepoints(const std::string& s);
std::vector<std::string> graphemes(const std::string& s);  // 字素簇
int char_width(uint32_t cp);                            // 0/1/2
std::u16string utf8_to_utf16(const std::string& s);
std::string utf16_to_utf8(const std::u16string& s);

}  // namespace vapor
