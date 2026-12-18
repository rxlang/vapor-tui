// -*- coding: utf-8 -*-
// Vapor C++ — json_ir.hpp
// 基于 nlohmann/json 单头文件：Value <-> JSON / CBOR / MessagePack、.or IR 编解码。
#pragma once
#include "vapor/value.hpp"
#include <string>
#include <vector>

namespace vapor {

// Value ↔ JSON（语义对齐 Python 的 json.dumps/loads，键为字符串）
Value json_loads(const std::string& text);
std::string json_dumps(const Value& v, bool pretty = false, bool ascii = false);

// nlohmann/json 自带的二进制格式（对应 Python 侧的扩展能力）
std::string cbor_encode(const Value& v);
Value cbor_decode(const std::string& bytes);
std::string msgpack_encode(const Value& v);
Value msgpack_decode(const std::string& bytes);
std::string ubjson_encode(const Value& v);
Value ubjson_decode(const std::string& bytes);

// .or 纯数据 IR 编解码（与 Python 版 Vapor.build() 的 JSON 结构逐字段对齐）
// $inject / $sentinel / $vnode / $const 特殊对象；tuple 一律编码为 JSON array。
Value or_decode(const Value& v);
Value or_encode(const Value& v);

// 字符串↔二进制负载
std::string b64_encode(const std::string& bytes);
std::string b64_decode(const std::string& text);
std::string sha256_hex(const std::string& data);

}  // namespace vapor
