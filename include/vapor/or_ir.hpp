// -*- coding: utf-8 -*-
// Vapor C++ — or_ir.hpp
// 对应 parts/140_or.py：.or 预编译 IR / branch / define_branches / build / load_or
#pragma once
#include "vapor/reactive.hpp"
#include "vapor/vapor_ir.hpp"
#include <memory>
#include <string>
#include <vector>

namespace vapor {

struct Inject {
    std::string expr;
    Inject() = default;
    explicit Inject(std::string e) : expr(std::move(e)) {}
    std::string repr() const { return "<Inject " + expr + ">"; }
};
Inject inject(const std::string& expr);

struct BranchDef {
    std::string name;
    Value structure;
    BranchDef() = default;
    BranchDef(std::string n, Value s) : name(std::move(n)), structure(std::move(s)) {}
};

struct BranchesDef {
    std::string name, on, default_branch, behavior;
    std::vector<BranchDef> branches;
    std::string template_;
};
BranchesDef branch(const Value& structure);
BranchesDef define_branches(const std::string& name, const std::string& on,
                            const std::vector<BranchDef>& branches,
                            const std::string& default_branch = "",
                            const std::string& behavior = "");

struct OrProgram {
    std::string variant_key, base, behavior, template_;
    Value structure;
    VDict meta;
    std::shared_ptr<VaporProgram> prog;

    // v5.0.0 纯数据 IR（与 Python Vapor.build() 的 .or 文件逐字段互通）
    std::map<std::string, std::shared_ptr<VaporProgram>> variants;
    std::string selector, default_variant, sdk, path;
    int schema = 1;
    bool inline_ = true, self_contained = true;
    Value manifest;
    long long or_hits = 0, or_misses = 0;
    double ms_saved = 0;
    Value info() const;
    Value or_manifest() const;
};
std::shared_ptr<OrProgram> or_program(const std::shared_ptr<VaporProgram>& prog,
                                      const std::string& key = "default");

class OrRuntime {
public:
    explicit OrRuntime(std::shared_ptr<OrProgram> prog, App* app, int width);
    std::string render(State& st, int width);
    std::string patch(State& st, int width);
    std::vector<std::string> patch_spans(State& st, int width);
    Value stats_view() const;
    std::shared_ptr<OrProgram> program() const { return prog_; }
    std::string current_key() const { return current_; }
private:
    std::string pick(State& st, int width);
    std::shared_ptr<OrProgram> prog_;
    std::shared_ptr<VaporRuntime> rt_;
    App* app_ = nullptr;
    int width_ = 80;
    std::string current_;
};

// build(entry, out, variants, ...) → 生成 .or 文本并落盘（Python 兼容 JSON IR）
// entry 可为模板字符串 / 模板文件名（单变体）、BranchesDef（声明式多变体）、
// ComponentDef（单变体，自带 data/setup/methods 行为描述）。
std::string build(const std::string& entry, const std::string& out = "",
                  const std::vector<std::string>& variants = {}, bool inline_ = false,
                  bool strip_source = false, const std::string& behavior = "");
std::string build(const BranchesDef& entry, const std::string& out = "",
                  const std::vector<std::string>& variants = {}, bool inline_ = true,
                  bool strip_source = false, const std::string& behavior = "");
std::string build(std::shared_ptr<ComponentDef> entry, const std::string& out = "",
                  const std::vector<std::string>& variants = {}, bool inline_ = true,
                  bool strip_source = false, const std::string& behavior = "");
std::shared_ptr<OrProgram> load_or(const std::string& path,
                                   const std::string& behavior = "", bool verify = true);
Value verify_or(const std::string& src);
Value or_info(const std::string& path);
Value or_stats(const App* app);
Value or_value(std::shared_ptr<OrProgram> prog);
std::shared_ptr<OrProgram> or_from(const Value& v);
std::shared_ptr<OrRuntime> make_or_runtime(std::shared_ptr<OrProgram> prog, App* app, int width);

}  // namespace vapor
