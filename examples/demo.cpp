// Vapor C++ 综合演示：响应式 / 模板指令 / 事件 / 颜色 / SGR / Markdown / OR IR
#include "vapor/vapor.hpp"
#include <iostream>
#include <cstring>

using namespace vapor;

int main() {
    color.set_mode("truecolor");
    std::cout << "-- color --\n" << color.demo() << "\n\n";

    Style st = Style().fg("#60dcd2").bold().underline();
    std::cout << "-- sgr --\n" << st.apply("styled text") << "\n";
    std::cout << "parse: " << sgr::parse("\033[1;31m").repr() << "\n";
    std::cout << "strip: " << sgr::strip("\033[1m" "abc" "\033[0m") << "\n\n";

    // 经典 VDOM 路径：v-if / v-for / :bind / @click
    ComponentSpec spec;
    spec.with_data([](State&) -> VDict {
            return {{"n", Value(2)}, {"items", Value::list({Value("alpha"), Value("beta")})}};
        })
        .tpl("count {{ n }}\n"
             "v-if=n>1 big\n"
             "v-else small\n"
             "- {{ x }} v-for='x in items'\n"
             "[ + ] @click=inc(1)")
        .with_typed_methods({
            {"inc", [](State& s, VList a) -> Value {
                long long n = s.get("n").integer() + (a.empty() ? 1 : a[0].integer());
                s.set("n", Value(n));
                return Value(n);
            }}
        });
    auto comp = ui::define_component(spec);
    auto app = ui::create_app(comp, {}, 40);
    std::cout << "-- vdom --\n" << app->render() << "\n";
    app->dispatch("click", "n1");
    std::cout << "-- after click --\n" << app->render() << "\n\n";

    // Vapor 编译路径：零运行期 VNode，编译期指令 + 段级缓存
    ComponentSpec vspec;
    vspec.with_data([](State&) -> VDict { return {{"n", Value(1)}}; })
         .tpl("hello {{ n }}\nstatic line")
         .vapor_mode(true);
    auto vapp = ui::create_app(ui::define_component(vspec), {}, 40);
    std::cout << "-- vapor --\n" << vapp->render() << "\n";
    std::cout << "info: " << vapp->vapor_info().repr() << "\n";
    vapp->set("n", 9);
    std::cout << vapp->render() << "\n";
    std::cout << "stats: " << vapp->vapor_stats().repr() << "\n\n";

    // i18n / Markdown / 文档
    std::cout << "-- i18n --\n" << t("ok") << " / " << set_lang("zh") << " " << t("ok") << "\n";
    std::cout << "-- md --\n" << md::render("# Title\n\n- a long long long long long line of text", 24) << "\n";
    std::cout << "-- components --\n";
    std::cout << "registered: " << components().size() << "\n\n";

    // OR 纯数据 IR（与 Python 版 Vapor.build() 的 .or 文件逐字段互通）
    std::string src = build("hello {{ n }}\nstatic line", "demo.or");
    Value v = verify_or(src);
    std::cout << "-- or --\n" << v.repr() << "\n";
    auto prog = load_or("demo.or");
    std::cout << "loaded: " << (prog ? prog->info().repr() : "none") << "\n";
    std::cout << "manifest: " << or_info("demo.or").repr() << "\n";

    // 声明式多变体：构建期各编一份程序，运行期按 selector 一次查表切换
    auto bd = define_branches("Card", "mode", {
        BranchDef("list", Value("- {{ n }} items")),
        BranchDef("grid", Value("grid of {{ n }}")),
        BranchDef("main", Value("hello {{ n }}"))}, "main");
    std::string msrc = build(bd, "demo_multi.or", {}, true);
    std::cout << "multivariant: " << verify_or(msrc).repr() << "\n";
    auto mprog = load_or("demo_multi.or");
    auto mapp = create_app(or_value(mprog), {}, 40);
    mapp->state->set("n", Value(3));
    std::cout << "  default: " << mapp->render() << "\n";
    mapp->state->set("mode", Value("grid"));
    std::cout << "  grid   : " << mapp->render() << "\n";
    mapp->state->set("mode", Value("list"));
    std::cout << "  list   : " << mapp->render() << "\n";
    std::cout << "  stats  : " << or_stats(mapp.get()).repr() << "\n\n";

    // Unicode / 数值 / JSON / 宿主注入
    std::cout << "-- unicode --\n";
    std::cout << "NFC e+accent: " << normalize("e\u0301")
              << " | NFKD ﬁ: " << normalize("\ufb01", "NFKD")
              << " | casefold: " << casefold("Stra\u00dfe") << "\n";
    std::cout << "len(中文)=" << unicode_len("中文")
              << " width(红)=" << char_width(0x7ea2)
              << " graphemes=" << graphemes("e\u0301").size() << "\n";
    std::cout << "-- numeric --\n";
    std::cout << "exprtk: " << numeric_eval("sqrt(x^2)+sin(0)+max(1,2)", {{"x", 3.0}}) << "\n";
    std::cout << "-- json --\n";
    std::cout << json_dumps(json_loads("{\"a\":1,\"b\":[true,null]}")) << "\n";
    std::cout << "-- host --\n";
    host::vfs_write("/a.txt", "vfs data");
    std::cout << "vfs: " << host::vfs_read("/a.txt")
              << " | info: " << host::vfs_info().repr() << "\n";
    std::cout << "-- app extra --\n";
    std::cout << "size: " << app->size().repr()
              << " | snapshot keys: " << app->snapshot().fields().size() << "\n";

    // 模板表达式扩展 ABI：C++ 薄封装注册的函数自动进入所有 {{ }} 表达式
    ext::register_function("demo_triple", [](std::vector<Value> a) -> Value {
        return Value(a.empty() ? 0 : a[0].integer() * 3);
    }, 1, 1, "demo_triple(x) -> 3*x");
    ext::register_constant("DEMO_K", Value(7));
    ext::Context abi_ctx;
    std::cout << "-- expr abi --\n";
    std::cout << "abi v" << vapor_abi_version()
              << " caps=" << vapor_abi_capabilities()
              << " | demo_triple(DEMO_K)=" << ext::evaluate("demo_triple(DEMO_K)", abi_ctx.get()).str()
              << " | ext_count=" << ext::count() << "\n";
    ext::unregister("demo_triple"); ext::unregister("DEMO_K");

    // R2 数据面：模板 → .or JSON IR → 校验
    size_t n = vapor_or_build("hello {{ n }}", nullptr, 0);
    std::string orsrc(n, '\0');
    vapor_or_build("hello {{ n }}", orsrc.data(), n);
    size_t vn = vapor_or_verify(orsrc.data(), orsrc.size() - 1, nullptr, 0);
    std::string vj(vn, '\0');
    vapor_or_verify(orsrc.data(), orsrc.size() - 1, vj.data(), vn);
    char sha[65];
    vapor_sha256_hex("abc", 3, sha);
    std::cout << "-- host abi (R2) --\n";
    std::cout << "abi_caps=" << vapor_abi_capabilities()
              << " table_size=" << vapor_abi_table()->struct_size
              << " | or_verify=" << (vj.find("\"ok\":true") != std::string::npos)
              << " | sha256(abc)=" << std::string(sha).substr(0, 8) << "...\n";

    // R3：纯 C ABI 驱动的 App 控制面 + 自定义组件
    vapor_component_desc_t cd{};
    cd.struct_size = sizeof(cd); cd.abi_version = VAPOR_ABI_VERSION;
    cd.name = "demo_tag";
    cd.render = +[](void*, vapor_component_ctx_t* c, vapor_value_t** out) -> vapor_status_t {
        vapor_value_t* n = nullptr;
        vapor_ctx_eval(c, "n", &n);
        std::string s = "demo_tag n=" + std::to_string(vapor_value_get_int(n));
        *out = vapor_value_str(s.c_str());
        vapor_value_release(n);
        return VAPOR_OK;
    };
    vapor_component_register(&cd);
    vapor_app_t* a3 = nullptr;
    vapor_app_create_json("{\"__vnode__\":true,\"tag\":\"demo_tag\",\"props\":{},"
                          "\"children\":[],\"text\":\"\",\"on\":{},\"key\":null}",
                          "{\"n\":8}", 40, &a3);
    size_t a3n = vapor_app_render(a3, nullptr, 0);
    std::string a3buf(a3n, '\0');
    vapor_app_render(a3, a3buf.data(), a3n);
    std::cout << "-- app abi (R3) --\n";
    std::cout << "table_size=" << vapor_abi_table()->struct_size
              << " components=" << vapor_component_count()
              << " | frame=" << a3buf.c_str() << "\n";
    vapor_app_free(a3);
    vapor_component_unregister("demo_tag");

    // R4：caps + 图形意图旁路（默认 halfblock 零重构退化）
    vapor_caps_t caps{};
    caps.struct_size = sizeof(caps); caps.abi_version = VAPOR_ABI_VERSION;
    caps.backend = VAPOR_GB_HALFBLOCK; caps.probe_epoch = 1;
    vapor_caps_install(&caps);
    vapor_app_t* a4 = nullptr;
    vapor_app_create_json("{\"__vnode__\":true,\"tag\":\"image\",\"props\":{},"
                          "\"children\":[],\"text\":\"\",\"on\":{},\"key\":null}",
                          "{}", 40, &a4);
    size_t a4n = vapor_app_render(a4, nullptr, 0);
    std::string a4buf(a4n, '\0');
    vapor_app_render(a4, a4buf.data(), a4n);
    std::cout << "-- graphic abi (R4) --\n";
    std::cout << "caps=" << vapor_abi_capabilities()
              << " table_size=" << vapor_abi_table()->struct_size
              << " installed=" << vapor_caps_installed()
              << " | halfblock=" << (a4buf.find("▀") != std::string::npos)
              << " | frame_has_gfx_bytes="
              << (a4buf.find("\033_G") != std::string::npos) << "\n";
    vapor_app_free(a4);
    vapor_caps_clear();

    // R5：属性选择器 + 列 diff（三行各改一个字符 → 一列簇）
    vapor_attr_selector_t sel{};
    vapor_attr_selector_compile("[bold][!dim] #hl @1-3:2", &sel);
    vapor_attr_span_t sp{};
    sp.struct_size = sizeof(sp); sp.abi_version = VAPOR_ABI_VERSION;
    sp.col = 2; sp.w = 1; sp.bits = VAPOR_ATTR_BOLD;
    std::snprintf(sp.tag, sizeof(sp.tag), "hl");
    for (int r = 1; r <= 3; ++r) { sp.row = r; vapor_attr_place(&sp); }
    size_t cn = vapor_col_diff("abc\ndef\nghi", "aXc\ndXf\ngXi", nullptr, 0);
    std::string cbuf(cn, '\0');
    vapor_col_diff("abc\ndef\nghi", "aXc\ndXf\ngXi", cbuf.data(), cn);
    vapor_col_stats_t cs{};
    vapor_col_diff_stats(&cs);
    std::cout << "-- attr abi (R5) --\n";
    std::cout << "caps=" << vapor_abi_capabilities()
              << " table_size=" << vapor_abi_table()->struct_size
              << " | columns=" << cs.columns << " runs=" << cs.runs
              << " | changed=" << cs.changed_lines << " col_cost=" << cs.column_bytes
              << " | bold_span=" << (cbuf.find("\033[1m") != std::string::npos) << "\n";
    vapor_attr_clear();

    // R6：四路注意力信号 → 统一权重/预算裁决
    vapor_attention_t at{};
    at.struct_size = sizeof(at); at.abi_version = VAPOR_ABI_VERSION;
    at.budget_ops = 2; at.focus_boost = 40; at.visible_boost = 10;
    at.dirty_boost = 25; at.dep_boost = 15; at.defer_carry = 9;
    at.probe_bind = 1; at.visible_h = 8;
    vapor_attention_install(&at);
    vapor_attention_focus_set("panel");
    vapor_attention_viewport_set(5, 6);
    vapor_attention_watch("panel", "n,count", 5, 3);
    vapor_attention_watch("chart", "data", 6, 2);
    int32_t dirty[6] = {2, 3, 5, 7, 9, 20};
    vapor_attention_dirty_rows(dirty, 6);
    size_t an = vapor_attention_frame(1, nullptr, 0);
    std::string abuf(an, '\0');
    vapor_attention_frame(1, abuf.data(), an);
    vapor_attention_stats_t ast{};
    vapor_attention_stats(&ast);
    std::cout << "-- attention abi (R6) --\n";
    std::cout << "caps=" << vapor_abi_capabilities()
              << " table_size=" << vapor_abi_table()->struct_size
              << " | dirty=" << ast.dirty_rows << " in_view=" << ast.dirty_in_view
              << " | recompute=" << ast.recompute << " defer=" << ast.defer
              << " | focus=" << ast.focus_owner << "\n";
    vapor_attention_clear();

    // R7：固定 worker pool —— 并行昂贵纯计算，commit/pty 仍单线程串行
    vapor_parallel_t pl{};
    pl.struct_size = sizeof(pl); pl.abi_version = VAPOR_ABI_VERSION;
    pl.max_workers = 2; pl.deadline_ms = 60; pl.queue_capacity = 64;
    pl.flags = VAPOR_PARALLEL_FLAG_BIND_COST;
    vapor_parallel_install(&pl);
    vapor_task_stats_t pst{};
    vapor_task_stats(&pst);
    uint64_t pepoch = pst.epoch;
    const char* eval_in = "{}\n1 + 2\n";
    vapor_task_desc_t td{};
    td.struct_size = sizeof(td); td.abi_version = VAPOR_ABI_VERSION;
    td.kind = VAPOR_TASK_EXPR_EVAL; td.lane = VAPOR_LANE_FOCUS;
    td.cost = 32; td.epoch = pepoch;
    std::strncpy(td.key, "eval", sizeof(td.key) - 1);
    td.input = eval_in; td.input_len = std::strlen(eval_in);
    uint64_t tid = 0;
    vapor_task_submit(&td, &tid);
    vapor_task_wait(0.0, 60);
    vapor_task_result_t tr{};
    char tbytes[256] = {0};
    size_t tneeded = 0;
    vapor_task_take(tid, &tr, tbytes, sizeof(tbytes), &tneeded);
    vapor_task_stats(&pst);
    std::cout << "-- parallel abi (R7) --\n";
    std::cout << "caps=" << vapor_abi_capabilities()
              << " table_size=" << vapor_abi_table()->struct_size
              << " | workers=" << pst.workers << " done=" << pst.done
              << " | lane_focus=" << pst.lane_focus
              << " | eval_status=" << tr.status << " payload='" << tbytes << "'\n";
    vapor_parallel_clear();

    // R9：收口 —— cost 真实耗时剖析 / effect 归属反查 / 重放队列计数
    vapor_parallel_t p9{};
    p9.struct_size = sizeof(p9); p9.abi_version = VAPOR_ABI_VERSION;
    p9.max_workers = 2; p9.deadline_ms = 60;
    vapor_parallel_install(&p9);
    vapor_parallel_cost_observe(VAPOR_TASK_GRAPHIC_ENCODE, 120.0);
    vapor_parallel_effect_owner("effect:0", "panel");
    size_t cpn = vapor_parallel_cost_profile(nullptr, 0);
    std::string cbuf9(cpn, '\0');
    vapor_parallel_cost_profile(cbuf9.data(), cpn);
    std::cout << "-- replay abi (R9) --\n";
    std::cout << "caps=" << vapor_abi_capabilities()
              << " table_size=" << vapor_abi_table()->struct_size
              << " | replay_applied=" << vapor_parallel_replay_applied()
              << " replay_dropped=" << vapor_parallel_replay_dropped()
              << "\n | cost_profile=" << cbuf9.c_str() << "\n";
    vapor_parallel_replay_drain();
    vapor_parallel_clear();

    // R10：契约闭环 —— 滚动 / 终端杂项 / 响应式只读诊断 / 统一 trace 总线
    vapor_scroll_t sc{};
    sc.struct_size = sizeof(sc); sc.abi_version = VAPOR_ABI_VERSION;
    vapor_scroll_install(&sc);
    vapor_term_misc_t misc{};
    misc.struct_size = sizeof(misc); misc.abi_version = VAPOR_ABI_VERSION;
    vapor_term_misc_install(&misc);
    vapor_trace_sink_t sink{};
    sink.struct_size = sizeof(sink); sink.abi_version = VAPOR_ABI_VERSION;
    vapor_trace_sink_install(&sink);
    char sbuf10[4096];
    vapor_scroll_apply("aaa\nbbb", "aaa\nccc", 0, sbuf10, sizeof(sbuf10));
    vapor_term_misc_emit(2, "");                      // bell
    vapor_scroll_stats_t st10{};
    vapor_scroll_stats(&st10);
    vapor_app_t* a10 = nullptr;
    vapor_app_create("line {{ n }}", "{\"n\":1}", 40, &a10);
    size_t d10 = vapor_reactive_diag(a10, nullptr, 0);
    std::string diag10(d10, '\0');
    vapor_reactive_diag(a10, diag10.data(), d10);
    size_t h10 = vapor_trace_history(nullptr, 0);
    std::string his10(h10, '\0');
    vapor_trace_history(his10.data(), h10);
    std::cout << "-- runtime abi (R10) --\n";
    std::cout << "caps=" << vapor_abi_capabilities()
              << " table_size=" << vapor_abi_table()->struct_size
              << " | scroll_ops=" << st10.scroll_ops
              << " host_scrolls=" << st10.host_scrolls
              << " | trace_records=" << his10.size() << " bytes"
              << "\n | reactive_diag=" << diag10.c_str() << "\n";
    vapor_app_free(a10);
    vapor_trace_sink_clear();
    vapor_term_misc_clear();
    vapor_scroll_clear();

    // R11：结构化绘制面（C1/C2/C3）+ D3 探测可配
    vapor_draw_t dr{};
    dr.struct_size = sizeof(dr); dr.abi_version = VAPOR_ABI_VERSION;
    vapor_draw_install(&dr);                       // 不装回调：只走引擎内部网格
    int32_t lay = 0;
    vapor_draw_layer(2, 1, &lay);
    vapor_draw_cell(lay, 1, 1, 0x4E2D, 2, 1, 0, 0);   // 宽字符 → width=0 占位符
    vapor_draw_cell(lay, 1, 3, 'A', 1, -1, -1, 0);
    vapor_draw_dirty_rect(lay, 0, 0, 2, 9);
    vapor_graphic_t gh{};
    gh.struct_size = sizeof(gh); gh.abi_version = VAPOR_ABI_VERSION;
    gh.id = 99001; gh.row = 3; gh.col = 5; gh.w = 4; gh.h = 2; gh.z = 7;
    gh.source = "demo-rgba"; gh.format = 3; gh.epoch = 1;
    vapor_graphic_create(&gh);
    vapor_draw_compose();                          // 零 ANSI 字节
    size_t g11 = vapor_draw_frame(nullptr, 0);
    std::string grid11(g11, '\0');
    vapor_draw_frame(grid11.data(), g11);
    std::cout << "-- structured draw abi (R11) --\n";
    std::cout << "caps=" << vapor_abi_capabilities()
              << " table_size=" << vapor_abi_table()->struct_size
              << " | graphics=" << vapor_graphic_count()
              << " | grid=" << grid11.c_str() << "\n";
    vapor_graphic_destroy(99001);
    vapor_draw_clear();

    // R13：命名能力 / 语法扩展 / 真实图像解码 / 超链接对象
    char ebuf[1024];
    vapor_expr_expand("f\"n={1+2}\"", ebuf, sizeof(ebuf));
    vapor_hyperlink_t hl{};
    hl.id = 9001; hl.url = "https://example.com"; hl.row = 0; hl.col = 0;
    hl.width = 12; hl.z = 1; hl.epoch = 1;
    vapor_hyperlink_create(&hl);
    const unsigned char png[] = {
        0x89,0x50,0x4e,0x47,0x0d,0x0a,0x1a,0x0a,0x00,0x00,0x00,0x0d,0x49,0x48,0x44,0x52,
        0x00,0x00,0x00,0x01,0x00,0x00,0x00,0x01,0x08,0x06,0x00,0x00,0x00,0x1f,0x15,0xc4,
        0x89,0x00,0x00,0x00,0x0d,0x49,0x44,0x41,0x54,0x08,0xd7,0x63,0xf8,0xcf,0xc0,0x50,
        0x0f,0x00,0x04,0x85,0x01,0x80,0x84,0xa9,0x8c,0x21,0x00,0x00,0x00,0x00,0x49,0x45,
        0x4e,0x44,0xae,0x42,0x60,0x82
    };
    size_t dn = vapor_image_decode(png, sizeof(png), nullptr, 0);
    std::string dec(dn, '\0');
    vapor_image_decode(png, sizeof(png), dec.data(), dn);
    size_t c13 = vapor_commit_view(nullptr, 0);
    std::string cv13(c13, '\0');
    vapor_commit_view(cv13.data(), c13);
    std::cout << "-- r13 abi --\n";
    std::cout << "revision=" << vapor_abi_revision()
              << " caps=" << vapor_abi_capabilities()
              << " named_caps=" << vapor_capability_count()
              << " parser_provider=" << vapor_capability_query("parser_provider")
              << " | expand=" << ebuf
              << "\n | image_decode=" << dec.c_str()
              << "\n | commit=" << cv13.c_str() << "\n";
    vapor_hyperlink_destroy(9001);
    return 0;
}
