// -*- coding: utf-8 -*-
#include "vapor/bindings.hpp"

namespace vapor {

static const std::vector<std::string> kExternal = {
    "CONTENT_QUOTA", "CacheZone", "FAST_POOL_QUOTA", "MozgDebugError", "TREE_QUOTA",
    "WRITE_POOL_QUOTA", "_CFG", "_DEBUG", "_EPOCH_UTC", "_FS", "_FS_HOOK",
    "_LOCAL_FS", "_Mpx", "_Pkg", "_Registry", "_Release", "_Sources", "_Terminal",
    "_Time", "_VFS", "__version__", "_b64decode", "_b64encode", "_debug_on",
    "_degrade", "_get", "_info", "_load", "_norm", "_num", "_save", "_state",
    "_tty_color_on", "_ver_tuple", "args", "b64decode", "b64encode", "banner",
    "bench_io", "commands", "cpu_count", "debug_log", "debug_mode", "dependencies",
    "dmesg", "env", "fs", "getenv", "info", "install_mode", "installed", "io_stats",
    "is_installed", "license", "license_info", "loads", "log", "log_read", "lscpu",
    "md5", "merge_window", "motd", "mpx", "mpx_info", "now", "os_release", "package",
    "packages", "pkg", "ps", "py_version", "reg", "register_command", "registry",
    "release", "release_info", "rmfs", "setenv", "sha256", "shell", "source", "spec",
    "spec_text", "system_clock", "terminal", "time", "timezone", "tz_offset", "uname",
    "uptime", "uptime_seconds", "vfs", "wall_clock", "which"
};

const std::vector<std::string>& Bindings::external() { return kExternal; }

Bindings::Bindings() {
    for (auto& k : kExternal) B[k] = (k == "_CFG") ? Value::dict() : Value();
    B["__version__"] = Value(VAPOR_VERSION);
}
VDict& Bindings::configure(const VDict& objects) {
    for (auto& kv : objects) B[kv.first] = kv.second;
    return B;
}
Value Bindings::get(const std::string& name, const Value& dflt) const {
    auto it = B.find(name);
    return it == B.end() ? dflt : it->second;
}
VDict Bindings::clear() {
    VDict keep = B;
    B.clear();
    for (auto& k : kExternal) B[k] = (k == "_CFG") ? Value::dict() : Value();
    B["__version__"] = Value(VAPOR_VERSION);
    return keep;
}

Bindings& bindings() { static Bindings b; return b; }
VDict configure(const VDict& objects) { return bindings().configure(objects); }
Value get(const std::string& name, const Value& dflt) { return bindings().get(name, dflt); }

}  // namespace vapor
