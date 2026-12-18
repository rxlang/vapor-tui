// -*- coding: utf-8 -*-
#include "vapor/numeric.hpp"
#include "../third_party/exprtk.hpp"
#include <cmath>
#include <limits>

namespace vapor {

using symbol_table_t = exprtk::symbol_table<double>;
using expression_t = exprtk::expression<double>;
using parser_t = exprtk::parser<double>;

static double eval_impl(const std::string& expr, const std::map<std::string, double>& vars,
                        bool* ok = nullptr) {
    std::map<std::string, double> local = vars;
    symbol_table_t st;
    for (auto& kv : local) st.add_variable(kv.first, kv.second);
    st.add_constants();
    expression_t e;
    e.register_symbol_table(st);
    parser_t p;
    if (!p.compile(expr, e)) {
        if (ok) *ok = false;
        return std::numeric_limits<double>::quiet_NaN();
    }
    double v = e.value();
    if (ok) *ok = std::isfinite(v) || std::isnan(v);
    return v;
}

double numeric_eval(const std::string& expr, const std::map<std::string, double>& vars) {
    return eval_impl(expr, vars);
}
bool numeric_valid(const std::string& expr) {
    std::map<std::string, double> vars;
    for (auto& k : {"x", "y", "z", "w", "n", "a", "b", "c"}) vars[k] = 0.0;
    bool ok = false;
    eval_impl(expr, vars, &ok);
    return ok;
}
Value numeric_value(const std::string& expr, const Ctx& ctx) {
    std::map<std::string, double> vars;
    for (auto& kv : ctx)
        if (kv.second.is_num() || kv.second.k == Value::K::Str) {
            bool numeric = kv.second.is_num();
            if (kv.second.k == Value::K::Str) {
                try { size_t used = 0; std::stod(kv.second.s, &used); numeric = used == kv.second.s.size(); }
                catch (...) { numeric = false; }
            }
            if (numeric) vars[kv.first] = kv.second.num();
        }
    bool ok = false;
    double v = eval_impl(expr, vars, &ok);
    if (!ok || std::isnan(v)) return Value();
    return Value(v);
}

}  // namespace vapor
