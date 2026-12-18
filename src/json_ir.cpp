// -*- coding: utf-8 -*-
#include "vapor/json_ir.hpp"
#include "../third_party/json.hpp"
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <sstream>

using nlohmann::json;

namespace vapor {

static json to_json(const Value& v) {
    switch (v.k) {
        case Value::K::None: return nullptr;
        case Value::K::Bool: return v.b;
        case Value::K::Int:  return v.i;
        case Value::K::Real: return v.r;
        case Value::K::Str:  return v.s;
        case Value::K::List: {
            json a = json::array();
            for (auto& x : v.items()) a.push_back(to_json(x));
            return a;
        }
        case Value::K::Dict: {
            json o = json::object();
            for (auto& kv : v.fields()) o[kv.first] = to_json(kv.second);
            return o;
        }
        case Value::K::Callable: return nullptr;
    }
    return nullptr;
}

static Value from_json(const json& j) {
    if (j.is_null()) return Value();
    if (j.is_boolean()) return Value(j.get<bool>());
    if (j.is_number_integer()) return Value((long long)j.get<int64_t>());
    if (j.is_number_unsigned()) return Value((long long)j.get<uint64_t>());
    if (j.is_number_float()) return Value(j.get<double>());
    if (j.is_string()) return Value(j.get<std::string>());
    if (j.is_array()) {
        VList a;
        for (auto& x : j) a.push_back(from_json(x));
        return Value::list(std::move(a));
    }
    if (j.is_object()) {
        VDict d;
        for (auto it = j.begin(); it != j.end(); ++it) d[it.key()] = from_json(it.value());
        return Value::dict(std::move(d));
    }
    return Value();
}

Value json_loads(const std::string& text) {
    try { return from_json(json::parse(text)); }
    catch (...) { return Value(); }
}
std::string json_dumps(const Value& v, bool pretty, bool ascii) {
    json j = to_json(v);
    return j.dump(pretty ? 2 : -1, ' ', ascii, json::error_handler_t::replace);
}

std::string cbor_encode(const Value& v) {
    auto vec = json::to_cbor(to_json(v));
    return std::string(vec.begin(), vec.end());
}
Value cbor_decode(const std::string& bytes) {
    try {
        return from_json(json::from_cbor(std::vector<uint8_t>(bytes.begin(), bytes.end())));
    } catch (...) { return Value(); }
}
std::string msgpack_encode(const Value& v) {
    auto vec = json::to_msgpack(to_json(v));
    return std::string(vec.begin(), vec.end());
}
Value msgpack_decode(const std::string& bytes) {
    try {
        return from_json(json::from_msgpack(std::vector<uint8_t>(bytes.begin(), bytes.end())));
    } catch (...) { return Value(); }
}
std::string ubjson_encode(const Value& v) {
    auto vec = json::to_ubjson(to_json(v));
    return std::string(vec.begin(), vec.end());
}
Value ubjson_decode(const std::string& bytes) {
    try {
        return from_json(json::from_ubjson(std::vector<uint8_t>(bytes.begin(), bytes.end())));
    } catch (...) { return Value(); }
}

// ---- .or IR 纯数据编解码（与 Python _or_enc/_or_dec 同构） -----------------
// Python 的 tuple 编码为 JSON array；这里两侧都用 Value::list 表达。
Value or_decode(const Value& v) {
    if (v.k == Value::K::List) {
        VList out;
        for (auto& x : v.items()) out.push_back(or_decode(x));
        return Value::list(std::move(out));
    }
    if (v.k == Value::K::Dict) {
        const VDict& d = v.fields();
        // 特殊对象保留为常规 dict，但规范字段名，便于运行期识别
        VDict out;
        for (auto& kv : d) out[kv.first] = or_decode(kv.second);
        return Value::dict(std::move(out));
    }
    return v;
}
Value or_encode(const Value& v) { return or_decode(v); }

// ---- base64 ---------------------------------------------------------------
static const char* kB64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
std::string b64_encode(const std::string& s) {
    std::string out;
    size_t i = 0;
    while (i + 2 < s.size()) {
        uint32_t n = ((uint8_t)s[i] << 16) | ((uint8_t)s[i + 1] << 8) | (uint8_t)s[i + 2];
        out += kB64[(n >> 18) & 63]; out += kB64[(n >> 12) & 63];
        out += kB64[(n >> 6) & 63];  out += kB64[n & 63];
        i += 3;
    }
    size_t rem = s.size() - i;
    if (rem == 1) {
        uint32_t n = (uint8_t)s[i] << 16;
        out += kB64[(n >> 18) & 63]; out += kB64[(n >> 12) & 63]; out += "==";
    } else if (rem == 2) {
        uint32_t n = ((uint8_t)s[i] << 16) | ((uint8_t)s[i + 1] << 8);
        out += kB64[(n >> 18) & 63]; out += kB64[(n >> 12) & 63];
        out += kB64[(n >> 6) & 63]; out += "=";
    }
    return out;
}
std::string b64_decode(const std::string& s) {
    std::string out;
    int acc = 0, bits = 0;
    for (unsigned char c : s) {
        if (c == '=') break;
        const char* p = std::strchr(kB64, c);
        if (!p) continue;
        acc = (acc << 6) | (int)(p - kB64);
        bits += 6;
        if (bits >= 8) { bits -= 8; out += (char)((acc >> bits) & 0xff); }
    }
    return out;
}

// ---- SHA-256（RFC 6234 紧凑实现，用于与 Python hashlib.sha256 对齐） --------
namespace {
inline uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
const uint32_t K256[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
}
std::string sha256_hex(const std::string& data) {
    uint32_t h[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
                     0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    std::vector<uint8_t> msg(data.begin(), data.end());
    uint64_t bitlen = (uint64_t)msg.size() * 8;
    msg.push_back(0x80);
    while (msg.size() % 64 != 56) msg.push_back(0);
    for (int i = 7; i >= 0; --i) msg.push_back((uint8_t)(bitlen >> (i * 8)));
    for (size_t off = 0; off < msg.size(); off += 64) {
        uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = ((uint32_t)msg[off + 4*i] << 24) | ((uint32_t)msg[off + 4*i+1] << 16) |
                   ((uint32_t)msg[off + 4*i+2] << 8) | (uint32_t)msg[off + 4*i+3];
        for (int i = 16; i < 64; ++i) {
            uint32_t s0 = rotr(w[i-15],7) ^ rotr(w[i-15],18) ^ (w[i-15] >> 3);
            uint32_t s1 = rotr(w[i-2],17) ^ rotr(w[i-2],19) ^ (w[i-2] >> 10);
            w[i] = w[i-16] + s0 + w[i-7] + s1;
        }
        uint32_t a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],hh=h[7];
        for (int i = 0; i < 64; ++i) {
            uint32_t S1 = rotr(e,6) ^ rotr(e,11) ^ rotr(e,25);
            uint32_t ch = (e & f) ^ (~e & g);
            uint32_t t1 = hh + S1 + ch + K256[i] + w[i];
            uint32_t S0 = rotr(a,2) ^ rotr(a,13) ^ rotr(a,22);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = S0 + maj;
            hh=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
        }
        h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d; h[4]+=e; h[5]+=f; h[6]+=g; h[7]+=hh;
    }
    std::ostringstream os;
    os << std::hex << std::setfill('0');
    for (uint32_t x : h) os << std::setw(8) << x;
    return os.str();
}

}  // namespace vapor
