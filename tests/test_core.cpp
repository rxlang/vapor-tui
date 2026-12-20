// 轻量自检：与 Python 版关键行为对齐
#include "vapor/vapor.hpp"
#include <fstream>
#include <algorithm>
#include <iostream>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <cstdio>

static int failures = 0;
static void check(bool ok, const std::string& what) {
    if (!ok) { std::cerr << "FAIL: " << what << "\n"; ++failures; }
    else std::cout << "ok: " << what << "\n";
}

int main() {
    using namespace vapor;
    color.set_mode("none");

    // README 等价示例
    ComponentSpec spec;
    spec.with_data([](State&) -> VDict { return {{"n", Value(1)}}; })
        .tpl("hello {{ n }}").vapor_mode(true);
    auto app = ui::create_app(ui::define_component(spec), {}, 40);
    check(app->render() == "hello 1", "hello 1 (vapor path)");
    check(app->set("n", 7) == "hello 7", "set n -> hello 7");
    check(app->frames.size() >= 2, "frames appended on change");

    // 经典 VDOM 路径
    ComponentSpec classic;
    classic.with_data([](State&) -> VDict { return {{"n", Value(3)}}; })
           .tpl("n={{ n }}\nv-if=n>2 big\nv-else small");
    auto a2 = ui::create_app(ui::define_component(classic), {}, 40);
    check(a2->render() == "n=3\nbig", "vdom v-if/v-else");

    // 事件 → 方法 → 响应式重渲染
    ComponentSpec evspec;
    evspec.with_data([](State&) -> VDict { return {{"n", Value(2)}}; })
          .tpl("count {{ n }}\n[ + ] @click=inc(1)")
          .with_typed_methods({{"inc", [](State& s, VList a) -> Value {
              long long n = s.get("n").integer() + (a.empty() ? 1 : a[0].integer());
              s.set("n", Value(n));
              return Value(n);
          }}});
    auto a3 = ui::create_app(ui::define_component(evspec), {}, 40);
    check(a3->render().find("count 2") != std::string::npos, "event app init");
    check(a3->events.size() == 1, "event registered");
    check(a3->dispatch("click", "n1").integer() == 3, "dispatch returns method value");
    check(a3->render().find("count 3") != std::string::npos, "reactive re-render after event");

    // 宽度 / 截断 / 填充（CJK=2，ANSI 不占宽）
    check(disp_width("中文") == 4, "CJK display width");
    check(disp_width("\033[31m红\033[0m") == 2, "ANSI does not count");
    check(clip("中文abc", 5) == "中文a", "clip by display width");
    check(pad("x", 4) == "x   ", "pad");

    // 颜色降级
    color.set_mode("truecolor");
    check(color.code_for(Value("#ff0000"), true) == "\033[38;2;255;0;0m", "truecolor code");
    color.set_mode("256");
    check(color.code_for(Value("#ff0000"), true) == "\033[38;5;196m", "256 color code");
    color.set_mode("none");
    check(color.paint(Value("x"), Value("red")) == "x", "none mode paint");

    // SGR
    check(sgr::parse("\033[1;31m").repr() == "[1, 31]", "sgr parse");
    check(sgr::strip("\033[1mabc\033[0m") == "abc", "sgr strip");
    check(sgr::diff("", "\033[1m") == "\033[1m", "sgr diff prefix");

    // 表达式求值器
    Ctx ctx; install_builtins(ctx);
    ctx["n"] = Value(5);
    check(eval("n + 1", ctx).str() == "6", "eval arithmetic");
    Ctx ctx2 = ctx; ctx2["items"] = Value::list({Value(1), Value(2)});
    check(eval("len(items)", ctx2).str() == "2", "eval builtin");
    check(eval("'yes' if n > 3 else 'no'", ctx).str() == "yes", "eval ternary");

    // 组件注册表 / AutoTable / 编译器 / OR
    check(components().size() >= 20, "builtin components registered");
    check(!auto_table(Value::list({Value::list({Value("a"), Value("bb")})})).empty(), "auto_table");
    auto prog = vapor_compile("hello {{ n }}");
    check(prog->blocks.size() == 1, "vapor compile blocks");
    std::string src = build("hello {{ n }}");
    check(verify_or(src).fields().at("ok").truthy(), "or verify");

    // i18n / tty / size / mouse
    check(!langs().empty(), "i18n langs");
    check(Size(10, 5).area() == 50, "Size area");
    MouseEvent e = mouse_event("LEFT", 5, 12);
    check(e.key == "MOUSE_LEFT:5:12" && e.x() == 12, "MouseEvent");
    check(parse_mouse_seq("\033[<0;12;5M").button == "LEFT", "mouse SGR parse");

    // ---- JSON / 二进制编码 --------------------------------------------------
    Value jv = json_loads("{\"a\":1,\"b\":[\"x\",true,null]}");
    check(jv.fields().at("a").integer() == 1 && jv.fields().at("b").items().size() == 3,
          "json_loads nested");
    check(json_dumps(Value::dict({{"k", Value(1)}})) == "{\"k\":1}", "json_dumps compact");
    check(cbor_decode(cbor_encode(jv)).repr() == jv.repr(), "CBOR round-trip");
    check(msgpack_decode(msgpack_encode(jv)).repr() == jv.repr(), "MessagePack round-trip");
    check(sha256_hex("abc") ==
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "sha256_hex");

    // ---- .or 纯数据 IR（与 Python 版互通结构） -------------------------------
    std::string ir = build("hello {{ n }}\nstatic line", "", {}, true, false, "");
    Value vf = verify_or(ir);
    check(vf.fields().at("ok").truthy() &&
          vf.fields().at("format").str() == "VAPOR-OR-JSON", "or JSON IR verify");
    check(vf.fields().at("checksum").str().size() == 64, "or src_sha");
    auto loaded = load_or([&]{
        std::ofstream("/tmp/vapor_test.or", std::ios::binary) << ir;
        return std::string("/tmp/vapor_test.or");
    }());
    check(loaded && loaded->variants.size() == 1 && loaded->prog->blocks.size() == 2,
          "or load JSON IR zero-compile");
    check(or_info("/tmp/vapor_test.or").fields().at("ok").truthy(), "or_info manifest");
    std::remove("/tmp/vapor_test.or");

    // ---- 声明式多变体 .or（与 Python define_branches/build 对齐） -------------
    auto bd = define_branches("Card", "mode", {
        BranchDef("list", Value("- {{ n }} items")),
        BranchDef("grid", Value("grid of {{ n }}")),
        BranchDef("main", Value("hello {{ n }}"))}, "main", "");
    std::string msrc = build(bd, "/tmp/vapor_multi.or", {}, true);
    Value mvf = verify_or(msrc);
    check(mvf.fields().at("ok").truthy() && mvf.fields().at("variants").items().size() == 3,
          "or multivariant verify");
    auto mprog = load_or("/tmp/vapor_multi.or");
    check(mprog && mprog->variants.size() == 3 && mprog->selector == "mode" &&
          mprog->default_variant == "main", "or multivariant load");
    auto mapp = create_app(or_value(mprog), {}, 40);
    mapp->state->set("n", Value(3));
    check(mapp->render() == "hello 3", "or variant default render");
    mapp->state->set("mode", Value("grid"));
    check(mapp->render() == "grid of 3", "or variant switch grid");
    mapp->state->set("mode", Value("list"));
    check(mapp->render() == "- 3 items", "or variant switch list");
    check(or_stats(mapp.get()).fields().at("current").str() == "list", "or_stats variant");
    std::remove("/tmp/vapor_multi.or");
    ComponentSpec cspec;
    cspec.name = "Card2";
    cspec.tpl("built from component");
    std::string csrc = build(define_component(cspec));
    check(verify_or(csrc).fields().at("ok").truthy() &&
          json_loads(csrc).fields().at("manifest").fields().at("name").str() == "Card2",
          "or build ComponentDef entry");

    // ---- Unicode（utf8proc + utf8cpp） ---------------------------------------
    check(normalize("e\u0301") == "\u00e9", "unicode NFC compose");
    check(normalize("\ufb01", "NFKD") == "fi", "unicode NFKD");
    check(casefold("Stra\u00dfe") == "strasse", "unicode casefold");
    check(unicode_len("\u4e2d\u6587") == 2 && char_width(0x7ea2) == 2,
          "unicode len / width");
    check(is_valid_utf8("中文") && !is_valid_utf8(std::string("\xff", 1)),
          "unicode utf8 validation");
    check(graphemes("e\u0301").size() == 1, "unicode grapheme cluster");
    check(utf16_to_utf8(utf8_to_utf16("中文")) == "中文", "unicode utf16 round-trip");

    // ---- 数值表达式（exprtk） ------------------------------------------------
    check(std::fabs(numeric_eval("sqrt(x^2)+sin(0)+max(1,2)", {{"x", 3.0}}) - 5.0) < 1e-9,
          "numeric_eval exprtk");
    check(numeric_valid("if(x>2,1,0)") && !numeric_valid("x +"), "numeric_valid");
    check(eval("math_eval('sqrt(x^2)+max(1,2)', 3)", ctx).num() == 5.0, "math_eval builtin");

    // ---- 宿主注入面（VFS / 包 / 钩子 / 配置） ---------------------------------
    check(host::vfs_write("/docs/GUIDE.md", "# Guide\n\n- injected\n"), "host vfs_write");
    check(host::vfs_read("/a.txt").empty() && host::vfs_write("/a.txt", "vfs data") &&
          host::vfs_read("/a.txt") == "vfs data", "host vfs read/write");
    check(doc::doc_exists("GUIDE") && doc::doc_read("GUIDE").find("injected") != std::string::npos,
          "VFS-backed doc_read");
    check(eval("vfs['read']('/a.txt')", ctx).str() == "vfs data", "vfs in expression ctx");
    check(eval("pkg['install']('demo')", ctx).truthy() &&
          eval("pkg['list']()", ctx).items().size() == 1, "pkg in expression ctx");
    check(host::configure_json("{\"_CFG\":{\"k\":1}}").truthy() &&
          get("_CFG").fields().at("k").integer() == 1, "host configure_json");

    // ---- 响应式容器 ---------------------------------------------------------
    ReactiveDict rd({{"a", Value(1)}});
    rd.set("b", Value(2));
    check(rd.len() == 2 && rd.get("b").integer() == 2, "ReactiveDict set/get");
    ReactiveList rl({Value(1)});
    rl.append(Value(2)); rl.extend({Value(3)});
    check(rl.len() == 3 && rl.pop().integer() == 3, "ReactiveList append/extend/pop");
    check(reactive(Value::dict({{"x", Value(1)}})).fields().at("x").integer() == 1,
          "reactive(dict)");
    check(prop(Value(7)).integer() == 7, "prop default");

    // ---- App 补齐方法 -------------------------------------------------------
    check(a3->region(2, 1, 4, 2, "box").size() == 3, "App::region");
    check(a3->size().width == 40, "App::size");
    check(a3->set_width(60) == 60, "App::set_width");
    Value snap = a3->snapshot();
    check(snap.fields().count("state") && snap.fields().count("frames"), "App::snapshot");
    check(a3->store("/tmp/vapor_snap.json"), "App::store");
    a3->set("n", 99);
    check(a3->restore("/tmp/vapor_snap.json").fields().count("state"), "App::restore");
    std::remove("/tmp/vapor_snap.json");
    a3->on_key("ENTER", [](VList) { return Value("enter"); });
    check(a3->dispatch_key("ENTER").str() == "enter", "App::on_key/dispatch_key");
    check(!a3->diff().empty() || a3->frames.size() > 1, "App::diff");
    check(!a3->fullscreen("footer", false).empty(), "App::fullscreen");
    check(a3->termux_info().k == Value::K::Dict, "App::termux_info");
    a3->vapor_recompile();
    a3->unmount();
    check(a3->events.empty(), "App::unmount clears events");

    // ---- 顶层门面 -----------------------------------------------------------
    color.set_mode("truecolor");
    check(rgb(1, 2, 3).find("\033[") != std::string::npos, "top-level rgb");
    check(x256(208).find("\033[") != std::string::npos, "top-level x256");
    check(gradient("abc", Value("#ff0000"), Value("#00ff00")).find("abc") != std::string::npos ||
          !gradient("abc", Value("#ff0000"), Value("#00ff00")).empty(), "top-level gradient");
    check(dim(10, 5).area() == 50 && dimensions().width > 0, "top-level dim/dimensions");

    // ---- 模板表达式扩展 ABI（C++ 薄封装 + 依赖分析） ------------------------
    check(vapor_abi_version() == VAPOR_ABI_VERSION &&
          vapor_abi_table()->magic == VAPOR_ABI_MAGIC, "expr ABI table");
    check(ext::register_function("cpp_triple",
              [](std::vector<Value> a) -> Value {
                  return Value(a.empty() ? 0 : a[0].integer() * 3);
              }, 1, 1, "cpp_triple(x) -> 3*x") == VAPOR_OK, "C++ register_function");
    check(ext::register_constant("CPP_K", Value(9)) == VAPOR_OK, "C++ register_constant");
    ext::Context abi_ctx(true);
    check(ext::evaluate("cpp_triple(CPP_K)", abi_ctx.get()).integer() == 27,
          "C++ extension in template expression");
    check(ext::evaluate("cpp_triple(CPP_K) + 1", abi_ctx.get()).integer() == 28,
          "C++ extension result participates in arithmetic");
    check(ext::evaluate("'x'.upper()", abi_ctx.get()).str() == "X",
          "builtin attr still works with ABI installed");
    auto deps = expr_deps("n + cpp_triple(1) + obj.attr");
    check(std::find(deps.begin(), deps.end(), "n") != deps.end() &&
          std::find(deps.begin(), deps.end(), "cpp_triple") == deps.end() &&
          std::find(deps.begin(), deps.end(), "attr") == deps.end(),
          "expr_deps: extension & attribute names excluded");
    check(ext::unregister("cpp_triple") == VAPOR_OK &&
          ext::unregister("CPP_K") == VAPOR_OK, "C++ ext_unregister");
    check(ext::count() == 0, "C++ ext table cleared");

    // ---- R2：IO/终端后端表接入渲染管线 -------------------------------------
    struct IoProbe {
        std::string out, key;
        int flushes = 0;
        double now = 7.25;
    } probe;
    probe.key = "K";
    vapor_io_t io{};
    io.struct_size = sizeof(io);
    io.abi_version = VAPOR_ABI_VERSION;
    io.write = +[](void* u, const char* b, size_t n) -> vapor_status_t {
        auto* p = static_cast<IoProbe*>(u); p->out.append(b, n); return VAPOR_OK;
    };
    io.flush = +[](void* u) -> vapor_status_t { static_cast<IoProbe*>(u)->flushes++; return VAPOR_OK; };
    io.dimensions = +[](void*, int32_t* w, int32_t* h) -> vapor_status_t {
        *w = 100; *h = 30; return VAPOR_OK;
    };
    io.is_tty = +[](void*) -> int32_t { return 1; };
    io.now = +[](void* u) -> double { return static_cast<IoProbe*>(u)->now; };
    io.read_key = +[](void* u, char* buf, size_t cap, double) -> size_t {
        auto& k = static_cast<IoProbe*>(u)->key;
        size_t n = std::min(cap, k.size()); memcpy(buf, k.data(), n);
        k.clear();   // 真实后端不会重复返回同一批字节
        return n;
    };
    io.user = &probe;
    check(vapor_io_install(&io) == VAPOR_OK && vapor_io_installed() == 1, "R2 io_install");
    tty_out("captured");
    check(probe.out == "captured" && probe.flushes >= 1, "R2 io backend captures tty_out");
    check(tty.dimensions(true).width == 100 && tty.height() == 30,
          "R2 io backend supplies dimensions");
    check(tty.read_key(0) == "K", "R2 io backend supplies keyboard");
    check(tty.live == true, "R2 io backend supplies is_tty");

    // ---- 鼠标协议原样穿透回归（Termux SGR 1006 粘连序列） --------------------
    // 截图里的真实负载：4 个滚轮事件一次到达，旧实现会把它当普通键名原样回吐。
    probe.key = "\033[<65;47;39M\033[<65;47;39M\033[<65;47;39M\033[<65;47;40M";
    std::string before_out = probe.out;
    check(tty.read_key(0) == "MOUSE_WHEEL_DOWN:39:47", "粘连序列 1/4 归一");
    check(tty.read_key(0) == "MOUSE_WHEEL_DOWN:39:47", "粘连序列 2/4 归一");
    check(tty.read_key(0) == "MOUSE_WHEEL_DOWN:39:47", "粘连序列 3/4 归一");
    check(tty.read_key(0) == "MOUSE_WHEEL_DOWN:40:47", "粘连序列 4/4 归一");
    check(tty.read_key(0).empty(), "粘连序列消费完无残留");
    check(probe.out == before_out, "归一过程零输出（不回吐协议字节）");
    check(probe.out.find("\033[<") == std::string::npos, "输出不含 ESC[< 协议序列");
    probe.key = "[<0;57;23m";   // 缺 ESC 的半截 SGR 残留
    std::string half = tty.read_key(0);
    check(half != "[<0;57;23m" && half.rfind("MOUSE_", 0) == 0,
          "缺 ESC 的半截序列归一而非原样穿透");
    probe.key = "\033[<65;9;9";  // 真·不完整：等待更多字节，绝不回吐
    check(tty.read_key(0).empty(), "不完整 SGR 序列不回吐原始字节");
    tty._input_buf.clear();
    check(vapor_tty_raw(-1) == 0 && vapor_tty_raw(0) == 0,
          "vapor_tty_raw 查询/恢复在非 tty 下安全");
    check(mouse_event_from_key("MOUSE_WHEEL_DOWN:3:5").wheel, "归一键名还原出 wheel 事件");
    ComponentSpec mspec; mspec.tpl("mouse");
    auto ma = ui::create_app(ui::define_component(mspec), {}, 40);
    int wheel_hits = 0;
    ma->on_wheel([&](const MouseEvent&) { ++wheel_hits; });
    ma->dispatch_key("MOUSE_WHEEL_DOWN:3:5", VList{});
    check(wheel_hits == 1, "归一鼠标键名派发到 on_wheel / HitRegion");
    ComponentSpec clk;
    clk.tpl("clock");
    auto ca = ui::create_app(ui::define_component(clk), {}, 40);
    double seen_now = -1;
    ca->on_frame([&](State&, const VDict& d) {
        auto it = d.find("now"); if (it != d.end()) seen_now = it->second.num();
    });
    ca->frame_tick(0);
    check(std::fabs(seen_now - 7.25) < 1e-9, "R2 io backend clock in frame_tick");
    vapor_io_clear();
    check(vapor_io_installed() == 0, "R2 io_clear");

    // ---- R3：App 控制面 / 组件渲染器接入 C++ 引擎 ----------------------------
    check(vapor_abi_table()->struct_size >= VAPOR_ABI_SIZE_R5 &&
          (vapor_abi_capabilities() & VAPOR_ABI_CAP_APP) &&
          (vapor_abi_capabilities() & VAPOR_ABI_CAP_COMPONENT) &&
          (vapor_abi_capabilities() & VAPOR_ABI_CAP_GRAPHIC) &&
          (vapor_abi_capabilities() & VAPOR_ABI_CAP_FRAME) &&
          (vapor_abi_capabilities() & VAPOR_ABI_CAP_CAPS) &&
          (vapor_abi_capabilities() & VAPOR_ABI_CAP_ATTRS) &&
          (vapor_abi_capabilities() & VAPOR_ABI_CAP_SELECTOR) &&
          (vapor_abi_capabilities() & VAPOR_ABI_CAP_COL_DIFF), "R5 abi table & caps");
    vapor_component_desc_t cdesc{};
    cdesc.struct_size = sizeof(cdesc);
    cdesc.abi_version = VAPOR_ABI_VERSION;
    cdesc.name = "badge";           // 故意覆盖 vnode.cpp 的硬编码 badge 分支
    cdesc.render = +[](void*, vapor_component_ctx_t* c, vapor_value_t** out) -> vapor_status_t {
        vapor_value_t* n = nullptr;
        vapor_ctx_eval(c, "n", &n);
        vapor_value_t* r = vapor_value_str("cpp-badge");
        *out = r;
        vapor_value_release(n);
        return VAPOR_OK;
    };
    check(vapor_component_register(&cdesc) == VAPOR_OK, "R3 component_register");
    vapor_app_t* rap = nullptr;
    check(vapor_app_create("hello {{ n }}", "{\"n\":3}", 40, &rap) == VAPOR_OK,
          "R3 app_create");
    size_t rn = vapor_app_render(rap, nullptr, 0);
    std::string rbuf(rn, '\0');
    vapor_app_render(rap, rbuf.data(), rn);
    check(rbuf.find("hello 3") != std::string::npos, "R3 app_render");
    vapor_app_free(rap);
    vapor_app_t* cap = nullptr;
    vapor_app_create_json("{\"__vnode__\":true,\"tag\":\"badge\",\"props\":{},"
                          "\"children\":[],\"text\":\"\",\"on\":{},\"key\":null}",
                          "{}", 40, &cap);
    size_t cn = vapor_app_render(cap, nullptr, 0);
    std::string cbuf(cn, '\0');
    vapor_app_render(cap, cbuf.data(), cn);
    check(cbuf.find("cpp-badge") != std::string::npos,
          "R3 ABI component overrides hardcoded tag branch");
    vapor_app_free(cap);
    check(vapor_component_unregister("badge") == VAPOR_OK, "R3 component_unregister");

    // 统计
    check(io_stats().bytes_out >= 0, "io_stats");
    std::cout << (failures ? "TESTS FAILED: " : "ALL PASS (") << failures << ")\n";
    return failures ? 1 : 0;
}
