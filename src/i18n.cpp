// -*- coding: utf-8 -*-
#include "vapor/i18n.hpp"
#include "vapor/util.hpp"
#include <cstdlib>

namespace vapor {

static std::string genv(const char* k) { const char* v = std::getenv(k); return v ? v : ""; }

static std::map<std::string, VDict> default_bundles() {
    return {
        {"zh", {{"app.title", Value("Vapor 终端界面")}, {"ok", Value("确定")},
                {"cancel", Value("取消")}, {"yes", Value("是")}, {"no", Value("否")},
                {"save", Value("保存")}, {"exit", Value("退出")}, {"help", Value("帮助")},
                {"loading", Value("加载中")}, {"error", Value("错误")}}},
        {"en", {{"app.title", Value("Vapor Terminal UI")}, {"ok", Value("OK")},
                {"cancel", Value("Cancel")}, {"yes", Value("Yes")}, {"no", Value("No")},
                {"save", Value("Save")}, {"exit", Value("Exit")}, {"help", Value("Help")},
                {"loading", Value("Loading")}, {"error", Value("Error")}}},
        {"ru", {{"app.title", Value("Терминал Vapor")}, {"ok", Value("ОК")},
                {"cancel", Value("Отмена")}, {"yes", Value("Да")}, {"no", Value("Нет")},
                {"save", Value("Сохранить")}, {"exit", Value("Выход")}, {"help", Value("Помощь")},
                {"loading", Value("Загрузка")}, {"error", Value("Ошибка")}}}
    };
}

static std::string detect_lang() {
    for (const char* var : {"VAPOR_LANG", "LC_ALL", "LC_MESSAGES", "LANG"}) {
        std::string v = lower(genv(var));
        if (v.empty()) continue;
        if (v.rfind("zh", 0) == 0) return "zh";
        if (v.rfind("ru", 0) == 0) return "ru";
        if (v.rfind("en", 0) == 0 || v.rfind("c", 0) == 0) return "en";
    }
    return "en";
}

I18n& i18n() {
    static I18n inst = [] {
        I18n x;
        x.bundles = default_bundles();
        x.current = detect_lang();
        return x;
    }();
    return inst;
}
std::string I18n::set_lang(const std::string& code) {
    std::string c = lower(code);
    if (bundles.count(c)) current = c;
    return current;
}
std::vector<std::string> I18n::langs() const {
    std::vector<std::string> o;
    for (auto& kv : bundles) o.push_back(kv.first);
    return o;
}
std::vector<std::string> I18n::available() const { return langs(); }
std::string I18n::name(const std::string& code) const {
    if (code == "zh") return "Chinese";
    if (code == "en") return "English";
    if (code == "ru") return "Russian";
    return code;
}
std::string I18n::native(const std::string& code) const {
    if (code == "zh") return "中文";
    if (code == "en") return "English";
    if (code == "ru") return "Русский";
    return code;
}
std::string I18n::flag(const std::string& code) const {
    if (code == "zh") return "🇨🇳";
    if (code == "en") return "🇬🇧";
    if (code == "ru") return "🇷🇺";
    return "🏳";
}
std::string I18n::t(const std::string& key) const {
    auto b = bundles.find(current);
    if (b != bundles.end()) { auto it = b->second.find(key); if (it != b->second.end()) return it->second.str(); }
    auto e = bundles.find("en");
    if (e != bundles.end()) { auto it = e->second.find(key); if (it != e->second.end()) return it->second.str(); }
    return key;
}
VDict I18n::t_all(const std::string& key) const {
    VDict o;
    for (auto& kv : bundles) { auto it = kv.second.find(key); o[kv.first] = it == kv.second.end() ? Value(key) : it->second; }
    return o;
}
Value I18n::bundle(const std::string& code) const {
    auto it = bundles.find(code);
    return it == bundles.end() ? Value() : Value::dict(it->second);
}
VDict I18n::bundles_dict() const {
    VDict o;
    for (auto& kv : bundles) o[kv.first] = Value::dict(kv.second);
    return o;
}
void I18n::register_bundle(const std::string& name, const std::map<std::string, VDict>& data) { named[name] = data; }
std::string I18n::tb(const std::string& name, const std::string& key) const {
    auto n = named.find(name);
    if (n == named.end()) return t(key);
    auto b = n->second.find(current);
    if (b != n->second.end()) { auto it = b->second.find(key); if (it != b->second.end()) return it->second.str(); }
    auto e = n->second.find("en");
    if (e != n->second.end()) { auto it = e->second.find(key); if (it != e->second.end()) return it->second.str(); }
    return key;
}
VDict I18n::tb_all(const std::string& name, const std::string& key) const {
    auto n = named.find(name);
    if (n == named.end()) return t_all(key);
    VDict o;
    for (auto& kv : n->second) { auto it = kv.second.find(key); o[kv.first] = it == kv.second.end() ? Value(key) : it->second; }
    return o;
}
std::vector<std::string> I18n::bundle_names() const {
    std::vector<std::string> o;
    for (auto& kv : named) o.push_back(kv.first);
    return o;
}
void I18n::drop_bundle(const std::string& name) { named.erase(name); }
std::string I18n::fmt_all(const std::string& key) const {
    std::string o;
    for (auto& kv : t_all(key)) o += kv.first + ": " + kv.second.str() + "\n";
    return o;
}
std::string I18n::detect() { current = detect_lang(); return current; }
void I18n::reload() { bundles = default_bundles(); current = detect_lang(); }
void I18n::set_bundles(const std::map<std::string, VDict>& b) {
    for (auto& kv : b) bundles[kv.first] = kv.second;
}

std::string t(const std::string& key) { return i18n().t(key); }
std::string tr(const std::string& key) { return i18n().t(key); }
VDict t_all(const std::string& key) { return i18n().t_all(key); }
std::string lang() { return i18n().lang(); }
std::string set_lang(const std::string& code) { return i18n().set_lang(code); }
std::vector<std::string> langs() { return i18n().langs(); }

}  // namespace vapor
