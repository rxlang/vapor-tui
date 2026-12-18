// vapor.cpp - x-lang 原生包 @rxlang/vapor 的薄包装层
//
// 策略：vapor 引擎本身是几十个 .cpp + C 源（utf8proc）的完整 C++17 库，
// 公共 API 是 C ABI 函数表，无法被 XEN_EXPORT_FN 直接导出。这里写一层
// ABI2 友好的普通 C++ 函数（std::string / int / double 签名），内部调用
// vapor 引擎，再用 XEN_EXPORT_FN 一键导出到 x 脚本的 `vapor` 模块。
//
// 编译：由 .c++/Makefile 把本文件 + ../../src/*.cpp + third_party/utf8proc.c
//       一起链进单个 .so（x-lang pack 只收集预编译产物，不重编）。

#include "abi2.h"              // x-lang 注入（ABI_DIR）
#include "vapor/vapor.hpp"     // vapor 门面（../include）

#include <string>

namespace {

// ---- 版本与元信息 ---------------------------------------------------------
std::string vp_version() { return vapor::version; }
std::string vp_tui_version() { return vapor::tui_version; }

// ---- 模板渲染 -------------------------------------------------------------
// 用 Vapor 编译期指令路径渲染一个内联模板，初始 state 来自键值。
// 例：vp_render("hello {{ n }}", "n", "7") -> "hello 7"
std::string vp_render(std::string tpl, std::string key, std::string val) {
    try {
        vapor::ComponentSpec spec;
        spec.with_data([key, val](vapor::State&) -> vapor::VDict {
                vapor::VDict d;
                if (!key.empty()) d[key] = vapor::Value(val);
                return d;
            })
            .tpl(tpl)
            .vapor_mode(true);
        auto comp = vapor::ui::define_component(spec);
        auto app = vapor::ui::create_app(comp, {}, 0);
        return app->render();
    } catch (const std::exception& e) {
        return std::string("<VaporError: ") + e.what() + ">";
    }
}

// ---- 表达式求值 -----------------------------------------------------------
// 走 expr_ext::evaluate，支持 vapor 内建函数与 math_eval 等。
std::string vp_eval(std::string expr) {
    try {
        return vapor::ext::evaluate(expr).str();
    } catch (const std::exception& e) {
        return std::string("<VaporError: ") + e.what() + ">";
    }
}

// ---- ANSI / SGR -----------------------------------------------------------
std::string vp_strip(std::string s) { return vapor::sgr::strip(s); }
int vp_width(std::string s) { return vapor::disp_width(s); }

// ---- Markdown 渲染 --------------------------------------------------------
std::string vp_md(std::string text, int width) {
    try {
        return vapor::md::render(text, width > 0 ? width : 80, false);
    } catch (const std::exception& e) {
        return std::string("<VaporError: ") + e.what() + ">";
    }
}

// ---- 颜色 -----------------------------------------------------------------
std::string vp_paint(std::string text, std::string spec) {
    try {
        return vapor::ui::paint(text, vapor::Value(spec));
    } catch (const std::exception& e) {
        return std::string("<VaporError: ") + e.what() + ">";
    }
}

} // namespace

// x-lang ABI 2 入口：一键导出所有普通 C++ 函数到 `vapor` 模块。
extern "C" void lax_extension_register(LaxVM* vm) {
    XEN_EXPORT_FN("vapor", vp_version)
    XEN_EXPORT_FN("vapor", vp_tui_version)
    XEN_EXPORT_FN("vapor", vp_render)
    XEN_EXPORT_FN("vapor", vp_eval)
    XEN_EXPORT_FN("vapor", vp_strip)
    XEN_EXPORT_FN("vapor", vp_width)
    XEN_EXPORT_FN("vapor", vp_md)
    XEN_EXPORT_FN("vapor", vp_paint)
}
