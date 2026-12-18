/* -*- coding: utf-8 -*-
 * R3 组件渲染器插件示例：纯 C dlopen 插件，用传入的 vapor_abi_t 注册自定义 tag。
 *
 *   gcc -std=c99 -shared -fPIC -I../../include -o vapor_component_plugin.so vapor_component_plugin.c
 *
 * 宿主 vapor_plugin_load() 后即可用 JSON VNode 挂 "plugtag"；
 * vapor_plugin_unload() 会按注册区间精确回滚（组件与扩展函数一起注销）。
 * 插件本身不链接引擎、不引用任何 C++ 类型。
 */
#include "vapor/expr_abi.h"
#include <string.h>

static const vapor_abi_t* ABI = NULL;

static vapor_status_t VAPOR_CALL render_plugtag(void* user,
                                                vapor_component_ctx_t* ctx,
                                                vapor_value_t** out) {
    (void)user;
    char tag[64];
    ABI->ctx_tag(ctx, tag, sizeof(tag));
    if (strcmp(tag, "plugtag") != 0) *out = ABI->value_str("wrong-tag");
    else *out = ABI->value_str("from-plugin");
    return VAPOR_OK;
}

VAPOR_API vapor_status_t VAPOR_CALL vapor_plugin_init(const vapor_abi_t* abi,
                                                      uint32_t ver, void** out_user) {
    if (!abi || abi->abi_version != VAPOR_ABI_VERSION || abi->magic != VAPOR_ABI_MAGIC)
        return VAPOR_ERR_BAD_VERSION;
    if (abi->struct_size < VAPOR_ABI_SIZE_R3 || ver != VAPOR_ABI_VERSION)
        return VAPOR_ERR_BAD_VERSION;
    if (!abi->component_register || !abi->ctx_tag) return VAPOR_ERR_UNSUPPORTED;
    ABI = abi;
    vapor_component_desc_t d;
    memset(&d, 0, sizeof(d));
    d.struct_size = sizeof(d);
    d.abi_version = VAPOR_ABI_VERSION;
    d.name = "plugtag";
    d.render = &render_plugtag;
    d.doc = "plugtag -> 'from-plugin'";
    if (out_user) *out_user = NULL;
    return abi->component_register(&d);
}
