// -*- coding: utf-8 -*-
#include "vapor/size.hpp"
#include <sstream>

namespace vapor {

Value Size::as_dict() const {
    return Value::dict({{"width", Value(width)}, {"height", Value(height)},
        {"length", Value(length)}, {"cols", Value(width)}, {"rows", Value(height)},
        {"area", Value(area())}, {"volume", Value(volume())}});
}
std::string Size::repr() const {
    return "Size(width=" + std::to_string(width) + ", height=" + std::to_string(height) +
           ", length=" + std::to_string(length) + ")";
}
std::string Size::str() const {
    return std::to_string(width) + "x" + std::to_string(height) +
           " (length=" + std::to_string(length) + ")";
}

}  // namespace vapor
