// -*- coding: utf-8 -*-
#include "vapor/host.hpp"
#include "vapor/host_ext.hpp"
#include "vapor/expr.hpp"
#include "vapor/bindings.hpp"
#include "vapor/json_ir.hpp"
#include "vapor/util.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

namespace vapor {
namespace host {
namespace fs = std::filesystem;

struct Host {
    std::map<std::string, std::string> mem;              // 虚拟文件
    std::map<std::string, std::string> mounts;           // 挂载名 → 本地根
    std::map<std::string, Value> packages;               // 包注册表
    std::map<std::string, std::vector<VFn>> hooks;       // mpx 事件钩子
    std::vector<std::string> trace;                      // debug log
    VDict cfg;                                           // JSON 配置
    long long reads = 0, writes = 0, hook_fires = 0;
};
static Host& H() { static Host h; return h; }

static std::string norm_path(const std::string& p) {
    std::string s = replace_all(p, "\\", "/");
    if (s.empty() || s[0] != '/') s = "/" + s;
    while (s.size() > 1 && s.back() == '/') s.pop_back();
    return s;
}

bool vfs_mount(const std::string& name, const std::string& root) {
    if (name.empty() || root.empty() || !fs::is_directory(root)) return false;
    H().mounts[name] = fs::absolute(root).string();
    return true;
}
bool vfs_write(const std::string& path, const std::string& data) {
    std::string p = norm_path(path);
    H().mem[p] = data;
    H().writes++;
    return true;
}
bool vfs_exists(const std::string& path) {
    std::string p = norm_path(path);
    if (H().mem.count(p)) return true;
    for (auto& kv : H().mounts) {
        std::string prefix = "/" + kv.first;
        if (p.rfind(prefix, 0) != 0) continue;
        std::string rel = p.substr(prefix.size());
        while (!rel.empty() && rel[0] == '/') rel.erase(0, 1);
        if (rel.find("..") != std::string::npos) continue;
        fs::path f = fs::path(kv.second) / rel;
        if (fs::is_regular_file(f)) return true;
    }
    return false;
}
std::string vfs_read(const std::string& path) {
    std::string p = norm_path(path);
    auto it = H().mem.find(p);
    if (it != H().mem.end()) { H().reads++; return it->second; }
    for (auto& kv : H().mounts) {
        std::string prefix = "/" + kv.first;
        if (p.rfind(prefix, 0) != 0) continue;
        std::string rel = p.substr(prefix.size());
        while (!rel.empty() && rel[0] == '/') rel.erase(0, 1);
        if (rel.find("..") != std::string::npos) continue;
        fs::path f = fs::path(kv.second) / rel;
        if (!fs::is_regular_file(f)) continue;
        std::ifstream in(f, std::ios::binary);
        std::stringstream ss; ss << in.rdbuf();
        H().reads++;
        return ss.str();
    }
    return "";
}
bool vfs_remove(const std::string& path) {
    std::string p = norm_path(path);
    if (!H().mem.erase(p)) return false;
    return true;
}
Value vfs_list(const std::string& dir) {
    std::string d = norm_path(dir);
    VList out;
    std::set<std::string> seen;
    for (auto& kv : H().mem) {
        std::string p = kv.first;
        if (d != "/" && p.rfind(d, 0) != 0) continue;
        std::string rest = p.substr(d == "/" ? 1 : d.size() + 1);
        std::string first = split(rest, '/').empty() ? "" : split(rest, '/')[0];
        if (!first.empty() && seen.insert(first).second) out.push_back(Value(first));
    }
    for (auto& kv : H().mounts) {
        std::string prefix = "/" + kv.first;
        if (d == "/") { if (seen.insert(kv.first).second) out.push_back(Value(kv.first)); continue; }
        if (d.rfind(prefix, 0) != 0) continue;
        fs::path root = fs::path(kv.second) / d.substr(prefix.size());
        std::error_code ec;
        for (auto& e : fs::directory_iterator(root, ec))
            if (seen.insert(e.path().filename().string()).second)
                out.push_back(Value(e.path().filename().string()));
    }
    return Value::list(out);
}
Value vfs_info() {
    VList mounts;
    for (auto& kv : H().mounts) mounts.push_back(Value(kv.first + " -> " + kv.second));
    return Value::dict({{"files", Value((long long)H().mem.size())},
        {"mounts", Value::list(mounts)}, {"reads", Value(H().reads)},
        {"writes", Value(H().writes)}});
}

Value pkg_install(const std::string& name, const Value& meta) {
    if (name.empty()) return Value(false);
    H().packages[name] = meta.k == Value::K::Dict ? meta : Value::dict({{"name", Value(name)}});
    return Value(true);
}
bool pkg_remove(const std::string& name) { return H().packages.erase(name) > 0; }
Value pkg_info(const std::string& name) {
    if (!name.empty()) {
        auto it = H().packages.find(name);
        return it == H().packages.end() ? Value() : it->second;
    }
    VList o;
    for (auto& kv : H().packages) o.push_back(Value(kv.first));
    return Value::list(o);
}
Value pkg_list() { return pkg_info(); }

Value mpx_hook_add(const std::string& event, VFn fn) {
    auto& v = H().hooks[event];
    v.push_back(fn);
    return Value((long long)v.size());
}
Value mpx_fire(const std::string& event, const Value& payload) {
    auto it = H().hooks.find(event);
    if (it == H().hooks.end()) return Value::list();
    VList out;
    for (auto& fn : it->second) {
        try { out.push_back(fn({payload})); } catch (...) { out.push_back(Value()); }
        H().hook_fires++;
    }
    return Value::list(out);
}
Value mpx_info() {
    VDict d;
    for (auto& kv : H().hooks) d[kv.first] = Value((long long)kv.second.size());
    return Value::dict({{"hooks", Value::dict(d)}, {"fires", Value(H().hook_fires)}});
}

void debug_log(const std::string& msg) {
    auto& t = H().trace;
    if (t.size() > 512) t.erase(t.begin(), t.begin() + 256);
    t.push_back(msg);
}
Value debug_trace(int limit, bool clear) {
    VList o;
    auto& t = H().trace;
    int n = std::min<int>(limit <= 0 ? (int)t.size() : limit, (int)t.size());
    for (int i = (int)t.size() - n; i < (int)t.size(); ++i) o.push_back(Value(t[i]));
    if (clear) t.clear();
    return Value::list(o);
}
Value host_info() {
    return Value::dict({{"sdk", Value(VAPOR_VERSION)},
        {"config", Value::dict(H().cfg)}, {"vfs", vfs_info()},
        {"packages", Value((long long)H().packages.size())},
        {"mpx", mpx_info()}, {"trace", Value((long long)H().trace.size())}});
}

Value configure_json(const std::string& text) {
    Value v = json_loads(text);
    if (v.k != Value::K::Dict) return Value(false);
    for (auto& kv : v.fields()) H().cfg[kv.first] = kv.second;
    bindings().configure(v.fields());
    if (v.fields().count("_CFG") && v.fields().at("_CFG").k == Value::K::Dict)
        H().cfg = v.fields().at("_CFG").fields();
    return Value(true);
}
Value configure_file(const std::string& path) {
    std::ifstream f(path);
    if (!f.good()) return Value(false);
    std::stringstream ss; ss << f.rdbuf();
    return configure_json(ss.str());
}

// ---- 注入 bindings.B 与模板表达式 ctx 的对象字典 ----------------------------
static Value fn1(std::function<Value(std::vector<Value>)> f) { return Value::fn(std::move(f)); }
// R2：把中性实现的 callable 包一层「先问宿主服务表，未命中回落原实现」。
// 组/方法集合沿用 bindings.B 现有注入面，不把 20+ 方法名冻进 ABI。
static Value host_bridge(const std::string& group, const std::string& method,
                         Value original) {
    return Value::fn([group, method, original](std::vector<Value> a) -> Value {
        Value out;
        bool failed = false;
        if (hostabi::host_call(group, method, a, out, failed)) {
            if (failed) return Value("<HostError: " + group + "." + method + ">");
            return out;
        }
        return call_value(original, std::move(a));
    });
}

VDict api() {
    static bool once = [] {
        VDict o;
        o["vfs"] = Value::dict({
            {"read", fn1([](std::vector<Value> a){ return Value(vfs_read(a.empty() ? "" : a[0].str())); })},
            {"write", fn1([](std::vector<Value> a){ return Value(vfs_write(a.empty() ? "" : a[0].str(), a.size() > 1 ? a[1].str() : "")); })},
            {"exists", fn1([](std::vector<Value> a){ return Value(vfs_exists(a.empty() ? "" : a[0].str())); })},
            {"list", fn1([](std::vector<Value> a){ return vfs_list(a.empty() ? "/" : a[0].str()); })},
            {"mount", fn1([](std::vector<Value> a){ return Value(a.size() > 1 && vfs_mount(a[0].str(), a[1].str())); })},
            {"remove", fn1([](std::vector<Value> a){ return Value(vfs_remove(a.empty() ? "" : a[0].str())); })},
            {"info", fn1([](std::vector<Value>){ return vfs_info(); })} });
        o["pkg"] = Value::dict({
            {"install", fn1([](std::vector<Value> a){ return pkg_install(a.empty() ? "" : a[0].str(), a.size() > 1 ? a[1] : Value()); })},
            {"remove", fn1([](std::vector<Value> a){ return Value(pkg_remove(a.empty() ? "" : a[0].str())); })},
            {"info", fn1([](std::vector<Value> a){ return pkg_info(a.empty() ? "" : a[0].str()); })},
            {"list", fn1([](std::vector<Value>){ return pkg_list(); })} });
        o["mpx"] = Value::dict({
            {"fire", fn1([](std::vector<Value> a){ return mpx_fire(a.empty() ? "" : a[0].str(), a.size() > 1 ? a[1] : Value()); })},
            {"info", fn1([](std::vector<Value>){ return mpx_info(); })} });
        o["debug"] = Value::dict({
            {"log", fn1([](std::vector<Value> a){ debug_log(a.empty() ? "" : a[0].str()); return Value(); })},
            {"trace", fn1([](std::vector<Value> a){ return debug_trace(a.empty() ? 20 : (int)a[0].integer()); })} });
        o["host"] = Value::dict({{"info", fn1([](std::vector<Value>){ return host_info(); })}});
        o["terminal"] = Value::dict({{"sdk", Value(VAPOR_VERSION)}});
        o["time"] = Value::dict({{"sdk", Value(VAPOR_VERSION)}});
        o["release"] = Value::dict({{"sdk", Value(VAPOR_VERSION)}});
        o["source"] = Value::dict({{"sdk", Value(VAPOR_VERSION)}});
        o["registry"] = Value::dict({{"sdk", Value(VAPOR_VERSION)}});
        o["packages"] = Value::list({});
        o["commands"] = Value::dict();
        o["fs"] = o["vfs"];
        o["_VFS"] = o["vfs"]; o["_Pkg"] = o["pkg"]; o["_Mpx"] = o["mpx"];
        bindings().configure(o);
        return true;
    }();
    (void)once;
    // 返回 bindings.B 全量：宿主 configure 注入的自定义对象也应进入表达式 ctx
    VDict out = bindings().B;

    if (hostabi::host_installed()) {
        for (auto& kv : out) {
            if (kv.second.k != Value::K::Dict) continue;
            if (!hostabi::host_has_group(kv.first)) continue;
            VDict bridged = kv.second.fields();   // 新建 dict，不就地改共享容器
            for (auto& m : bridged)
                if (m.second.k == Value::K::Callable)
                    m.second = host_bridge(kv.first, m.first, m.second);
            kv.second = Value::dict(std::move(bridged));
        }
    }
    return out;
}

}  // namespace host
}  // namespace vapor
