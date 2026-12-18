// -*- coding: utf-8 -*-
// Vapor C++ — i18n.hpp
// 对应 parts/20_i18n.py：三语文案（zh / en / ru）与命名 bundle
#pragma once
#include "vapor/value.hpp"
#include <map>
#include <string>
#include <vector>

namespace vapor {

struct I18n {
    std::string current = "en";
    std::map<std::string, VDict> bundles;                  // lang -> {key: text}
    std::map<std::string, std::map<std::string, VDict>> named;  // name -> lang -> dict

    std::string lang() const { return current; }
    std::string set_lang(const std::string& code);
    std::vector<std::string> langs() const;
    std::vector<std::string> available() const;
    std::string name(const std::string& code) const;
    std::string native(const std::string& code) const;
    std::string flag(const std::string& code) const;
    std::string t(const std::string& key) const;
    std::string tr(const std::string& key) const { return t(key); }
    VDict t_all(const std::string& key) const;
    Value bundle(const std::string& code) const;
    VDict bundles_dict() const;
    void register_bundle(const std::string& name, const std::map<std::string, VDict>& data);
    std::string tb(const std::string& name, const std::string& key) const;
    VDict tb_all(const std::string& name, const std::string& key) const;
    std::vector<std::string> bundle_names() const;
    void drop_bundle(const std::string& name);
    std::string fmt_all(const std::string& key) const;
    std::string detect();
    void reload();
    void set_bundles(const std::map<std::string, VDict>& b);
};
I18n& i18n();
std::string t(const std::string& key);
std::string tr(const std::string& key);
VDict t_all(const std::string& key);
std::string lang();
std::string set_lang(const std::string& code);
std::vector<std::string> langs();

}  // namespace vapor
