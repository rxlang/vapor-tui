// -*- coding: utf-8 -*-
#include "vapor/value.hpp"
#include <algorithm>
#include <cmath>
#include <sstream>

namespace vapor {

static const VList kEmptyList;
static const VDict kEmptyDict;

double Value::num() const {
    switch (k) {
        case K::Bool: return b ? 1 : 0;
        case K::Int: return double(i);
        case K::Real: return r;
        case K::Str: {
            try { size_t p = 0; double x = std::stod(s, &p); return x; }
            catch (...) { return 0; }
        }
        default: return 0;
    }
}
long long Value::integer() const {
    if (k == K::Int) return i;
    if (k == K::Bool) return b ? 1 : 0;
    if (k == K::Real) return (long long)r;
    if (k == K::Str) { try { return std::stoll(s); } catch (...) { return 0; } }
    return 0;
}
bool Value::truthy() const {
    switch (k) {
        case K::None: return false;
        case K::Bool: return b;
        case K::Int: return i != 0;
        case K::Real: return r != 0;
        case K::Str: return !s.empty();
        case K::List: return a && !a->empty();
        case K::Dict: return d && !d->empty();
        default: return true;
    }
}
size_t Value::len() const {
    switch (k) {
        case K::Str: return s.size();   // 字节数；显示宽度用 util::disp_width
        case K::List: return a ? a->size() : 0;
        case K::Dict: return d ? d->size() : 0;
        default: return 0;
    }
}
std::string py_float_str(double d) {
    if (std::isnan(d)) return "nan";
    if (std::isinf(d)) return d > 0 ? "inf" : "-inf";
    std::ostringstream os;
    os.setf(std::ios::fmtflags(0), std::ios::floatfield);
    os.precision(15);
    os << d;
    std::string s = os.str();
    if (s.find('.') == std::string::npos && s.find('e') == std::string::npos) s += ".0";
    return s;
}
std::string Value::repr() const {
    switch (k) {
        case K::None: return "None";
        case K::Bool: return b ? "True" : "False";
        case K::Int: return std::to_string(i);
        case K::Real: return py_float_str(r);
        case K::Str: {
            std::string o = "'";
            for (char c : s) {
                if (c == '\'') o += "\\'";
                else if (c == '\\') o += "\\\\";
                else if (c == '\n') o += "\\n";
                else o += c;
            }
            return o + "'";
        }
        case K::List: {
            std::string o = "[";
            if (a) for (size_t j = 0; j < a->size(); ++j) {
                if (j) o += ", ";
                o += (*a)[j].repr();
            }
            return o + "]";
        }
        case K::Dict: {
            std::string o = "{";
            if (d) {
                bool first = true;
                for (auto& kv : *d) {
                    if (!first) o += ", ";
                    first = false;
                    o += Value(kv.first).repr() + ": " + kv.second.repr();
                }
            }
            return o + "}";
        }
        default: return "<function>";
    }
}
std::string Value::str() const {
    if (k == K::Str) return s;
    return repr();
}
std::string Value::type_name() const {
    switch (k) {
        case K::None: return "NoneType";
        case K::Bool: return "bool";
        case K::Int: return "int";
        case K::Real: return "float";
        case K::Str: return "str";
        case K::List: return "list";
        case K::Dict: return "dict";
        default: return "function";
    }
}
bool Value::eq(const Value& o) const {
    if (is_num() && o.is_num()) return num() == o.num();
    if (k != o.k) return false;
    switch (k) {
        case K::None: return true;
        case K::Bool: return b == o.b;
        case K::Int: return i == o.i;
        case K::Real: return r == o.r;
        case K::Str: return s == o.s;
        case K::List: {
            auto& x = items(); auto& y = o.items();
            if (x.size() != y.size()) return false;
            for (size_t j = 0; j < x.size(); ++j) if (!x[j].eq(y[j])) return false;
            return true;
        }
        case K::Dict: {
            auto& x = fields(); auto& y = o.fields();
            if (x.size() != y.size()) return false;
            for (auto& kv : x) { auto it = y.find(kv.first); if (it == y.end() || !it->second.eq(kv.second)) return false; }
            return true;
        }
        default: return f == o.f;
    }
}
bool Value::contains(const Value& o) const {
    if (k == K::List) {
        for (auto& v : items()) if (v.eq(o)) return true;
        return false;
    }
    if (k == K::Dict) return d && d->count(o.str());
    if (k == K::Str) return s.find(o.str()) != std::string::npos;
    return false;
}
const VList& Value::items() const { return a ? *a : kEmptyList; }
const VDict& Value::fields() const { return d ? *d : kEmptyDict; }
VList& Value::items_mut() { if (!a) { k = K::List; a = std::make_shared<VList>(); } return *a; }
VDict& Value::fields_mut() { if (!d) { k = K::Dict; d = std::make_shared<VDict>(); } return *d; }
VList Value::iterable() const {
    if (k == K::List) return items();
    if (k == K::Dict) {
        VList o;
        for (auto& kv : fields()) o.push_back(Value(kv.first));
        return o;
    }
    if (k == K::Str) {
        VList o;
        // 按 UTF-8 码点拆字符
        for (size_t j = 0; j < s.size();) {
            unsigned char c = (unsigned char)s[j];
            size_t n = c < 0x80 ? 1 : (c < 0xE0 ? 2 : (c < 0xF0 ? 3 : 4));
            n = std::min(n, s.size() - j);
            o.push_back(Value(s.substr(j, n)));
            j += n;
        }
        return o;
    }
    return {};
}
Value Value::at(const Value& idx) const {
    if (k == K::List) {
        long long n = idx.integer();
        auto& v = items();
        if (n < 0) n += (long long)v.size();
        if (n < 0 || n >= (long long)v.size()) return Value();
        return v[(size_t)n];
    }
    if (k == K::Dict) {
        auto it = d ? d->find(idx.str()) : kEmptyDict.end();
        return it == kEmptyDict.end() ? Value() : it->second;
    }
    if (k == K::Str) {
        VList ch = iterable();
        long long n = idx.integer();
        if (n < 0) n += (long long)ch.size();
        if (n < 0 || n >= (long long)ch.size()) return Value();
        return ch[(size_t)n];
    }
    return Value();
}
Value Value::attr(const std::string& key) const {
    if (k == K::Dict) {
        auto it = d ? d->find(key) : kEmptyDict.end();
        if (it != kEmptyDict.end()) return it->second;
    }
    // 字符串 / 列表方法：返回可调用对象，调用时在 expr.cpp 里分派
    if (k == K::Str || k == K::List || k == K::Dict) {
        return Value::fn([self = *this, key](std::vector<Value> args) -> Value {
            return Value();  // 由 expr::call_method 接管，见 expr.cpp
        });
    }
    return Value();
}

Value vint(const Value& v) {
    if (v.k == Value::K::Str) { try { return Value(std::stoll(v.s)); } catch (...) { return Value(0); } }
    return Value(v.integer());
}
Value vreal(const Value& v) {
    if (v.k == Value::K::Str) { try { return Value(std::stod(v.s)); } catch (...) { return Value(0.0); } }
    return Value(v.num());
}
Value vstr(const Value& v) { return Value(v.str()); }
Value vlen(const Value& v) { return Value((long long)v.len()); }

}  // namespace vapor
