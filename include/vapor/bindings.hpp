// -*- coding: utf-8 -*-
// Vapor C++ — bindings.hpp
// 对应 Vapor/_bindings.py：唯一对外耦合点，纯数据注入，不是 import 依赖。
#pragma once
#include "vapor/value.hpp"
#include <string>
#include <vector>

namespace vapor {

struct Bindings {
    VDict B;
    static const std::vector<std::string>& external();
    Bindings();
    VDict& configure(const VDict& objects);
    Value get(const std::string& name, const Value& dflt = Value()) const;
    VDict clear();
};
Bindings& bindings();
VDict configure(const VDict& objects = {});
Value get(const std::string& name, const Value& dflt = Value());

inline constexpr const char* VAPOR_VERSION = "5.2.0";

}  // namespace vapor
