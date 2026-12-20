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
#include "tty.hpp"             // TTY 生命周期/差分刷帧/键鼠窄腰（原 vaportui 包）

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

// TTY 窄腰函数（原配套 vaportui 包）已并入本包，实现集中在 vaportui_detail
// 命名空间。由于 XEN_EXPORT_FN 用 #name 作为导出名，这里用显式字符串名调用
// exportFn，保证导出名与原包完全一致（init/finish/...），x 脚本零改动。
namespace vt = vaportui_detail;

// x-lang ABI 2 入口：一键导出所有普通 C++ 函数。
// 引擎层 8 个函数导出到 `vapor` 模块；TTY 窄腰 11 个函数同时导出到
// `vapor`（官方统一入口）与 `vaportui`（兼容原配套包脚本，无需改动）。
extern "C" void lax_extension_register(LaxVM* vm) {
    // ---- 引擎层：模板/求值/ANSI/Markdown/颜色 ----
    XEN_EXPORT_FN("vapor", vp_version)
    XEN_EXPORT_FN("vapor", vp_tui_version)
    XEN_EXPORT_FN("vapor", vp_render)
    XEN_EXPORT_FN("vapor", vp_eval)
    XEN_EXPORT_FN("vapor", vp_strip)
    XEN_EXPORT_FN("vapor", vp_width)
    XEN_EXPORT_FN("vapor", vp_md)
    XEN_EXPORT_FN("vapor", vp_paint)

    // ---- TTY 窄腰：生命周期/差分刷帧/键鼠/resize ----
    // 导出名保持与原 vaportui 包一致（init/finish/...），x 脚本零改动。
#define EXPORT_TTY(mod)                                              \
    XenABI::exportFn(vm, mod, "init",        &vt::init);              \
    XenABI::exportFn(vm, mod, "finish",      &vt::finish);            \
    XenABI::exportFn(vm, mod, "set_autosize",&vt::set_autosize);      \
    XenABI::exportFn(vm, mod, "mouse",       &vt::mouse);             \
    XenABI::exportFn(vm, mod, "cols",        &vt::cols);              \
    XenABI::exportFn(vm, mod, "rows",        &vt::rows);              \
    XenABI::exportFn(vm, mod, "draw",        &vt::draw);              \
    XenABI::exportFn(vm, mod, "pad",         &vt::pad);               \
    XenABI::exportFn(vm, mod, "clip",        &vt::clip);              \
    XenABI::exportFn(vm, mod, "beep",        &vt::beep);              \
    XenABI::exportFn(vm, mod, "getkey",      &vt::getkey);
    EXPORT_TTY("vapor")
    EXPORT_TTY("vaportui")
#undef EXPORT_TTY
}
