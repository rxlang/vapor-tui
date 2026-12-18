// -*- coding: utf-8 -*-
// Vapor C++ — md_doc.hpp
// 对应 parts/80_md_doc.py：Markdown / 内置文档
#pragma once
#include "vapor/reactive.hpp"
#include <string>
#include <vector>

namespace vapor {

struct Doc {
    std::string text;
    std::vector<std::string> lines_;
    Doc() = default;
    explicit Doc(std::string t) : text(std::move(t)) { parse(); }
    void parse();
    std::vector<std::string> lines(int width = 80, bool color = false,
                                   const std::string& query = "", bool numbers = false);
    std::string render(int width = 80, bool color = false,
                       const std::string& query = "", bool numbers = false);
    int count() const;
    Value toc() const;
    Value search(const std::string& q) const;
};

namespace md {
Doc parse(const std::string& text);
std::vector<std::string> render_lines(const std::string& text, int width = 80,
                                      bool color = false, const std::string& query = "",
                                      bool numbers = false);
std::string render(const std::string& text, int width = 80, bool color = false,
                   const std::string& query = "", bool numbers = false);
Value toc(const std::string& text);
Value headings(const std::string& text);
Value search(const std::string& text, const std::string& q);
std::vector<std::string> wrap(const std::string& s, int n);
std::string strip(const std::string& s);
std::string highlight(const std::string& line, const std::string& query);
}  // namespace md

namespace doc {
Value doc_list();
std::string doc_resolve(const std::string& name);
std::string doc_read(const std::string& name);
bool doc_exists(const std::string& name);
Value doc_toc(const std::string& name);
Value doc_headings(const std::string& name);
Value doc_search(const std::string& q);
std::string doc_render(const std::string& name, int width = 80, bool color = false,
                       const std::string& query = "");
std::vector<std::string> doc_lines(const std::string& name, int width = 80,
                                   bool color = false, const std::string& query = "");
}  // namespace doc

std::vector<std::string> md_render_node(const Value& node, State& st, App* app, int width);

}  // namespace vapor
