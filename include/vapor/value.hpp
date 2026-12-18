// -*- coding: utf-8 -*-
// Vapor C++ — value.hpp
// 对应 Python 侧的动态值（None/bool/int/float/str/list/dict/callable）。
// 模板表达式、State、_eval、组件属性全部统一走 Value。
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace vapor {

struct Value;
using VList = std::vector<Value>;
using VDict = std::map<std::string, Value>;
using VFn = std::function<Value(std::vector<Value>)>;

struct Value {
    enum class K { None, Bool, Int, Real, Str, List, Dict, Callable };
    K k = K::None;
    bool b = false;
    long long i = 0;
    double r = 0;
    std::string s;
    std::shared_ptr<VList> a;
    std::shared_ptr<VDict> d;
    std::shared_ptr<VFn> f;

    Value() = default;
    Value(std::nullptr_t) {}
    Value(bool v) : k(K::Bool), b(v) {}
    Value(int v) : k(K::Int), i(v) {}
    Value(long v) : k(K::Int), i(v) {}
    Value(long long v) : k(K::Int), i(v) {}
    Value(double v) : k(K::Real), r(v) {}
    Value(const char* v) : k(K::Str), s(v) {}
    Value(std::string v) : k(K::Str), s(std::move(v)) {}
    Value(std::shared_ptr<VList> v) : k(K::List), a(std::move(v)) {}
    Value(std::shared_ptr<VDict> v) : k(K::Dict), d(std::move(v)) {}
    Value(VFn v) : k(K::Callable), f(std::make_shared<VFn>(std::move(v))) {}

    static Value none() { return Value(); }
    static Value list(VList v = {}) { return Value(std::make_shared<VList>(std::move(v))); }
    static Value dict(VDict v = {}) { return Value(std::make_shared<VDict>(std::move(v))); }
    static Value fn(VFn v) { return Value(std::move(v)); }

    bool is_none() const { return k == K::None; }
    bool is_num() const { return k == K::Int || k == K::Real || k == K::Bool; }
    double num() const;
    long long integer() const;
    bool truthy() const;
    size_t len() const;
    std::string str() const;     // Python str()
    std::string repr() const;    // Python repr()
    std::string type_name() const;
    bool eq(const Value& o) const;
    bool contains(const Value& o) const;
    Value at(const Value& idx) const;          // 下标 / 字典键
    Value attr(const std::string& key) const;  // 属性 / 字典键 / 字符串方法
    const VList& items() const;
    const VDict& fields() const;
    VList& items_mut();
    VDict& fields_mut();
    VList iterable() const;                    // list / dict(keys) / str(chars) / None->[]
};

// 内建标量转换
Value vint(const Value& v);
Value vreal(const Value& v);
Value vstr(const Value& v);
Value vlen(const Value& v);
std::string py_float_str(double d);

// 表达式上下文：名字 -> Value
using Ctx = std::map<std::string, Value>;

}  // namespace vapor
