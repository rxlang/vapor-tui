// -*- coding: utf-8 -*-
// Vapor C++ — vapor_ir.hpp
// 对应 parts/100_vapor.py：Vapor 编译器（零运行期 VNode）/ VaporRuntime
#pragma once
#include "vapor/reactive.hpp"
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace vapor {

enum class OpKind { Const, Line, Spacer, Cond, For, Reuse, Graphic };

struct Op {
    OpKind kind = OpKind::Const;
    std::string text;                       // Const 文本 / Line 原文本 / Cond 条件
    std::vector<std::pair<bool, std::string>> parts;  // Line: (is_expr, value)
    int count = 1;                          // Spacer
    std::string src;                        // For 源表达式
    std::vector<std::string> names;         // For 局部名
    std::vector<Op> then_ops, else_ops, body;
    std::string line_kind = "text";         // text / button / input
    VDict p;                                // 行属性（编译期解析）
    std::vector<std::pair<std::string, std::string>> evs;   // (事件名, 表达式)
    Value reuse_node;                       // Reuse 兜底节点
    // R4：Op::Graphic 编译期产物，运行期不进 vector<string>，只产 intent 副作用
};

struct VaporBlock {
    int index = 0;
    std::vector<std::string> raw_lines;
    std::string segment;
    std::vector<Op> ops;
    std::string kind = "static";            // static / dynamic / vnode
    std::vector<std::string> deps;
    bool has_struct = false, has_event = false, has_model = false;
    std::vector<std::string> cached;
    bool has_cache = false;
    Value info() const;
};

using VaporLine = VaporBlock;   // 兼容 v4.9.5 「行块」叫法

struct VaporProgram {
    std::string template_;
    std::string comp_name;
    std::vector<VaporBlock> blocks;
    Value info() const;
};

std::shared_ptr<VaporProgram> vapor_compile(const std::string& tpl,
                                            std::shared_ptr<ComponentDef> comp = nullptr);
// 静态行编译成指令；暴露给 OR IR 复用
std::vector<Op> compile_segment(const std::vector<std::string>& raw_lines);
std::vector<std::string> exec_ops(const std::vector<Op>& ops, State& st, App* app,
                                  int width, Ctx& ctx, const VDict& extra = {});

class VaporRuntime {
public:
    explicit VaporRuntime(std::shared_ptr<VaporProgram> prog, App* app, int width);
    std::string render(State& st, int width);
    std::string patch(State& st, int width);
    std::vector<std::string> patch_spans(State& st, int width);
    Value stats_view() const;
    std::shared_ptr<VaporProgram> program() const { return prog_; }
private:
    std::shared_ptr<VaporProgram> prog_;
    App* app_;
    int width_;
    VDict last_state_;
    long long renders_ = 0, cache_hits_ = 0, event_count_ = 0;
    std::string last_;
};

void vapor_interop(bool enable);
Value vapor_cache_info();
Value vapor_stats(const App* app);
std::shared_ptr<ComponentDef> define_vapor_component(const std::string& tpl = "");
std::shared_ptr<ComponentDef> vapor(const std::string& tpl);
std::shared_ptr<App> create_vapor_app(const Value& root, int width = 0);

}  // namespace vapor
