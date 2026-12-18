// -*- coding: utf-8 -*-
// Vapor C++ — size.hpp
// 对应 parts/30_size.py：Size / resize
#pragma once
#include "vapor/value.hpp"
#include <string>
#include <vector>

namespace vapor {

struct Size {
    int width = 80, height = 24, length = 24;
    Size() = default;
    Size(int w, int h) : width(w > 0 ? w : 80), height(h > 0 ? h : 24), length(h > 0 ? h : 24) {}
    Size(int w, int h, int l) : width(w > 0 ? w : 80), height(h > 0 ? h : 24), length(l > 0 ? l : h) {}
    int w() const { return width; }
    int h() const { return height; }
    int l() const { return length; }
    int cols() const { return width; }
    int columns() const { return width; }
    int rows() const { return height; }
    int lines() const { return height; }
    int content() const { return length; }
    int depth() const { return length; }
    int area() const { return width * height; }
    int volume() const { return length * height * width; }
    std::vector<int> pair() const { return {width, height}; }
    std::vector<int> triple() const { return {length, height, width}; }
    Value as_dict() const;
    std::string repr() const;
    std::string str() const;
    bool operator==(const Size& o) const {
        return width == o.width && height == o.height && length == o.length;
    }
    bool operator!=(const Size& o) const { return !(*this == o); }
    Size operator*(int n) const { return Size(width*n, height*n, length*n); }
    Size operator*(const Size& o) const { return Size(width*o.width, height*o.height, length*o.length); }
    int operator[](int i) const { return i == 0 ? width : height; }
};

}  // namespace vapor
