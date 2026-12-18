/* -*- coding: utf-8 -*-
 * R6 演示：纯 C 宿主把四路现成信号收编成一份「本帧注意力裁决」。
 *
 *   gcc -std=c99 -Iinclude examples/attention_host.c libvapor.a \
 *       -lstdc++ -ldl -lm -pthread -o attention_host && ./attention_host
 *
 * 焦点 = 可读 focus owner；视口 = 可见行区间 ∩ 脏行号；
 * 计算 = deps + budget_ops；能力 = probe_bind 把昂贵操作绑到被注意组件。
 */
#include "vapor/expr_abi.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const vapor_abi_t* A = NULL;

static char* frame_json(uint64_t seq) {
    size_t n = A->attention_frame(seq, NULL, 0);
    char* b = (char*)malloc(n);
    A->attention_frame(seq, b, n);
    return b;
}
static char* decisions_json(void) {
    size_t n = A->attention_decisions(NULL, 0);
    char* b = (char*)malloc(n);
    A->attention_decisions(b, n);
    return b;
}
static void print_stats(const char* label) {
    vapor_attention_stats_t st;
    A->attention_stats(&st);
    printf("%-14s candidates=%-3d recompute=%d place=%d redraw=%d defer=%d skip=%d\n"
           "               dirty=%d in_view=%d visible_rows=%d focus='%s' ops=%d bytes=%zu\n",
           label, st.candidates, st.recompute, st.graphic_place, st.redraw,
           st.defer, st.skip, st.dirty_rows, st.dirty_in_view, st.visible_rows,
           st.focus_owner, st.ops_used, st.bytes_used);
}
static void print_top(const char* label) {
    char* d = decisions_json();
    /* 紧凑打印前若干决策：key / weight / decision / reason */
    static const char* names[] = {"SKIP", "RECOMPUTE", "REDRAW", "PLACE", "DEFER"};
    printf("%s\n", label);
    const char* p = d;
    int shown = 0;
    while ((p = strstr(p, "\"key\"")) && shown < 6) {
        char key[40] = {0}; long long w = 0, dec = 0;
        if (sscanf(p, "\"key\": \"%39[^\"]\"", key) != 1) { ++p; continue; }
        /* JSON 字段按字典序：decision/cost 在 key 之前，回退到本对象 '{' 再取 */
        const char* obj = p;
        while (obj > d && *obj != '{') --obj;
        const char* q = strstr(obj, "\"weight\"");
        if (q) sscanf(q, "\"weight\": %lld", &w);
        const char* r = strstr(obj, "\"decision\"");
        if (r) sscanf(r, "\"decision\": %lld", &dec);
        const char* rs = strstr(obj, "\"reason\"");
        char reason[80] = {0};
        if (rs) sscanf(rs, "\"reason\": \"%79[^\"]\"", reason);
        if (w > 0 || dec != 0)
            printf("  %-10s w=%-4lld %-9s %s\n", key, w,
                   (dec >= 0 && dec <= 4) ? names[dec] : "?", reason);
        ++shown;
        p += 5;
    }
    free(d);
}

int main(void) {
    A = vapor_abi_table();
    if (A->struct_size < VAPOR_ABI_SIZE_R6) { fprintf(stderr, "R6 required\n"); return 1; }
    printf("abi table=%u caps=%u attention_bit=%s\n",
           A->struct_size, vapor_abi_capabilities(),
           (vapor_abi_capabilities() & VAPOR_ABI_CAP_ATTENTION) ? "yes" : "no");

    /* 1. 安装统一权重 / 预算面 */
    vapor_attention_t attn;
    memset(&attn, 0, sizeof(attn));
    attn.struct_size = sizeof(attn); attn.abi_version = VAPOR_ABI_VERSION;
    attn.budget_ops = 2;                 /* 一帧只准 2 个组件重算/place */
    attn.budget_bytes = 4096;
    attn.focus_boost = 40; attn.visible_boost = 10;
    attn.dirty_boost = 25; attn.dep_boost = 15;
    attn.capability_cost = 20; attn.defer_carry = 9;
    attn.probe_bind = 1;                 /* 昂贵探测/编码只绑被注意组件 */
    attn.visible_h = 8;
    A->attention_install(&attn);

    /* 2. 四路信号登记 */
    A->attention_focus_set("panel");                  /* 焦点：可读 owner */
    A->attention_viewport_set(5, 6);                  /* 视口：可见 [5,11) */
    A->attention_watch("panel",  "n,count",   5, 3); /* 计算：deps + 行区间 */
    A->attention_watch("chart",  "data,items", 6, 2);
    A->attention_watch("footer", "x",         20, 2);/* 视口外 */
    /* 视口注意力现成件：patch_spans 等价变化行号（宿主/自定义 backend 也可注入） */
    int32_t dirty[] = {2, 3, 5, 7, 9, 20};
    A->attention_dirty_rows(dirty, 6);

    /* 3. 本帧裁决 */
    char* f = frame_json(1); free(f);
    print_stats("frame 1");
    print_top("  decisions:");

    /* 4. 计算注意力：state 变更名命中 deps */
    vapor_app_t* app = NULL;
    A->app_create("line {{ n }}", "{\"n\":1}", 40, &app);
    A->app_on_key(app, "count", "n + 1");
    size_t kn = A->app_dispatch_key(app, "count", "[]", NULL, 0);
    char* kb = (char*)malloc(kn);
    A->app_dispatch_key(app, "count", "[]", kb, kn); free(kb);
    int32_t dirty2[] = {5, 6, 7};
    A->attention_dirty_rows(dirty2, 3);
    f = frame_json(2); free(f);
    print_stats("frame 2 (deps)");
    char* d2 = decisions_json();
    printf("  deps signal in reasons: %s\n", strstr(d2, "deps") ? "yes" : "no");
    free(d2);

    /* 5. defer_carry：被 defer 的组件权重累积，下一帧不会被饿死 */
    int32_t dirty3[] = {5, 6, 7};
    A->attention_dirty_rows(dirty3, 3);
    f = frame_json(3); free(f);
    print_stats("frame 3 (carry)");
    char* d3 = decisions_json();
    const char* cp = strstr(d3, "\"carried\"");
    long long carried = -1;
    if (cp) sscanf(cp, "\"carried\": %lld", &carried);
    printf("  carry visible: %s (first carried=%lld)\n", cp ? "yes" : "no", carried);
    free(d3);

    /* 6. 能力注意力：装 caps 后 <Image> 仍按 halfblock 出帧，attention 不进帧文本 */
    vapor_caps_t caps;
    memset(&caps, 0, sizeof(caps));
    caps.struct_size = sizeof(caps); caps.abi_version = VAPOR_ABI_VERSION;
    caps.backend = VAPOR_GB_HALFBLOCK; caps.probe_epoch = 1;
    A->caps_install(&caps);
    vapor_app_t* ia = NULL;
    A->app_create_json("{\"__vnode__\":true,\"tag\":\"image\",\"props\":{},"
                       "\"children\":[],\"text\":\"\",\"on\":{},\"key\":null}",
                       "{}", 40, &ia);
    size_t tn = A->app_render(ia, NULL, 0);
    char* tb = (char*)malloc(tn); A->app_render(ia, tb, tn);
    printf("image frame has attention bytes: %s\n",
           strstr(tb, "attention") ? "yes" : "no");
    free(tb);
    size_t jn = A->app_json(ia, "debug_trace", NULL, 0);
    char* jb = (char*)malloc(jn); A->app_json(ia, "debug_trace", jb, jn);
    printf("debug_trace shows attention plane: %s\n",
           strstr(jb, "\"attention\"") ? "yes" : "no");
    free(jb);
    A->app_free(ia);
    A->app_free(app);

    /* 7. 清理 */
    A->attention_clear();
    A->caps_clear();
    printf("cleared: installed=%d\n", A->attention_installed());
    return 0;
}
