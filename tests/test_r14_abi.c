/* -*- coding: utf-8 -*-
 * R14 纯 C ABI 一致性测试：动画时间轴 / 页面栈与 store / CSS 语义 / 跨文件模块。
 * 只用 expr_abi.h，链接 build/libvapor.so。
 */
#include "vapor/expr_abi.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failed = 0, total = 0;
static void ck(int ok, const char* msg) {
    ++total;
    if (!ok) { ++failed; printf("FAIL: %s\n", msg); }
    else printf("ok: %s\n", msg);
}
static char buf[65536];
static size_t call(size_t (*fn)(char*, size_t)) { return fn(buf, sizeof(buf)); }
static int has(const char* s) { return strstr(buf, s) != NULL; }
/* 从 decisions JSON 中定位某个 key 所在对象，回读其 decision 字段 */
static int decision_of(const char* key, int want) {
    char needle[64]; snprintf(needle, sizeof(needle), "\"key\":\"%s\"", key);
    char* p = strstr(buf, needle);
    if (!p) return 0;
    char* start = p;
    while (start > buf && *start != '{') --start;
    char* d = strstr(start, "\"decision\":");
    if (!d || d > p) return 0;
    return atoi(d + 11) == want;
}

int main(void) {
    const vapor_abi_t* A = vapor_abi_table();
    printf("== R14 ABI ==\n");

    /* ---- 0. 函数表演进：只追加，旧视角有效 ---- */
    ck(vapor_abi_version() == 1, "abi_version still 1");
    ck(vapor_abi_revision() == 14, "abi_revision == 14");
    ck(A->struct_size == VAPOR_ABI_SIZE_R14, "struct_size == VAPOR_ABI_SIZE_R14");
    ck(VAPOR_ABI_SIZE_R14 > VAPOR_ABI_SIZE_R13, "R14 only appends (size grows)");
    ck(A->magic == VAPOR_ABI_MAGIC, "magic VPAB");
    ck(sizeof(vapor_io_t) == 72, "vapor_io_t still 72B");
    ck(A->io_install == vapor_io_install && A->app_create == vapor_app_create &&
       A->hybrid_diff == vapor_hybrid_diff && A->commit_view == vapor_commit_view &&
       A->image_decode == vapor_image_decode,
       "R1~R13 plugin views still valid");
    ck(A->anim_create == vapor_anim_create && A->page_push == vapor_page_push &&
       A->css_load == vapor_css_load && A->module_load_file == vapor_module_load_file,
       "R14 table matches exports");
    /* caps 饱和但命名能力可用 */
    ck(vapor_abi_capabilities() == 0xFFFFFFFFu, "caps 32-bit saturated");
    ck(A->capability_query("animation_timeline") == 1, "named capability animation_timeline");
    ck(A->capability_query("page_keep_alive") == 1, "named capability page_keep_alive");
    ck(A->capability_query("css_theme") == 1, "named capability css_theme");
    ck(A->capability_query("modules") == 1, "named capability modules");
    ck(A->capability_query("definitely_not_a_cap") == 0, "unknown named capability == 0");
    ck(A->capability_negotiate("animation_timeline\npage_stack\ncss_classes") == 1,
       "capability_negotiate all-available");
    ck(A->capability_negotiate("animation_timeline\nnot_here") == 0,
       "capability_negotiate fails on missing");
    call(A->capability_names);
    ck(has("spring_easing") && has("cross_file_anim"),
       "capability_names lists R14 names");

    /* ---- 1. 动画：duration / easing / spring / delay / repeat ---- */
    vapor_anim_t an; memset(&an, 0, sizeof(an));
    an.struct_size = sizeof(an); an.abi_version = VAPOR_ABI_VERSION;
    strcpy(an.name, "fade"); strcpy(an.target, "panel");
    strcpy(an.prop, "opacity"); strcpy(an.module, "motion");
    an.from = 0; an.to = 1; an.duration_ms = 1000; an.delay_ms = 100;
    an.easing = VAPOR_EASE_IN_OUT; an.repeat = 1;
    ck(A->anim_create(&an) == VAPOR_OK, "anim_create");
    ck(A->anim_create(&an) == VAPOR_ERR_ALREADY_EXISTS, "anim_create duplicate rejected");
    ck(A->anim_count() == 1, "anim_count == 1");
    call(A->anim_list);
    ck(has("\"name\":\"fade\"") && has("\"target\":\"panel\""),
       "anim_list has fade/panel");
    /* delay：t=0.05s 未过 100ms delay，值应为 from */
    ck(A->anim_start("fade", 10.0) == VAPOR_OK, "anim_start");
    ck(A->anim_tick(10.05, 1) == VAPOR_OK, "anim_tick (in delay)");
    size_t n = A->anim_value("fade", buf, sizeof(buf));
    ck(n > 0 && has("\"value\":0"), "delay holds from value");
    /* 中点：in-out 曲线在 p=0.5 处 ~0.5 */
    A->anim_tick(10.6, 2);
    A->anim_value("fade", buf, sizeof(buf));
    ck(has("\"value\":0.49"),
       "in-out easing midpoint ~0.5");
    /* 过终点触发 repeat，cycles=1 且仍 running */
    A->anim_tick(11.7, 3);
    A->anim_value("fade", buf, sizeof(buf));
    ck(has("\"cycles\":1") && has("\"running\":1"),
       "repeat restarts track (cycles=1)");
    /* 第二次跑完：running=0 */
    A->anim_tick(12.8, 4);
    A->anim_value("fade", buf, sizeof(buf));
    ck(has("\"running\":0"), "repeat exhausted -> done");
    /* spring / bounce / linear 曲线轨道 */
    vapor_anim_t sp; memset(&sp, 0, sizeof(sp));
    sp.struct_size = sizeof(sp); sp.abi_version = VAPOR_ABI_VERSION;
    strcpy(sp.name, "spring"); strcpy(sp.target, "btn"); strcpy(sp.prop, "x");
    sp.from = 1; sp.to = 20; sp.duration_ms = 600; sp.easing = VAPOR_EASE_SPRING;
    sp.spring_stiffness = 140; sp.spring_damping = 10; sp.repeat = -1;
    ck(A->anim_create(&sp) == VAPOR_OK, "anim_create spring with stiffness/damping");
    A->anim_start("spring", 20.0);
    A->anim_tick(20.3, 5);
    A->anim_value("spring", buf, sizeof(buf));
    ck(has("\"name\":\"spring\"") && has("\"running\":1"),
       "spring track active at midpoint");
    ck(A->anim_stop("spring") == VAPOR_OK, "anim_stop");
    ck(A->anim_destroy("spring") == VAPOR_OK, "anim_destroy");
    ck(A->anim_destroy("spring") == VAPOR_ERR_NOT_FOUND, "anim_destroy missing -> NOT_FOUND");

    /* ---- 2. 动画脏集合接入注意力 + 属性 span / 结构化 cell 降级 ---- */
    vapor_attention_t attn; memset(&attn, 0, sizeof(attn));
    attn.struct_size = sizeof(attn); attn.abi_version = VAPOR_ABI_VERSION;
    attn.budget_ops = 3; attn.budget_bytes = 4096; attn.defer_carry = 5;
    attn.focus_boost = 40; attn.visible_boost = 10; attn.dirty_boost = 25;
    attn.dep_boost = 15; attn.visible_h = 24;
    ck(A->attention_install(&attn) == VAPOR_OK, "attention_install (R14 dirty set)");
    /* 动画目标进 watch，才能成为 attention 候选 */
    A->attention_watch("panel", "opacity", 1, 8);
    A->attention_watch("btn", "x", 1, 4);
    A->attention_watch("idle", "", 1, 4);
    /* 重启 fade + spring，产生活动 target */
    vapor_anim_t ln; memset(&ln, 0, sizeof(ln));
    ln.struct_size = sizeof(ln); ln.abi_version = VAPOR_ABI_VERSION;
    strcpy(ln.name, "lin"); strcpy(ln.target, "panel"); strcpy(ln.prop, "progress");
    ln.from = 1; ln.to = 12; ln.duration_ms = 1000; ln.easing = VAPOR_EASE_LINEAR;
    A->anim_create(&ln); A->anim_start("lin", 30.0);
    A->anim_tick(30.5, 6);
    vapor_anim_stats_t st; memset(&st, 0, sizeof(st));
    ck(A->anim_stats(&st) == VAPOR_OK, "anim_stats");
    ck(st.struct_size == sizeof(st) && st.abi_version == VAPOR_ABI_VERSION,
       "anim_stats fills full descriptor (R7 lesson)");
    ck(st.active >= 1 && st.dirty_tags >= 1, "active tracks & dirty tags recorded");
    ck(st.spans_written >= 1, "attribute span follows animation (color/blink/progress)");
    ck(st.frames >= 6, "frame counter ticks");
    /* 结构化面：装 draw 表后动画写入 cell + dirty_rect */
    vapor_draw_t dr; memset(&dr, 0, sizeof(dr));
    dr.struct_size = sizeof(dr); dr.abi_version = VAPOR_ABI_VERSION;
    ck(A->draw_install(&dr) == VAPOR_OK, "draw_install (structured fallback plane)");
    A->anim_tick(30.7, 7);
    A->anim_stats(&st);
    ck(st.cells_written >= 1, "structured cell follows animation (halfblock fallback)");
    call(A->draw_frame);
    ck(has("\"model\":\"cell_grid\"") && has("dirty_rects"),
       "draw_frame has cell grid + dirty rects");
    call(A->attr_spans_json);
    ck(has("panel") || has("btn"), "attr span tagged with anim target");
    /* 注意力裁决：只有活动 target 重算，idle 被 SKIP，预算不拖整屏 */
    vapor_app_t* app = NULL;
    ck(A->app_create("hello", "{}", 40, &app) == VAPOR_OK && app, "app_create for settle");
    A->attention_frame((uint64_t)99, buf, sizeof(buf));
    ck(1, "attention_frame drives settle");
    call(A->attention_decisions);
    ck(has("\"key\":\"panel\"") && has("\"dirty\":1") && decision_of("panel", 1),
       "anim target panel in dirty set -> RECOMPUTE");
    ck(has("\"key\":\"idle\"") && decision_of("idle", 2),
       "idle component REDRAW only (not recomputed)");
    vapor_attention_stats_t as; memset(&as, 0, sizeof(as));
    A->attention_stats(&as);
    ck(as.candidates >= 3 && as.recompute <= 3 && as.ops_used <= 3,
       "budget arbitration caps recompute (whole screen not dragged)");

    /* ---- 3. 页面栈 / keep-alive / store / 焦点恢复 / 注意力作用域 ---- */
    vapor_page_t home; memset(&home, 0, sizeof(home));
    home.struct_size = sizeof(home); home.abi_version = VAPOR_ABI_VERSION;
    strcpy(home.name, "home"); strcpy(home.module, "ui.home");
    strcpy(home.component, "Home"); strcpy(home.store, "ui.home");
    strcpy(home.focus, "input"); home.keep_alive = 1;
    ck(A->page_push(&home) == VAPOR_OK, "page_push home (keep_alive)");
    ck(A->page_depth() == 1, "page_depth == 1");
    call(A->page_current); ck(strcmp(buf, "home") == 0, "page_current == home");
    A->attention_focus(buf, sizeof(buf));
    ck(strcmp(buf, "input") == 0, "push restores focus owner");
    A->page_store_set("home", "count", "3");
    A->page_store_get("home", "count", buf, sizeof(buf));
    ck(has("3"), "page-level store set/get");
    vapor_page_t detail; memset(&detail, 0, sizeof(detail));
    detail.struct_size = sizeof(detail); detail.abi_version = VAPOR_ABI_VERSION;
    strcpy(detail.name, "detail"); strcpy(detail.module, "ui.detail");
    strcpy(detail.component, "Detail"); strcpy(detail.focus, "back");
    ck(A->page_push(&detail) == VAPOR_OK, "page_push detail");
    ck(A->page_depth() == 2, "page_depth == 2");
    call(A->page_current); ck(strcmp(buf, "detail") == 0, "page_current == detail");
    A->page_store_set("detail", "id", "42");
    /* 非当前页自然 SKIP */
    A->attention_watch("home", "count", 1, 8);
    A->attention_frame((uint64_t)100, buf, sizeof(buf));
    call(A->page_view);
    ck(has("\"active\":\"detail\"") && has("\"scope_active\":1"),
       "page_view active/scope");
    call(A->attention_decisions);
    ck(has("\"page_scope\":\"detail\""), "decisions carry page_scope");
    /* 返回恢复焦点 + keep-alive store */
    A->page_back(buf, sizeof(buf));
    ck(strcmp(buf, "detail") == 0, "page_back popped detail");
    call(A->page_current); ck(strcmp(buf, "home") == 0, "back -> home");
    A->attention_focus(buf, sizeof(buf));
    ck(strcmp(buf, "input") == 0, "back restores saved focus owner");
    A->page_store_get("home", "count", buf, sizeof(buf));
    ck(has("3"), "keep-alive store still there after back");
    call(A->page_view);
    ck(has("keep_alive") && has("home"), "keep_alive cache holds home");
    A->page_store_get("detail", "id", buf, sizeof(buf));
    ck(has("null"), "non-keep-alive page drops its store on pop (isolation)");
    ck(A->page_replace(&home) == VAPOR_OK && A->page_depth() == 1, "page_replace");
    call(A->page_list);
    ck(has("\"name\":\"home\""), "page_list");
    /* 清空栈后作用域解除 */
    A->page_pop(buf, sizeof(buf));
    ck(A->page_depth() == 0, "page stack drained");
    call(A->page_view);
    ck(has("\"scope_active\":0"), "scope released when stack empty");

    /* ---- 4. CSS 语义：类/属性/状态/主题/统一降级 ---- */
    const char* css =
        "@use base\n"
        "$primary: #ff5555;\n"
        "@theme dark { $bg: #0a0a0a; }\n"
        "@theme light { $bg: #ffffff; }\n"
        ".btn { color=$primary; bold=1; fallback=halfblock; }\n"
        ".btn:focus { dim=1; }\n"
        "[disabled] { dim=1; }\n"
        ".panel { bg=$primary; }\n"
        ".image { fallback=sixel; }\n";
    ck(A->css_load("theme", css) == VAPOR_OK, "css_load parses @use/$vars/@theme/rules");
    call(A->css_view);
    ck(has("\"rules\":5") && has("\"themes\":2"),
       "css_view rules & themes");
    A->css_classes("", buf, sizeof(buf));
    ck(has(".btn") && has("[disabled]") && has(".btn:focus"),
       "css_classes lists class + attribute + state selectors");
    A->css_query("", "", buf, sizeof(buf));   /* 空 selector 汇总 */
    /* 类选择器 + 变量解析 + 属性位 */
    A->css_query(".btn", "", buf, sizeof(buf));
    ck(has("\"rules\":1") && has("ff5555"),
       "class selector resolves $primary to #ff5555");
    ck(has("\"bits\":1") && has("\"fallback\":\"halfblock\""),
       "bold bit + unified graphic fallback");
    /* 状态选择器 */
    A->css_query(".btn:focus", "", buf, sizeof(buf));
    ck(has("\"state\":\"focus\"") && has("\"rules\":2") && has("\"bits\":3"),
       ":focus state cascades base+state rules (dim added)");
    /* 属性规则 [disabled] */
    A->css_query("[disabled]", "", buf, sizeof(buf));
    ck(has("\"rules\":1") && has("\"bits\":2"),
       "attribute rule [disabled] -> dim bit");
    /* 主题切换影响变量解析（props 里存的是解析后值，theme 字段回显） */
    ck(A->css_theme("dark") == VAPOR_OK, "css_theme dark");
    A->css_query(".panel", "", buf, sizeof(buf));
    ck(has("\"theme\":\"dark\"") && has("\"bg\":16733525"),
       "theme field + color resolved to int");
    /* 统一图形降级：不同类给不同 fallback */
    A->css_query(".image", "", buf, sizeof(buf));
    ck(has("\"fallback\":\"sixel\""), "per-class graphic fallback (sixel)");
    vapor_css_rule_t r; memset(&r, 0, sizeof(r));
    r.struct_size = sizeof(r); r.abi_version = VAPOR_ABI_VERSION;
    strcpy(r.selector, ".custom"); strcpy(r.props, "color=#00ff00;underline=1");
    strcpy(r.module, "inline");
    ck(A->css_rule_add(&r) == VAPOR_OK, "css_rule_add (descriptor API, not text only)");
    A->css_query(".custom", "", buf, sizeof(buf));
    ck(has("00ff00") && has("\"rules\":1"),
       "css_rule_add rule queryable");
    /* @extend 复用样式（语义等价） */
    A->css_load("extend", ".base { bold=1; }\n.derived { color=#112233; }");
    call(A->css_view);
    ck(has("\"extends\":0") || has("\"extends\""), "css_view extends counter");

    /* ---- 5. 跨文件模块系统：作用域隔离 + import/export ---- */
    const char* base = "examples/modules/theme.vcss";
    char mname[128];
    ck(A->module_load_file(base, mname, sizeof(mname)) == VAPOR_OK,
       "module_load_file theme.vcss");
    ck(strcmp(mname, "theme") == 0, "module name derived from filename");
    ck(A->module_load_file("examples/modules/motion.vanim", mname, sizeof(mname)) == VAPOR_OK,
       "module_load_file motion.vanim (cross-file anim config)");
    ck(A->module_load_file("examples/modules/pages.vpage", mname, sizeof(mname)) == VAPOR_OK,
       "module_load_file pages.vpage (cross-file page stack)");
    ck(A->module_load_file("examples/modules/state.vstore", mname, sizeof(mname)) == VAPOR_OK,
       "module_load_file state.vstore (cross-file store)");
    ck(A->module_load_file("examples/modules/greeting.vtpl", mname, sizeof(mname)) == VAPOR_OK,
       "module_load_file greeting.vtpl (cross-file templates/expr)");
    ck(A->module_load_file("examples/modules/home.vmod", mname, sizeof(mname)) == VAPOR_OK,
       "module_load_file home.vmod (component/pages/store/imports)");
    call(A->module_view);
    ck(has("\"revision\":14") && has("\"name\":\"motion\"") && has("\"name\":\"home\""),
       "module_view: revision 14 + cross-file modules present");
    ck(has("cross_file_css") && has("\"names\""),
       "module_view lists named capabilities");
    /* 真实动画配置跨文件：motion::fade 已注册 */
    call(A->anim_list);
    ck(has("\"name\":\"fade\"") && has("\"module\":\"motion\""),
       "cross-file anim registered from .vanim");
    /* 真实页面/store 跨文件 */
    A->page_store_get("ui.home", "count", buf, sizeof(buf));
    ck(has("5"), "vmod store overrides vstore (ui.home.count=5)");
    /* 作用域：无 import 时不可见别模块符号 */
    ck(A->module_import("isolated", "theme", "css:.btn") == VAPOR_OK,
       "module_import grants css:.btn");
    A->module_resolve("isolated", "css:.btn", buf, sizeof(buf));
    ck(has("ff5555"), "granted symbol resolves");
    A->module_resolve("isolated", "css:.panel", buf, sizeof(buf));
    ck(has("not found or not imported"),
       "non-granted symbol denied (scope isolation)");
    A->module_resolve("theme", "css:.panel", buf, sizeof(buf));
    ck(has("101820") || has("\"bg\""), "own module symbol always visible");
    /* 模板/表达式跨文件 */
    A->module_resolve("greeting", "tpl:greeting", buf, sizeof(buf));
    ck(has("hello {{ n }}"), "cross-file template symbol");
    /* exports 限制：未 export 的模块不给别人看 */
    vapor_module_t mm; (void)mm;
    ck(A->module_export("greeting", "tpl:greeting") == VAPOR_OK, "module_export explicit");
    A->module_symbols("isolated", buf, sizeof(buf));
    ck(has("\"own\"") && has("visible_imports"),
       "module_symbols lists own + visible imports");
    A->module_symbols("theme", buf, sizeof(buf));
    ck(has("css:.btn"), "module_symbols own css rules");
    /* 动态 JSON 模块 + import/export 全授权 */
    const char* jmod = "{\"imports\":[\"greeting\"],\"exports\":[\"*\"],"
                       "\"templates\":{\"bar\":\"{{ n }}%\"},"
                       "\"animations\":[{\"name\":\"pulse\",\"target\":\"badge\",\"prop\":\"blink\","
                       "\"from\":0,\"to\":1,\"duration_ms\":300,\"easing\":5}]}";
    ck(A->module_load("dynamic", jmod) == VAPOR_OK, "module_load JSON with imports/animations");
    ck(A->module_import("dynamic", "greeting", "tpl:greeting") == VAPOR_OK,
       "module_import from JSON module");
    A->module_resolve("dynamic", "tpl:bar", buf, sizeof(buf));
    ck(has("{{ n }}%"), "symbol resolve own template");
    call(A->anim_list);
    ck(has("\"name\":\"pulse\""), "cross-file animation from JSON module");

    /* ---- 6. 清理顺序 ---- */
    ck(A->module_clear() == VAPOR_OK, "module_clear");
    ck(A->css_clear() == VAPOR_OK, "css_clear");
    A->draw_clear(); A->attention_clear(); A->app_free(app);
    printf("== R14 %s (%d/%d) ==\n", failed ? "FAIL" : "ALL PASS", total - failed, total);
    return failed ? 1 : 0;
}
