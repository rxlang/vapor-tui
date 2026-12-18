// -*- coding: utf-8 -*-
#include "vapor/expr.hpp"
#include "vapor/r13_ext.hpp"
#include "vapor/expr_ext.hpp"
#include "vapor/color.hpp"
#include "vapor/host.hpp"
#include "vapor/numeric.hpp"
#include "vapor/tty.hpp"
#include "vapor/util.hpp"
#include <algorithm>
#include <cmath>
#include <set>
#include <sstream>
#include <stdexcept>

namespace vapor {

// ---------------------------------------------------------------------------
// 词法
// ---------------------------------------------------------------------------
namespace {

struct Tok {
    enum class T { End, Num, Str, Name, Op } t = T::End;
    std::string s;
};

std::vector<Tok> lex(const std::string& src) {
    std::vector<Tok> out;
    size_t i = 0;
    auto isname = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || (unsigned char)c >= 0x80; };
    auto isnum = [](char c) { return c >= '0' && c <= '9'; };
    while (i < src.size()) {
        char c = src[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') { ++i; continue; }
        if (isnum(c) || (c == '.' && i + 1 < src.size() && isnum(src[i+1]))) {
            size_t j = i;
            while (j < src.size() && (isnum(src[j]) || src[j] == '.')) ++j;
            out.push_back({Tok::T::Num, src.substr(i, j-i)});
            i = j; continue;
        }
        if (c == '\'' || c == '"') {
            char q = c; ++i;
            std::string s;
            while (i < src.size() && src[i] != q) {
                if (src[i] == '\\' && i + 1 < src.size()) {
                    ++i;
                    char e = src[i];
                    if (e == 'n') s += '\n';
                    else if (e == 't') s += '\t';
                    else if (e == 'r') s += '\r';
                    else s += e;
                } else s += src[i];
                ++i;
            }
            if (i < src.size()) ++i;
            out.push_back({Tok::T::Str, s});
            continue;
        }
        if (isname(c)) {
            size_t j = i;
            while (j < src.size() && (isname(src[j]) || isnum(src[j]))) ++j;
            out.push_back({Tok::T::Name, src.substr(i, j-i)});
            i = j; continue;
        }
        std::string op(1, c);
        if (i + 1 < src.size()) {
            std::string two = src.substr(i, 2);
            if (two == "==" || two == "!=" || two == "<=" || two == ">=" ||
                two == "//" || two == "**" || two == "->") op = two;
        }
        out.push_back({Tok::T::Op, op});
        i += op.size();
    }
    out.push_back({Tok::T::End, ""});
    return out;
}

Value call_method(Value self, const std::string& m, std::vector<Value> args);

class Parser {
public:
    Parser(std::vector<Tok> toks, Ctx& ctx) : t_(std::move(toks)), ctx_(ctx) {}
    Value run() { Value v = ternary(); return v; }
private:
    std::vector<Tok> t_;
    size_t p_ = 0;
    Ctx& ctx_;
    const Tok& cur() const { return t_[p_]; }
    bool op(const std::string& s) const { return cur().t == Tok::T::Op && cur().s == s; }
    bool name(const std::string& s) const { return cur().t == Tok::T::Name && cur().s == s; }
    bool eat_op(const std::string& s) { if (op(s)) { ++p_; return true; } return false; }
    bool eat_name(const std::string& s) { if (name(s)) { ++p_; return true; } return false; }
    std::string take_name() { std::string s = cur().s; ++p_; return s; }
    void expect_op(const std::string& s) { if (!eat_op(s)) throw std::runtime_error("expected '" + s + "'"); }

    Value ternary() {
        Value v = or_();
        if (eat_name("if")) {
            Value c = or_();
            if (!eat_name("else")) throw std::runtime_error("expected else");
            Value b = ternary();
            return c.truthy() ? v : b;
        }
        return v;
    }
    Value or_() {
        Value v = and_();
        while (eat_name("or")) { Value r = and_(); if (!v.truthy()) v = r; }
        return v;
    }
    Value and_() {
        Value v = not_();
        while (eat_name("and")) { Value r = not_(); if (v.truthy()) v = r; }
        return v;
    }
    Value not_() {
        if (eat_name("not")) return Value(!not_().truthy());
        return cmp();
    }
    Value cmp() {
        Value a = add();
        while (true) {
            std::string o;
            if (op("==") || op("!=") || op("<") || op(">") || op("<=") || op(">=")) o = cur().s, ++p_;
            else if (name("in")) o = "in", ++p_;
            else if (name("is")) { ++p_; bool neg = eat_name("not"); Value b = add();
                a = Value(neg ? !a.eq(b) : a.eq(b)); continue; }
            else if (name("not") && p_ + 1 < t_.size() && t_[p_+1].t == Tok::T::Name && t_[p_+1].s == "in") {
                p_ += 2; Value b = add(); a = Value(!b.contains(a)); continue;
            } else break;
            Value b = add();
            bool r = false;
            if (o == "==") r = a.eq(b);
            else if (o == "!=") r = !a.eq(b);
            else if (o == "in") r = b.contains(a);
            else {
                double x = a.is_num() ? a.num() : 0, y = b.is_num() ? b.num() : 0;
                bool numcmp = a.is_num() && b.is_num();
                if (!numcmp) {
                    std::string x2 = a.str(), y2 = b.str();
                    if (o == "<") r = x2 < y2; else if (o == ">") r = x2 > y2;
                    else if (o == "<=") r = x2 <= y2; else r = x2 >= y2;
                } else {
                    if (o == "<") r = x < y; else if (o == ">") r = x > y;
                    else if (o == "<=") r = x <= y; else r = x >= y;
                }
            }
            a = Value(r);
        }
        return a;
    }
    static Value num_of(double x, bool want_int) { return want_int ? Value((long long)x) : Value(x); }
    Value add() {
        Value a = mul();
        while (op("+") || op("-")) {
            std::string o = cur().s; ++p_;
            Value b = mul();
            if (o == "+") {
                if (a.k == Value::K::Str && b.k == Value::K::Str) a = Value(a.s + b.s);
                else if (a.k == Value::K::List && b.k == Value::K::List) {
                    VList v = a.items(); v.insert(v.end(), b.items().begin(), b.items().end());
                    a = Value::list(std::move(v));
                } else if (a.is_num() && b.is_num()) {
                    bool ii = a.k == Value::K::Int && b.k == Value::K::Int;
                    a = num_of(a.num() + b.num(), ii);
                } else a = Value(a.str() + b.str());
            } else {
                bool ii = a.k == Value::K::Int && b.k == Value::K::Int;
                a = num_of(a.num() - b.num(), ii);
            }
        }
        return a;
    }
    Value mul() {
        Value a = unary();
        while (op("*") || op("/") || op("//") || op("%") || op("**")) {
            std::string o = cur().s; ++p_;
            Value b = unary();
            if (o == "*") {
                if (a.k == Value::K::Str && b.is_num()) { a = Value(repeat(a.s, (int)b.integer())); continue; }
                if (a.k == Value::K::List && b.is_num()) { VList v; for (int j = 0; j < (int)b.integer(); ++j) for (auto& x : a.items()) v.push_back(x); a = Value::list(v); continue; }
                bool ii = a.k == Value::K::Int && b.k == Value::K::Int;
                a = num_of(a.num() * b.num(), ii);
            } else {
                double y = b.num();
                if (y == 0) throw std::runtime_error("division by zero");
                double x = a.num() / y;
                if (o == "//") x = std::floor(x);
                else if (o == "%") x = a.num() - std::floor(a.num()/y)*y;
                else if (o == "**") x = std::pow(a.num(), y);
                bool ii = o == "//" && a.k == Value::K::Int && b.k == Value::K::Int;
                a = num_of(x, ii);
            }
        }
        return a;
    }
    Value unary() {
        if (eat_op("-")) { Value v = unary(); return v.k == Value::K::Int ? Value(-v.i) : Value(-v.num()); }
        if (eat_op("+")) return unary();
        return postfix();
    }
    Value postfix() {
        Value v = primary();
        while (true) {
            if (eat_op(".")) {
                if (cur().t != Tok::T::Name) throw std::runtime_error("expected attribute");
                v = attr_of(v, take_name());
                continue;
            }
            if (eat_op("[")) {
                Value idx = ternary();
                expect_op("]");
                v = v.at(idx);
                continue;
            }
            if (eat_op("(")) {
                std::vector<Value> args;
                if (!op(")")) {
                    do { args.push_back(ternary()); } while (eat_op(","));
                }
                expect_op(")");
                v = call_value(v, std::move(args));
                continue;
            }
            break;
        }
        return v;
    }
    Value primary() {
        const Tok& t = cur();
        if (t.t == Tok::T::Num) {
            ++p_;
            if (t.s.find('.') != std::string::npos) return Value(std::stod(t.s));
            return Value((long long)std::stoll(t.s));
        }
        if (t.t == Tok::T::Str) { ++p_; return Value(t.s); }
        if (t.t == Tok::T::Name) {
            ++p_;
            if (t.s == "True" || t.s == "true") return Value(true);
            if (t.s == "False" || t.s == "false") return Value(false);
            if (t.s == "None" || t.s == "none" || t.s == "null") return Value();
            auto it = ctx_.find(t.s);
            if (it != ctx_.end()) return it->second;
            return Value();                       // 未定义名字 → None（与宽松模板一致）
        }
        if (eat_op("(")) {
            Value v = ternary();
            if (eat_op(",")) {
                VList a{v};
                while (!op(")")) { a.push_back(ternary()); if (!eat_op(",")) break; }
                v = Value::list(std::move(a));
            }
            expect_op(")");
            return v;
        }
        if (eat_op("[")) {
            VList a;
            if (!op("]")) do { a.push_back(ternary()); } while (eat_op(","));
            expect_op("]");
            return Value::list(std::move(a));
        }
        if (eat_op("{")) {
            VDict d;
            if (!op("}")) {
                do {
                    Value k = ternary();
                    expect_op(":");
                    d[k.str()] = ternary();
                } while (eat_op(","));
            }
            expect_op("}");
            return Value::dict(std::move(d));
        }
        throw std::runtime_error("unexpected token '" + t.s + "'");
    }
};

Value call_method(Value self, const std::string& m, std::vector<Value> args) {
    auto arg = [&args](size_t i) -> Value { return i < args.size() ? args[i] : Value(); };
    if (self.k == Value::K::Str) {
        const std::string& s = self.s;
        if (m == "upper") return Value(upper(s));
        if (m == "lower") return Value(lower(s));
        if (m == "strip") return Value(trim(s));
        if (m == "lstrip" || m == "rstrip") return Value(trim(s));
        if (m == "title") { std::string o = s; bool up = true; for (char& c : o) { if (c==' '){up=true;continue;} if (up && c>='a'&&c<='z') c-=32; up=false; } return Value(o); }
        if (m == "capitalize") { std::string o = lower(s); if (!o.empty() && o[0]>='a'&&o[0]<='z') o[0]-=32; return Value(o); }
        if (m == "split") {
            VList o;
            if (args.empty()) { for (auto& w : split(s, ' ')) if (!w.empty()) o.push_back(Value(w)); }
            else { auto ps = split(s, arg(0).str().empty() ? ' ' : arg(0).str()[0]); for (auto& w : ps) o.push_back(Value(w)); }
            return Value::list(std::move(o));
        }
        if (m == "join") {
            std::string o; auto& a = arg(0).items();
            for (size_t j = 0; j < a.size(); ++j) { if (j) o += s; o += a[j].str(); }
            return Value(o);
        }
        if (m == "replace") return Value(replace_all(s, arg(0).str(), arg(1).str()));
        if (m == "startswith") return Value(s.rfind(arg(0).str(), 0) == 0);
        if (m == "endswith") { std::string x = arg(0).str(); return Value(s.size() >= x.size() && s.compare(s.size()-x.size(), x.size(), x) == 0); }
        if (m == "count") return Value((long long)std::count(s.begin(), s.end(), arg(0).str().empty() ? '\0' : arg(0).str()[0]));
        if (m == "ljust" || m == "rjust" || m == "center") {
            int n = (int)arg(0).integer(); int d = std::max(0, n - (int)disp_width(s));
            if (m == "ljust") return Value(s + std::string(d, ' '));
            if (m == "rjust") return Value(std::string(d, ' ') + s);
            return Value(std::string(d/2, ' ') + s + std::string(d - d/2, ' '));
        }
        if (m == "format") {
            std::string o = s; size_t k = 0;
            for (auto& a : args) { size_t q = o.find("{}", k); if (q == std::string::npos) break; o.replace(q, 2, a.str()); k = q + a.str().size(); }
            return Value(o);
        }
        if (m == "zfill") { int n = (int)arg(0).integer(); return Value(std::string(std::max(0, n - (int)s.size()), '0') + s); }
    }
    if (self.k == Value::K::List) {
        if (m == "append") { self.items_mut().push_back(arg(0)); return Value(); }
        if (m == "extend") { for (auto& x : arg(0).items()) self.items_mut().push_back(x); return Value(); }
        if (m == "count") { long long n = 0; for (auto& x : self.items()) if (x.eq(arg(0))) ++n; return Value(n); }
        if (m == "index") { auto& a = self.items(); for (size_t j = 0; j < a.size(); ++j) if (a[j].eq(arg(0))) return Value((long long)j); return Value(-1); }
        if (m == "copy") return Value::list(self.items());
        if (m == "reverse") { auto v = self.items(); std::reverse(v.begin(), v.end()); return Value::list(v); }
        if (m == "join") { std::string sep = arg(0).str(); std::string o; auto& a = self.items(); for (size_t j = 0; j < a.size(); ++j) { if (j) o += sep; o += a[j].str(); } return Value(o); }
    }
    if (self.k == Value::K::Dict) {
        if (m == "keys") { VList o; for (auto& kv : self.fields()) o.push_back(Value(kv.first)); return Value::list(o); }
        if (m == "values") { VList o; for (auto& kv : self.fields()) o.push_back(kv.second); return Value::list(o); }
        if (m == "items") { VList o; for (auto& kv : self.fields()) o.push_back(Value::list({Value(kv.first), kv.second})); return Value::list(o); }
        if (m == "get") { auto it = self.fields().find(arg(0).str()); return it == self.fields().end() ? arg(1) : it->second; }
        if (m == "copy") return Value::dict(self.fields());
    }
    return Value();
}

}  // namespace

Value attr_of(const Value& self, const std::string& name) {
    // C ABI 扩展属性钩子优先；未命中再走内建属性规则
    bool handled = false;
    Value extv = ext::attr(self, name, &handled);
    if (handled) return extv;
    if (self.k == Value::K::Dict) {
        auto it = self.fields().find(name);
        if (it != self.fields().end()) return it->second;
    }
    if (self.k == Value::K::Str || self.k == Value::K::List || self.k == Value::K::Dict) {
        return Value::fn([self, name](std::vector<Value> args) { return call_method(self, name, std::move(args)); });
    }
    if (name == "length" || name == "size") return Value((long long)self.len());
    return Value();
}

Value call_value(const Value& fn, std::vector<Value> args) {
    if (fn.k == Value::K::Callable && fn.f) return (*fn.f)(std::move(args));
    throw std::runtime_error("'" + fn.type_name() + "' object is not callable");
}

Value eval(const std::string& expr, Ctx& ctx) {
    if (expr.empty()) return Value("");
    // R13 D2：宿主 parser provider 可完全接管求值
    Value pv;
    if (r13::provider_eval(expr, ctx, pv)) return pv;
    try {
        // 语法扩展（f-string / 切片 / 推导式 / lambda）降级到内建求值器
        std::string ex = r13::syntax_expand(expr);
        if (ex != expr) r13::install_provider_builtins(ctx);
        Parser p(lex(ex), ctx);
        return p.run();
    } catch (const std::exception& e) {
        return Value("<" + std::string(e.what()) + ">");
    }
}
Value eval(const std::string& expr, const Ctx& ctx) {
    Ctx c = ctx;
    return eval(expr, c);
}

static std::set<std::string> builtin_names() {
    static const std::set<std::string> base = {
        "len","str","int","float","bool","abs","round","min","max","sum","range",
        "list","dict","tuple","sorted","reversed","enumerate","zip","any","all",
        "repr","chr","ord","format","t","tr","lang","paint","rgb","x256","col",
        "gradient","clip","pad","C","tty","ui","color","i18n","state","app","True","False","None",
        "vfs","pkg","mpx","debug","host","terminal","time","release","source","registry",
        "packages","commands","fs","math_eval","math_valid"};
    std::set<std::string> s = base;
    for (auto& n : ext::names()) s.insert(n);   // C ABI 扩展名不算 state 依赖
    return s;
}

void install_builtins(Ctx& ctx) {
    // 宿主注入面：未 configure 时由中性默认实现提供 VFS / 包管理 / mpx / 调试
    for (auto& kv : host::api()) if (!ctx.count(kv.first)) ctx[kv.first] = kv.second;
    auto one = [](std::function<Value(const Value&)> f) -> Value {
        return Value::fn([f](std::vector<Value> a) { return f(a.empty() ? Value() : a[0]); });
    };
    ctx["len"] = one([](const Value& v){ return Value((long long)v.len()); });
    ctx["str"] = one([](const Value& v){ return Value(v.str()); });
    ctx["repr"] = one([](const Value& v){ return Value(v.repr()); });
    ctx["int"] = one([](const Value& v){ return vint(v); });
    ctx["float"] = one([](const Value& v){ return vreal(v); });
    ctx["bool"] = one([](const Value& v){ return Value(v.truthy()); });
    ctx["abs"] = one([](const Value& v){ return Value(std::fabs(v.num())); });
    ctx["round"] = Value::fn([](std::vector<Value> a) -> Value {
        double x = a.empty() ? 0 : a[0].num();
        int n = a.size() > 1 ? (int)a[1].integer() : 0;
        double p = std::pow(10, n);
        return n ? Value(std::round(x*p)/p) : Value((long long)std::round(x));
    });
    ctx["min"] = Value::fn([](std::vector<Value> a) -> Value {
        if (a.empty()) return Value();
        auto v = a.size() == 1 ? a[0].items() : a;
        Value best = v.empty() ? Value() : v[0];
        for (auto& x : v) if (x.num() < best.num()) best = x;
        return best;
    });
    ctx["max"] = Value::fn([](std::vector<Value> a) -> Value {
        if (a.empty()) return Value();
        auto v = a.size() == 1 ? a[0].items() : a;
        Value best = v.empty() ? Value() : v[0];
        for (auto& x : v) if (x.num() > best.num()) best = x;
        return best;
    });
    ctx["sum"] = Value::fn([](std::vector<Value> a) -> Value {
        if (a.empty()) return Value(0);
        double s = 0; for (auto& x : a[0].items()) s += x.num();
        return Value(s);
    });
    ctx["range"] = Value::fn([](std::vector<Value> a) -> Value {
        long long lo = 0, hi = 0, step = 1;
        if (a.size() == 1) hi = a[0].integer();
        else if (a.size() >= 2) { lo = a[0].integer(); hi = a[1].integer(); if (a.size() > 2) step = a[2].integer() ? a[2].integer() : 1; }
        VList o; for (long long x = lo; step > 0 ? x < hi : x > hi; x += step) o.push_back(Value(x));
        return Value::list(o);
    });
    ctx["list"] = one([](const Value& v){ return Value::list(v.iterable()); });
    ctx["tuple"] = one([](const Value& v){ return Value::list(v.iterable()); });
    ctx["dict"] = one([](const Value& v){ return v.k == Value::K::Dict ? v : Value::dict(); });
    ctx["sorted"] = one([](const Value& v){ VList a = v.iterable(); std::sort(a.begin(), a.end(), [](const Value& x, const Value& y){ return x.str() < y.str(); }); return Value::list(a); });
    ctx["reversed"] = one([](const Value& v){ VList a = v.iterable(); std::reverse(a.begin(), a.end()); return Value::list(a); });
    ctx["enumerate"] = one([](const Value& v){ VList o; long long i = 0; for (auto& x : v.iterable()) o.push_back(Value::list({Value(i++), x})); return Value::list(o); });
    ctx["any"] = one([](const Value& v){ for (auto& x : v.iterable()) if (x.truthy()) return Value(true); return Value(false); });
    ctx["all"] = one([](const Value& v){ for (auto& x : v.iterable()) if (!x.truthy()) return Value(false); return Value(true); });
    ctx["chr"] = one([](const Value& v){ std::string s; uint32_t cp = (uint32_t)v.integer(); if (cp < 0x80) s += (char)cp; else if (cp < 0x800) { s += (char)(0xc0|(cp>>6)); s += (char)(0x80|(cp&0x3f)); } else { s += (char)(0xe0|(cp>>12)); s += (char)(0x80|((cp>>6)&0x3f)); s += (char)(0x80|(cp&0x3f)); } return Value(s); });
    ctx["ord"] = one([](const Value& v){ auto cps = utf8_codepoints(v.str()); return Value((long long)(cps.empty() ? 0 : cps[0])); });
    ctx["format"] = one([](const Value& v){ return Value(v.str()); });
    ctx["paint"] = Value::fn([](std::vector<Value> a) -> Value {
        return Value(color.paint(a.empty() ? Value() : a[0], a.size() > 1 ? a[1] : Value()));
    });
    ctx["rgb"] = Value::fn([](std::vector<Value> a) -> Value {
        if (a.size() >= 3) return Value(color.rgb((int)a[0].integer(), (int)a[1].integer(), (int)a[2].integer()));
        return Value("");
    });
    ctx["x256"] = one([](const Value& v){ return Value(color.x256((int)v.integer())); });
    ctx["col"] = Value::fn([](std::vector<Value> a) -> Value {
        return Value(col(a.empty() ? Value() : a[0], a.size() > 1 ? a[1] : Value()));
    });
    ctx["gradient"] = Value::fn([](std::vector<Value> a) -> Value {
        if (a.size() < 3) return a.empty() ? Value() : a[0];
        return Value(color.gradient(a[0].str(), a[1], a[2]));
    });
    ctx["clip"] = Value::fn([](std::vector<Value> a) -> Value {
        return Value(clip(a.empty() ? "" : a[0].str(), a.size() > 1 ? (int)a[1].integer() : 80));
    });
    ctx["pad"] = Value::fn([](std::vector<Value> a) -> Value {
        return Value(pad(a.empty() ? "" : a[0].str(), a.size() > 1 ? (int)a[1].integer() : 80));
    });
    ctx["math_eval"] = Value::fn([](std::vector<Value> a) -> Value {
        if (a.empty()) return Value();
        static const char* names[] = {"x", "y", "z", "w", "n", "a", "b", "c"};
        std::map<std::string, double> vars;
        for (size_t i = 1; i < a.size() && i <= 8; ++i) vars[names[i - 1]] = a[i].num();
        double v = numeric_eval(a[0].str(), vars);
        return std::isnan(v) ? Value() : Value(v);
    });
    ctx["math_valid"] = one([](const Value& v){ return Value(numeric_valid(v.str())); });
    ctx["lang"] = Value::fn([](std::vector<Value>) { return Value("zh"); });
    ctx["t"] = Value::fn([](std::vector<Value> a) { return a.empty() ? Value() : a[0]; });
    ctx["tr"] = ctx["t"];
    // C 常量（等价 C.RED 之类）
    ctx["C"] = Value::dict({{"RED",Value(C::RED)}, {"GREEN",Value(C::GREEN)}, {"YELLOW",Value(C::YELLOW)},
        {"BLUE",Value(C::BLUE)}, {"CYAN",Value(C::CYAN)}, {"DIM",Value(C::DIM)}, {"BOLD",Value(C::BOLD)},
        {"RESET",Value(C::RESET)}, {"ITALIC",Value(C::ITALIC)}, {"UNDERLINE",Value(C::UNDERLINE)},
        {"REVERSE",Value(C::REVERSE)}, {"BLACK",Value(C::BLACK)}, {"WHITE",Value(C::WHITE)}});
    ctx["tty"] = Value::dict({{"width", Value::fn([](std::vector<Value>){ return Value(tty.width()); })},
        {"height", Value::fn([](std::vector<Value>){ return Value(tty.height()); })}});
    // C ABI 扩展表最后注入：允许覆盖内建，但与 Python 版 _EVAL_BUILTINS 的字典语义一致
    ext::install(ctx);
}

std::vector<std::string> expr_deps(const std::string& expr) {
    // R13 D2：provider 可接管静态依赖分析
    auto pd = r13::provider_deps(expr);
    if (!pd.empty()) return pd;
    std::vector<std::string> out;
    std::set<std::string> seen;
    auto toks = lex(r13::syntax_expand(expr));
    auto names = builtin_names();
    for (size_t i = 0; i < toks.size(); ++i) {
        auto& t = toks[i];
        if (t.t != Tok::T::Name) continue;
        // 对齐 Python AST：obj.attr 里的 attr 不是 Name 节点，不算依赖
        if (i > 0 && toks[i-1].t == Tok::T::Op && toks[i-1].s == ".") continue;
        if (names.count(t.s)) continue;
        static const std::set<std::string> kw = {"and","or","not","in","is","if","else","True","False","None","true","false","none"};
        if (kw.count(t.s)) continue;
        if (seen.insert(t.s).second) out.push_back(t.s);
    }
    if (out.empty()) out.push_back("*");
    return out;
}

}  // namespace vapor
