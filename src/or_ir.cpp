// -*- coding: utf-8 -*-
// .or 预编译指令 IR：纯 JSON 数据（与 Python 版 Vapor.build() 逐字段互通）
#include "vapor/or_ir.hpp"
#include "vapor/app.hpp"
#include "vapor/bindings.hpp"
#include "vapor/expr.hpp"
#include "vapor/json_ir.hpp"
#include "vapor/util.hpp"
#include <algorithm>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

namespace vapor {

Inject inject(const std::string& expr) { return Inject(expr); }

BranchesDef branch(const Value& structure) {
    BranchesDef d;
    d.name = "branch";
    d.branches.push_back(BranchDef("default", structure));
    if (structure.k == Value::K::Str) d.template_ = structure.s;
    return d;
}
BranchesDef define_branches(const std::string& name, const std::string& on,
                            const std::vector<BranchDef>& branches,
                            const std::string& default_branch,
                            const std::string& behavior) {
    BranchesDef d;
    d.name = name; d.on = on; d.default_branch = default_branch; d.behavior = behavior;
    d.branches = branches;
    for (auto& b : branches)
        if (b.structure.k == Value::K::Str) d.template_ += b.structure.s + "\n";
    return d;
}

std::shared_ptr<OrProgram> or_program(const std::shared_ptr<VaporProgram>& prog,
                                      const std::string& key) {
    auto p = std::make_shared<OrProgram>();
    p->variant_key = key;
    p->base = key;
    p->default_variant = key;
    p->template_ = prog->template_;
    p->prog = prog;
    p->variants[key] = prog;
    p->meta = {{"variant_key", Value(key)}, {"blocks", Value((long long)prog->blocks.size())},
               {"template", Value(prog->template_)}};
    return p;
}
Value OrProgram::info() const {
    return Value::dict({{"variant", Value(variant_key)}, {"base", Value(base)},
        {"behavior", Value(behavior)}, {"template", Value(template_)},
        {"blocks", Value((long long)(prog ? prog->blocks.size() : 0))},
        {"schema", Value((long long)schema)}, {"sdk", Value(sdk)},
        {"selector", Value(selector)}, {"default", Value(default_variant)},
        {"variants", Value((long long)variants.size())}});
}
Value OrProgram::or_manifest() const {
    if (manifest.k == Value::K::Dict) return manifest;
    return Value::dict({{"format", Value("VAPOR-OR")}, {"version", Value(1)},
        {"variant", Value(variant_key)}, {"schema", Value((long long)schema)},
        {"sdk", Value(sdk)}, {"blocks", meta.count("blocks") ? meta.at("blocks") : Value(0)}});
}

// ---------------------------------------------------------------------------
// Op <-> 纯数据 IR（Python 的 tuple 对应 JSON array）
// ---------------------------------------------------------------------------
static Value ops_to_ir(const std::vector<Op>& ops) {
    VList out;
    for (auto& o : ops) {
        VList a;
        switch (o.kind) {
            case OpKind::Const:
                a = {Value(0), Value(o.text)};
                break;
            case OpKind::Line: {
                VList parts;
                for (auto& p : o.parts)
                    parts.push_back(Value::list({Value(p.first ? "expr" : "lit"), Value(p.second)}));
                VList evs;
                for (auto& e : o.evs)
                    evs.push_back(Value::list({Value(e.first), Value(e.second), Value(true)}));
                a = {Value(1), Value::list(parts), Value::dict(o.p), Value(o.line_kind),
                     Value::list(evs), Value()};
                break;
            }
            case OpKind::Spacer:
                a = {Value(2), Value((long long)o.count)};
                break;
            case OpKind::Cond:
                a = {Value(3), Value(o.text), ops_to_ir(o.then_ops), ops_to_ir(o.else_ops)};
                break;
            case OpKind::For: {
                VList names;
                for (auto& n : o.names) names.push_back(Value(n));
                a = {Value(4), Value(o.src), Value::list(names), ops_to_ir(o.body)};
                break;
            }
            case OpKind::Reuse:
                a = {Value(5), o.reuse_node, Value()};
                break;
            case OpKind::Graphic:
                /* R4：Op::Graphic 编译期产物，按纯数据 IR 落盘（旁路意图） */
                a = {Value(6), Value(o.text), Value::dict(o.p)};
                break;
        }
        out.push_back(Value::list(std::move(a)));
    }
    return Value::list(std::move(out));
}

// Python IR 的 {"$vnode":...} → C++ 的 {"__vnode__":...} 节点字典
static Value vnode_from_ir(const Value& v) {
    if (v.k == Value::K::List) {
        VList a;
        for (auto& x : v.items()) a.push_back(vnode_from_ir(x));
        return Value::list(std::move(a));
    }
    if (v.k != Value::K::Dict) return v;
    const VDict& d = v.fields();
    auto vi = d.find("$vnode");
    if (vi != d.end()) {
        VDict n;
        n["__vnode__"] = Value(true);
        n["tag"] = vi->second;
        auto pi = d.find("props");
        n["props"] = pi != d.end() ? vnode_from_ir(pi->second) : Value::dict();
        auto ti = d.find("text");
        n["text"] = ti != d.end() ? ti->second : Value();
        auto ci = d.find("children");
        VList ch;
        if (ci != d.end() && ci->second.k == Value::K::List)
            for (auto& c : ci->second.items()) ch.push_back(vnode_from_ir(c));
        n["children"] = Value::list(std::move(ch));
        auto ki = d.find("key");
        n["key"] = ki != d.end() ? ki->second : Value();
        VDict on;
        auto oi = d.find("on");
        if (oi != d.end() && oi->second.k == Value::K::List)
            for (auto& kv : oi->second.items())
                if (kv.k == Value::K::List && kv.items().size() >= 2)
                    on[kv.items()[0].str()] = kv.items()[1];
        n["on"] = Value::dict(std::move(on));
        return Value::dict(std::move(n));
    }
    VDict out;
    for (auto& kv : d) out[kv.first] = vnode_from_ir(kv.second);
    return Value::dict(std::move(out));
}

static Op ir_to_op(const Value& v) {
    Op o;
    if (v.k != Value::K::List) return o;
    const VList& a = v.items();
    if (a.empty()) return o;
    int k = (int)a[0].integer();
    auto at = [&](size_t i) -> Value { return i < a.size() ? a[i] : Value(); };
    switch (k) {
        case 0: o.kind = OpKind::Const; o.text = at(1).str(); break;
        case 2: o.kind = OpKind::Spacer; o.count = (int)std::max<long long>(1, at(1).integer()); break;
        case 1: {
            o.kind = OpKind::Line;
            Value parts = at(1);
            if (parts.k == Value::K::List)
                for (auto& p : parts.items())
                    if (p.k == Value::K::List && p.items().size() >= 2)
                        o.parts.push_back({p.items()[0].str() == "expr", p.items()[1].str()});
            Value p = at(2);
            if (p.k == Value::K::Dict) o.p = p.fields();
            o.line_kind = at(3).str();
            if (o.line_kind.empty()) o.line_kind = "text";
            Value evs = at(4);
            if (evs.k == Value::K::List)
                for (auto& e : evs.items())
                    if (e.k == Value::K::List && e.items().size() >= 2)
                        o.evs.push_back({e.items()[0].str(), e.items()[1].str()});
            break;
        }
        case 3: {
            o.kind = OpKind::Cond;
            o.text = at(1).str();
            for (auto& x : at(2).iterable()) o.then_ops.push_back(ir_to_op(x));
            for (auto& x : at(3).iterable()) o.else_ops.push_back(ir_to_op(x));
            break;
        }
        case 4: {
            o.kind = OpKind::For;
            o.src = at(1).str();
            for (auto& n : at(2).iterable()) o.names.push_back(n.str());
            if (o.names.empty()) o.names.push_back("x");
            for (auto& x : at(3).iterable()) o.body.push_back(ir_to_op(x));
            break;
        }
        case 5:
            o.kind = OpKind::Reuse;
            o.reuse_node = vnode_from_ir(at(1));
            break;
        case 6: {
            o.kind = OpKind::Graphic;
            o.text = at(1).str();
            Value p = at(2);
            if (p.k == Value::K::Dict) o.p = p.fields();
            break;
        }
    }
    return o;
}

static std::vector<Op> ir_to_ops(const Value& v) {
    std::vector<Op> out;
    for (auto& x : v.iterable()) out.push_back(ir_to_op(x));
    return out;
}

static Value program_to_ir(const std::shared_ptr<VaporProgram>& prog) {
    VList blocks;
    std::set<std::string> deps;
    for (auto& b : prog->blocks) {
        VList dp, lc;
        for (auto& d : b.deps) dp.push_back(Value(d));
        for (auto& d : b.deps) deps.insert(d);
        blocks.push_back(Value::dict({
            {"i", Value((long long)b.index)},
            {"kind", Value(b.kind)},
            {"ops", ops_to_ir(b.ops)},
            {"deps", Value::list(dp)},
            {"locals", Value::list(lc)},
            {"has_struct", Value(b.has_struct)},
            {"has_event", Value(b.has_event)}}));
    }
    VList dp;
    for (auto& d : deps) dp.push_back(Value(d));
    return Value::dict({{"blocks", Value::list(blocks)}, {"deps", Value::list(dp)},
                        {"always_dirty", Value(false)}});
}

static std::shared_ptr<VaporProgram> ir_to_program(const Value& v, const std::string& tpl) {
    auto prog = std::make_shared<VaporProgram>();
    prog->template_ = tpl;
    if (v.k != Value::K::Dict) return prog;
    auto bi = v.fields().find("blocks");
    if (bi == v.fields().end() || bi->second.k != Value::K::List) return prog;
    for (auto& bd : bi->second.items()) {
        if (bd.k != Value::K::Dict) continue;
        VaporBlock b;
        const VDict& d = bd.fields();
        auto gi = [&](const char* k) -> Value {
            auto it = d.find(k); return it == d.end() ? Value() : it->second;
        };
        b.index = (int)gi("i").integer();
        b.kind = gi("kind").str();
        if (b.kind.empty()) b.kind = "static";
        b.ops = ir_to_ops(gi("ops"));
        for (auto& x : gi("deps").iterable()) b.deps.push_back(x.str());
        b.has_struct = gi("has_struct").truthy();
        b.has_event = gi("has_event").truthy();
        // 缓存为空，首帧必须实际执行（含静态块）
        b.has_cache = false;
        b.segment = "";
        prog->blocks.push_back(b);
    }
    return prog;
}

// ---------------------------------------------------------------------------
// 声明式结构（VNode 树）→ ops：对齐 Python _or_walk 的编译期展开
// ---------------------------------------------------------------------------
static const std::vector<std::string> kOpcodeNames =
    {"CONST", "LINE", "SPACER", "COND", "FOR", "REUSE"};

static const std::set<std::string> kReuseTags = {
    "hbox", "grid", "box", "table", "list", "divider", "keyhint", "markdown",
    "viewport", "progress", "autotable", "auto_table", "badge", "gauge",
    "sparkline", "center", "columns", "tabs", "tree", "card", "diff",
    "tooltip", "steps", "heatmap", "barchart", "checkbox", "toggle",
    "slider", "modal"};

// 与 Python _vapor_parts 一致：lit / expr 段
static std::vector<std::pair<bool, std::string>> split_parts(const std::string& text) {
    std::vector<std::pair<bool, std::string>> out;
    size_t i = 0;
    while (true) {
        size_t a = text.find("{{", i);
        if (a == std::string::npos) { out.push_back({false, text.substr(i)}); break; }
        size_t b = text.find("}}", a + 2);
        if (b == std::string::npos) { out.push_back({false, text.substr(i)}); break; }
        if (a > i) out.push_back({false, text.substr(i, a - i)});
        out.push_back({true, trim(text.substr(a + 2, b - a - 2))});
        i = b + 2;
    }
    return out;
}

static std::vector<Op> walk_structure(const Value& node, const std::string& path,
                                      int depth, std::set<std::string>& locals);

static std::vector<Op> walk_children(const Value& node, const std::string& path,
                                     int depth, std::set<std::string>& locals) {
    std::vector<Op> out;
    if (node.k != Value::K::Dict) return out;
    auto it = node.fields().find("children");
    if (it != node.fields().end() && it->second.k == Value::K::List)
        for (auto& c : it->second.items()) {
            auto r = walk_structure(c, path, depth, locals);
            out.insert(out.end(), r.begin(), r.end());
        }
    return out;
}

static std::vector<Op> walk_structure(const Value& node, const std::string& path,
                                      int depth, std::set<std::string>& locals) {
    std::vector<Op> out;
    if (depth > 24) {
        Op c; c.kind = OpKind::Const; c.text = "(inline depth limit)";
        out.push_back(c); return out;
    }
    if (node.is_none()) return out;
    if (node.k == Value::K::Str || !is_vnode(node)) {
        Op c; c.kind = OpKind::Const; c.text = node.str();
        out.push_back(c); return out;
    }
    const VDict& d = node.fields();
    auto gi = [&](const char* k) -> Value {
        auto it = d.find(k); return it == d.end() ? Value() : it->second;
    };
    std::string tag = gi("tag").str();
    VDict p = gi("props").k == Value::K::Dict ? gi("props").fields() : VDict();
    Value cond = p.count("or-if") ? p["or-if"] : Value(); p.erase("or-if");
    Value each = p.count("or-each") ? p["or-each"] : Value(); p.erase("or-each");
    std::string as = p.count("or-as") ? p["or-as"].str() : "x"; p.erase("or-as");
    std::vector<Op> body;
    if (tag == "vbox" || tag == "fragment" || tag == "div") {
        body = walk_children(node, path, depth, locals);
        if (body.empty()) {
            std::string txt = p.count("text") ? p["text"].str() : gi("text").str();
            if (!txt.empty()) { Op c; c.kind = OpKind::Const; c.text = txt; body.push_back(c); }
        }
    } else if (kReuseTags.count(tag)) {
        Op r; r.kind = OpKind::Reuse; r.reuse_node = Value::dict(d); body.push_back(r);
    } else if (tag == "spacer" || tag == "br") {
        Op s; s.kind = OpKind::Spacer;
        s.count = (int)std::max<long long>(1, p.count("n") ? p["n"].integer() : 1);
        body.push_back(s);
    } else {
        std::string text = p.count("text") ? p["text"].str() : gi("text").str();
        Op l; l.kind = OpKind::Line;
        l.parts = split_parts(text);
        l.p = p; l.p.erase("text");
        Value on = gi("on");
        if (on.k == Value::K::Dict)
            for (auto& kv : on.fields()) l.evs.push_back({kv.first, kv.second.str()});
        l.line_kind = !l.evs.empty() ? "button" : (l.p.count("v-model") ? "input" : "text");
        body.push_back(l);
        auto ch = walk_children(node, path, depth, locals);
        body.insert(body.end(), ch.begin(), ch.end());
    }
    if (!each.is_none()) {
        Op f; f.kind = OpKind::For; f.src = each.str();
        for (auto& n : split(as, ',')) {
            std::string t = trim(n);
            if (!t.empty()) { f.names.push_back(t); locals.insert(t); }
        }
        if (f.names.empty()) { f.names.push_back("x"); locals.insert("x"); }
        f.body = body;
        out.push_back(f);
    } else if (!cond.is_none()) {
        Op c; c.kind = OpKind::Cond; c.text = cond.str(); c.then_ops = body;
        out.push_back(c);
    } else out.insert(out.end(), body.begin(), body.end());
    return out;
}

static void deps_of_ops(const std::vector<Op>& ops, std::set<std::string>& out,
                        const std::set<std::string>& locals) {
    for (auto& o : ops) {
        if (o.kind == OpKind::Cond) {
            for (auto& d : expr_deps(o.text)) if (!locals.count(d)) out.insert(d);
            deps_of_ops(o.then_ops, out, locals); deps_of_ops(o.else_ops, out, locals);
        } else if (o.kind == OpKind::For) {
            for (auto& d : expr_deps(o.src)) if (!locals.count(d)) out.insert(d);
            deps_of_ops(o.body, out, locals);
        } else if (o.kind == OpKind::Line) {
            for (auto& kv : o.parts) if (kv.first)
                for (auto& d : expr_deps(kv.second)) if (!locals.count(d)) out.insert(d);
            for (auto& kv : o.p)
                if (kv.second.k == Value::K::Str && kv.second.s.find("{{") != std::string::npos)
                    out.insert("*");
            for (auto& ev : o.evs)
                for (auto& d : expr_deps(ev.second)) if (!locals.count(d)) out.insert(d);
        } else if (o.kind == OpKind::Reuse) out.insert("*");
    }
}

// Python _or_program 的段分组：连续静态 op 合并 static 块，其余进 dynamic 块
static std::shared_ptr<VaporProgram> program_from_ops(const std::vector<Op>& ops,
                                                      const std::string& tpl) {
    auto prog = std::make_shared<VaporProgram>();
    prog->template_ = tpl;
    std::set<std::string> locals;
    std::set<std::string> deps;
    deps_of_ops(ops, deps, locals);
    auto has_interp = [](const Op& o) {
        if (o.kind == OpKind::Cond || o.kind == OpKind::For || o.kind == OpKind::Reuse) return true;
        if (o.kind == OpKind::Line) {
            if (!o.evs.empty()) return true;
            for (auto& kv : o.parts) if (kv.first) return true;
        }
        return false;
    };
    std::vector<Op> st, dyn;
    auto flush = [&]() {
        if (!st.empty()) {
            VaporBlock b;
            b.index = (int)prog->blocks.size(); b.kind = "static"; b.ops = st;
            b.has_cache = false; b.has_struct = false; b.has_event = false;
            prog->blocks.push_back(b); st.clear();
        }
    };
    for (auto& o : ops) {
        if (has_interp(o)) { flush(); dyn.push_back(o); }
        else st.push_back(o);
    }
    flush();
    if (!dyn.empty()) {
        VaporBlock b;
        b.index = (int)prog->blocks.size(); b.kind = "dynamic"; b.ops = dyn;
        b.has_cache = false;
        for (auto& d : deps) b.deps.push_back(d);
        for (auto& o : dyn) {
            if (o.kind == OpKind::Cond || o.kind == OpKind::For || o.kind == OpKind::Reuse) b.has_struct = true;
            if (!o.evs.empty()) b.has_event = true;
        }
        prog->blocks.push_back(b);
    }
    if (prog->blocks.empty()) {
        VaporBlock b; b.kind = "static"; b.ops = {Op()};
        b.ops[0].kind = OpKind::Const; b.ops[0].text = "";
        prog->blocks.push_back(b);
    }
    return prog;
}

static std::shared_ptr<VaporProgram> program_for_structure(const Value& structure) {
    if (structure.k == Value::K::Str) {
        auto prog = vapor_compile(structure.str(), nullptr);
        for (auto& b : prog->blocks) b.has_cache = false;
        return prog;
    }
    std::set<std::string> locals;
    return program_from_ops(walk_structure(structure, "v", 0, locals), "");
}

// ---------------------------------------------------------------------------
// 通用 IR 构建：所有 build 重载共用（与 Python build() 的 JSON 结构互通）
// ---------------------------------------------------------------------------
static std::string build_ir(const std::string& name, const std::string& selector,
                            const std::string& def,
                            const std::vector<std::string>& keys,
                            const std::map<std::string, std::shared_ptr<VaporProgram>>& progs,
                            const std::map<std::string, std::string>& tpls,
                            const std::string& out, bool inline_, bool strip_source,
                            const std::string& behavior) {
    std::string src_text;
    for (auto& k : keys) { auto it = tpls.find(k); if (it != tpls.end()) src_text += it->second; }
    std::string sha = sha256_hex(name + selector + src_text);

    VList vnames;
    for (auto& k : keys) vnames.push_back(Value(k));
    VDict encoded, inlined, templates;
    long long op_count = 0, static_ops = 0, dynamic_ops = 0;
    for (auto& k : keys) {
        auto it = progs.find(k);
        if (it == progs.end()) continue;
        auto& prog = it->second;
        encoded[k] = program_to_ir(prog);
        VList dp;
        std::set<std::string> ds;
        long long nops = 0, nstatic = 0, ndyn = 0;
        for (auto& b : prog->blocks) {
            nops += (long long)b.ops.size();
            if (b.kind == "static") nstatic += (long long)b.ops.size();
            else ndyn += (long long)b.ops.size();
            for (auto& d : b.deps) ds.insert(d);
        }
        for (auto& d : ds) dp.push_back(Value(d));
        op_count += nops; static_ops += nstatic; dynamic_ops += ndyn;
        inlined[k] = Value::dict({
            {"blocks", Value((long long)prog->blocks.size())},
            {"ops", Value(nops)}, {"static_blocks", Value(nstatic)},
            {"dynamic_blocks", Value(ndyn)}, {"deps", Value::list(dp)},
            {"inline_depth", Value(0)}, {"inlined", Value::list()},
            {"injections", Value::list()}, {"cycles", Value::list()}});
        auto ti = tpls.find(k);
        if (ti != tpls.end() && !strip_source) templates[k] = Value(ti->second);
    }
    VDict manifest;
    manifest["name"] = Value(name);
    manifest["sdk"] = Value(VAPOR_VERSION);
    manifest["schema"] = Value(1);
    manifest["selector"] = Value(selector);
    manifest["default"] = Value(def);
    manifest["variants"] = Value::list(vnames);
    manifest["inline"] = Value(inline_);
    manifest["self_contained"] = Value(true);
    manifest["inline_depth"] = Value(0);
    manifest["compile_ms"] = Value(0.0);
    manifest["op_count"] = Value(op_count);
    manifest["static_ops"] = Value(static_ops);
    manifest["dynamic_ops"] = Value(dynamic_ops);
    manifest["inlined"] = Value::dict(inlined);
    manifest["src_sha"] = Value(sha);
    manifest["behavior"] = Value(behavior);
    std::string first_tpl;
    for (auto& k : keys) { auto ti = tpls.find(k); if (ti != tpls.end()) { first_tpl = ti->second; break; } }
    manifest["template"] = Value(first_tpl);           // C++ 自描述扩展，Python verify 忽略
    manifest["templates"] = Value::dict(templates);    // 多变体自描述扩展

    VDict ir;
    VList opcodes;
    for (long long i = 0; i < 6; ++i) opcodes.push_back(Value(i));
    VList names;
    for (auto& n : kOpcodeNames) names.push_back(Value(n));
    ir["schema"] = Value(1);
    ir["sdk"] = Value(VAPOR_VERSION);
    ir["opcodes"] = Value::list(opcodes);
    ir["src_sha"] = Value(sha);
    ir["selector"] = Value(selector);
    ir["default"] = Value(def);
    ir["inline"] = Value(inline_);
    ir["strip_source"] = Value(strip_source);
    ir["opcode_names"] = Value::list(names);
    ir["variants"] = Value::dict(encoded);
    ir["manifest"] = Value::dict(manifest);
    ir["source"] = Value(strip_source ? "" : src_text);
    std::string data = json_dumps(Value::dict(ir), false, false);
    if (!out.empty()) { std::ofstream f(out, std::ios::binary); f << data; }
    return data;
}

// ---------------------------------------------------------------------------
// 公开 API：build / verify_or / load_or / or_info / or_stats
// ---------------------------------------------------------------------------
static bool looks_like_json_ir(const std::string& src) {
    size_t p = src.find_first_not_of(" \t\r\n");
    return p != std::string::npos && src[p] == '{' && src.find("\"schema\"") != std::string::npos;
}

static std::string read_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f.good()) return "";
    std::stringstream ss; ss << f.rdbuf();
    return ss.str();
}

std::string build(const std::string& entry, const std::string& out,
                  const std::vector<std::string>& variants, bool inline_,
                  bool strip_source, const std::string& behavior) {
    (void)variants;
    std::string tpl = entry;
    std::string file = read_file(entry);
    if (!file.empty() && !looks_like_json_ir(file)) tpl = file;
    std::vector<std::string> keys = {"main"};
    std::map<std::string, std::shared_ptr<VaporProgram>> progs;
    progs["main"] = vapor_compile(tpl, nullptr);
    std::map<std::string, std::string> tpls = {{"main", tpl}};
    return build_ir("App", "__single__", "main", keys, progs, tpls,
                    out, inline_, strip_source, behavior);
}

std::string build(const BranchesDef& entry, const std::string& out,
                  const std::vector<std::string>& variants, bool inline_,
                  bool strip_source, const std::string& behavior) {
    std::vector<std::string> keys;
    std::vector<std::string> declared;
    std::map<std::string, Value> structures;
    for (auto& b : entry.branches) {
        structures[b.name] = b.structure;
        if (std::find(declared.begin(), declared.end(), b.name) == declared.end())
            declared.push_back(b.name);
    }
    if (!variants.empty()) {
        for (auto& k : variants) if (structures.count(k)) keys.push_back(k);
    } else keys = declared;
    if (keys.empty()) keys.push_back("default");
    std::string def = entry.default_branch.empty() ? keys[0] : entry.default_branch;
    if (!structures.count(def)) def = keys[0];
    std::string selector = entry.on.empty() ? "mode" : entry.on;
    std::map<std::string, std::shared_ptr<VaporProgram>> progs;
    std::map<std::string, std::string> tpls;
    for (auto& k : keys) {
        progs[k] = program_for_structure(structures[k]);
        if (structures[k].k == Value::K::Str) tpls[k] = structures[k].str();
    }
    return build_ir(entry.name.empty() ? "OrApp" : entry.name, selector, def,
                    keys, progs, tpls, out, inline_, strip_source,
                    behavior.empty() ? entry.behavior : behavior);
}

std::string build(std::shared_ptr<ComponentDef> entry, const std::string& out,
                  const std::vector<std::string>& variants, bool inline_,
                  bool strip_source, const std::string& behavior) {
    (void)variants;
    if (!entry) return build(std::string("(empty)"), out, {}, inline_, strip_source, behavior);
    std::string tpl = entry->template_;
    if (tpl.empty() && entry->render) {
        // 构建期一次性探测 render() 输出（与 Python _or_walk 的 probe 一致）
        State probe(entry, {}, nullptr);
        Value v = entry->render(probe);
        std::vector<std::string> keys = {"main"};
        std::map<std::string, std::shared_ptr<VaporProgram>> progs;
        std::map<std::string, std::string> tpls;
        std::set<std::string> locals;
        if (v.k == Value::K::List) {
            std::vector<Op> ops;
            for (auto& x : v.items()) {
                auto r = walk_structure(x, "main", 0, locals);
                ops.insert(ops.end(), r.begin(), r.end());
            }
            progs["main"] = program_from_ops(ops, "");
        } else if (v.k == Value::K::Str) {
            progs["main"] = vapor_compile(v.str(), nullptr); tpls["main"] = v.str();
        } else progs["main"] = program_from_ops(walk_structure(v, "main", 0, locals), "");
        return build_ir(entry->name, "__single__", "main", keys, progs, tpls,
                        out, inline_, strip_source, behavior);
    }
    if (tpl.empty()) tpl = "(empty)";
    std::vector<std::string> keys = {"main"};
    std::map<std::string, std::shared_ptr<VaporProgram>> progs;
    progs["main"] = vapor_compile(tpl, nullptr);
    std::map<std::string, std::string> tpls = {{"main", tpl}};
    return build_ir(entry->name, "__single__", "main", keys, progs, tpls,
                    out, inline_, strip_source, behavior);
}

// 旧版轻量文本格式（VAPOR-OR 1），保留读取兼容
static std::string fnv_hex(const std::string& s) {
    uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ULL; }
    char buf[32]; std::snprintf(buf, sizeof(buf), "%016llx", (unsigned long long)h);
    return buf;
}
static std::map<std::string, std::string> parse_legacy(const std::string& src) {
    std::map<std::string, std::string> o;
    for (auto& l : split_lines(src)) {
        if (l.empty()) continue;
        size_t p = l.find(':');
        if (p == std::string::npos) { o["__header__"] = l; continue; }
        o[trim(l.substr(0, p))] = trim(l.substr(p + 1));
    }
    return o;
}

static Value verify_json_ir(const std::string& src) {
    Value ir = json_loads(src);
    std::string reason = "ok";
    bool ok = false;
    if (ir.k != Value::K::Dict) reason = "unreadable: not a JSON object";
    else {
        const VDict& d = ir.fields();
        auto gi = [&](const char* k) -> Value {
            auto it = d.find(k); return it == d.end() ? Value() : it->second;
        };
        if (gi("schema").integer() != 1) reason = "schema mismatch";
        else if (gi("sdk").str() != VAPOR_VERSION)
            reason = "sdk version mismatch (" + gi("sdk").str() + " != " + VAPOR_VERSION + ")";
        else {
            VList ops = gi("opcodes").items();
            bool same = ops.size() == 6;
            for (size_t i = 0; same && i < ops.size(); ++i) if (ops[i].integer() != (long long)i) same = false;
            if (!same) reason = "opcode set mismatch";
            else {
                std::string a = gi("src_sha").str();
                Value mf = gi("manifest");
                std::string b = mf.k == Value::K::Dict && mf.fields().count("src_sha")
                    ? mf.fields().at("src_sha").str() : "";
                if (a.empty() || a != b) reason = "src_sha mismatch";
                else {
                    Value vs = gi("variants");
                    if (vs.k != Value::K::Dict || vs.fields().empty()) reason = "empty variants";
                    else {
                        ok = true;
                        for (auto& kv : vs.fields()) {
                            Value blocks = kv.second.k == Value::K::Dict && kv.second.fields().count("blocks")
                                ? kv.second.fields().at("blocks") : Value();
                            if (blocks.k != Value::K::List || blocks.items().empty()) {
                                ok = false; reason = "bad variant " + kv.first; break;
                            }
                            for (auto& bd : blocks.items()) {
                                Value bops = bd.k == Value::K::Dict && bd.fields().count("ops")
                                    ? bd.fields().at("ops") : Value();
                                if (bops.k == Value::K::List && bops.items().size() > 4096) {
                                    ok = false; reason = "op limit exceeded"; break;
                                }
                            }
                            if (!ok) break;
                        }
                    }
                }
            }
        }
    }
    VList vnames;
    if (ir.k == Value::K::Dict) {
        Value vs = ir.fields().count("variants") ? ir.fields().at("variants") : Value();
        if (vs.k == Value::K::Dict) for (auto& kv : vs.fields()) vnames.push_back(Value(kv.first));
    }
    long long blocks = 0;
    if (ir.k == Value::K::Dict && ir.fields().count("variants")) {
        Value vs = ir.fields().at("variants");
        if (vs.k == Value::K::Dict && !vs.fields().empty()) {
            Value v = vs.fields().begin()->second;
            if (v.k == Value::K::Dict && v.fields().count("blocks")) blocks = (long long)v.fields().at("blocks").items().size();
        }
    }
    return Value::dict({{"ok", Value(ok)}, {"reason", Value(reason)},
        {"format", Value("VAPOR-OR-JSON")}, {"schema", Value(1)},
        {"sdk", Value(VAPOR_VERSION)},
        {"checksum", Value(ir.k == Value::K::Dict && ir.fields().count("src_sha") ? ir.fields().at("src_sha").str() : "")},
        {"variant", Value(ir.k == Value::K::Dict && ir.fields().count("default") ? ir.fields().at("default").str() : "")},
        {"variants", Value::list(vnames)}, {"blocks", Value(blocks)},
        {"template", Value("")}});
}

Value verify_or(const std::string& src) {
    if (looks_like_json_ir(src)) return verify_json_ir(src);
    auto m = parse_legacy(src);
    bool ok = m.count("__header__") && m["__header__"] == "VAPOR-OR 1" && m.count("checksum");
    std::string tpl = m.count("template") ? b64_decode(m["template"]) : "";
    if (!tpl.empty() && m["checksum"] != fnv_hex(tpl)) ok = false;
    return Value::dict({{"ok", Value(ok)}, {"format", Value(m.count("__header__") ? m["__header__"] : "")},
        {"reason", Value(ok ? "ok" : "legacy checksum/header mismatch")},
        {"variant", Value(m.count("variant") ? m["variant"] : "")},
        {"blocks", Value((long long)(m.count("blocks") ? std::atoll(m["blocks"].c_str()) : 0))},
        {"checksum", Value(m.count("checksum") ? m["checksum"] : "")},
        {"template", Value(tpl)}});
}

static std::shared_ptr<OrProgram> make_json_program(const std::string& src,
                                                    const std::string& path,
                                                    const std::string& behavior) {
    Value ir = json_loads(src);
    if (ir.k != Value::K::Dict) return nullptr;
    const VDict& d = ir.fields();
    auto p = std::make_shared<OrProgram>();
    p->sdk = d.count("sdk") ? d.at("sdk").str() : VAPOR_VERSION;
    p->schema = d.count("schema") ? (int)d.at("schema").integer() : 1;
    p->selector = d.count("selector") ? d.at("selector").str() : "";
    p->default_variant = d.count("default") ? d.at("default").str() : "";
    p->variant_key = p->default_variant;
    p->base = p->default_variant;
    p->path = path;
    p->inline_ = d.count("inline") ? d.at("inline").truthy() : true;
    p->behavior = behavior;
    if (d.count("manifest")) {
        p->manifest = d.at("manifest");
        const VDict& mf = p->manifest.fields();
        if (mf.count("self_contained")) p->self_contained = mf.at("self_contained").truthy();
        if (mf.count("compile_ms")) p->ms_saved = mf.at("compile_ms").num();
        if (mf.count("template")) p->template_ = mf.at("template").str();
        if (mf.count("behavior") && behavior.empty()) p->behavior = mf.at("behavior").str();
        if (mf.count("src_sha")) p->meta["src_sha"] = mf.at("src_sha");
    }
    std::map<std::string, std::string> tpls;
    if (d.count("manifest") && d.at("manifest").k == Value::K::Dict) {
        const VDict& mf = d.at("manifest").fields();
        auto ti = mf.find("templates");
        if (ti != mf.end() && ti->second.k == Value::K::Dict)
            for (auto& kv : ti->second.fields()) tpls[kv.first] = kv.second.str();
    }
    if (d.count("variants")) {
        for (auto& kv : d.at("variants").fields()) {
            auto it = tpls.find(kv.first);
            p->variants[kv.first] = ir_to_program(kv.second,
                it != tpls.end() ? it->second : p->template_);
        }
    }
    auto it = p->variants.find(p->default_variant);
    p->prog = it != p->variants.end() ? it->second :
              (p->variants.empty() ? nullptr : p->variants.begin()->second);
    p->meta["blocks"] = Value((long long)(p->prog ? p->prog->blocks.size() : 0));
    p->meta["variants"] = Value((long long)p->variants.size());
    p->meta["source"] = Value(path);
    return p;
}

std::shared_ptr<OrProgram> load_or(const std::string& path,
                                   const std::string& behavior, bool verify) {
    std::string src = read_file(path);
    if (src.empty()) return nullptr;
    Value v = verify_or(src);
    if (verify && !v.fields().at("ok").truthy()) return nullptr;
    if (looks_like_json_ir(src)) return make_json_program(src, path, behavior);
    std::string tpl = v.fields().at("template").str();
    auto p = or_program(vapor_compile(tpl, nullptr), v.fields().at("variant").str());
    p->behavior = behavior.empty() ? (parse_legacy(src).count("behavior") ? parse_legacy(src)["behavior"] : "") : behavior;
    p->meta["source"] = Value(path);
    p->path = path;
    return p;
}

Value or_info(const std::string& path) {
    std::string src = read_file(path);
    if (src.empty()) return Value::dict({{"ok", Value(false)}, {"path", Value(path)}});
    if (looks_like_json_ir(src)) {
        Value v = verify_or(src);
        Value ir = json_loads(src);
        VList vnames;
        if (ir.k == Value::K::Dict && ir.fields().count("variants"))
            for (auto& kv : ir.fields().at("variants").fields()) vnames.push_back(Value(kv.first));
        Value mf = ir.k == Value::K::Dict && ir.fields().count("manifest")
            ? ir.fields().at("manifest") : Value::dict();
        return Value::dict({{"ok", v.fields().at("ok")},
            {"reason", v.fields().at("reason")},
            {"bytes", Value((long long)src.size())},
            {"manifest", mf}, {"variants", Value::list(vnames)},
            {"path", Value(path)}});
    }
    auto p = load_or(path, "", false);
    if (!p) return Value::dict({{"ok", Value(false)}, {"path", Value(path)}});
    Value d = p->info();
    d.fields_mut()["ok"] = Value(true);
    d.fields_mut()["path"] = Value(path);
    return d;
}

Value or_stats(const App* app) {
    if (!app || !app->or_rt || !app->or_rt->program())
        return Value::dict({{"active", Value(false)}});
    auto p = app->or_rt->program();
    VList vs;
    for (auto& kv : p->variants) vs.push_back(Value(kv.first));
    return Value::dict({{"active", Value(true)}, {"path", Value(p->path)},
        {"sdk", Value(p->sdk)}, {"schema", Value((long long)p->schema)},
        {"or_hits", Value(p->or_hits)}, {"or_misses", Value(p->or_misses)},
        {"ms_saved", Value(p->ms_saved)}, {"variants", Value::list(vs)},
        {"inline", Value(p->inline_)}, {"self_contained", Value(p->self_contained)},
        {"current", Value(app->or_rt->current_key())}});
}

namespace {
std::map<long long, std::shared_ptr<OrProgram>> g_or_progs;
long long g_or_next = 1;
}
Value or_value(std::shared_ptr<OrProgram> prog) {
    long long id = g_or_next++;
    g_or_progs[id] = prog;
    return Value::dict({{"__or_id__", Value(id)}});
}
std::shared_ptr<OrProgram> or_from(const Value& v) {
    if (v.k != Value::K::Dict) return nullptr;
    auto it = v.fields().find("__or_id__");
    if (it == v.fields().end()) return nullptr;
    auto jt = g_or_progs.find(it->second.integer());
    return jt == g_or_progs.end() ? nullptr : jt->second;
}

// ---- OrRuntime：按 selector 选变体（对齐 Python OrRuntime._pick） -----------
std::string OrRuntime::pick(State& st, int width) {
    (void)width;
    if (!prog_ || prog_->selector.empty() || prog_->variants.size() <= 1)
        return prog_ ? prog_->default_variant : "";
    std::string sel = prog_->selector;
    std::string key;
    if (sel != "__single__") {
        Value v = st.get(sel);
        if (v.is_none()) {
            Ctx c = st.ctx();
            v = eval(sel, c);
        }
        key = v.str();
    }
    if (prog_->variants.count(key)) { prog_->or_hits++; return key; }
    prog_->or_misses++;
    if (prog_->variants.count(prog_->default_variant)) return prog_->default_variant;
    return prog_->variants.begin()->first;
}

OrRuntime::OrRuntime(std::shared_ptr<OrProgram> prog, App* app, int width)
    : prog_(std::move(prog)), app_(app), width_(width) {
    if (prog_ && prog_->prog)
        rt_ = std::make_shared<VaporRuntime>(prog_->prog, app_, width_);
}
std::string OrRuntime::render(State& st, int width) {
    if (!prog_) return "";
    std::string key = pick(st, width);
    if (key != current_) {
        auto it = prog_->variants.find(key);
        if (it != prog_->variants.end())
            rt_ = std::make_shared<VaporRuntime>(it->second, app_, width);
        current_ = key;
    }
    return rt_ ? rt_->render(st, width) : "";
}
std::string OrRuntime::patch(State& st, int width) { return rt_ ? rt_->patch(st, width) : ""; }
std::vector<std::string> OrRuntime::patch_spans(State& st, int width) {
    return rt_ ? rt_->patch_spans(st, width) : std::vector<std::string>{};
}
Value OrRuntime::stats_view() const {
    Value d = rt_ ? rt_->stats_view() : Value::dict();
    if (d.k != Value::K::Dict) d = Value::dict();
    if (prog_) {
        d.fields_mut()["or_hits"] = Value(prog_->or_hits);
        d.fields_mut()["or_misses"] = Value(prog_->or_misses);
        d.fields_mut()["or_variant"] = Value(current_);
        d.fields_mut()["ms_saved"] = Value(prog_->ms_saved);
    }
    return d;
}
std::shared_ptr<OrRuntime> make_or_runtime(std::shared_ptr<OrProgram> prog, App* app, int width) {
    return std::make_shared<OrRuntime>(std::move(prog), app, width);
}

}  // namespace vapor
