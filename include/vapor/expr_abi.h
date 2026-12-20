/* -*- coding: utf-8 -*-
 * Vapor C++ — expr_abi.h
 * 模板表达式求值器的稳定 C 扩展 ABI（Application Binary Interface）。
 *
 * 目标：让宿主 / 第三方插件（C、C++、Rust、Python ctypes、dlopen 动态库）
 * 在不包含任何 C++ 头文件、不链接 C++ 运行时的前提下，向 {{ expr }} 模板
 * 表达式注册自定义函数、常量与属性钩子，并直接复用求值引擎。
 *
 * 稳定性规则（v1 冻结）：
 *   1. 所有对外类型都是 opaque 句柄或不透明前缀的 POD 描述符；不暴露 C++ 类型。
 *   2. 描述符与 vapor_abi_t 均以 struct_size / abi_version / magic 打头；
 *      后续版本只能在 vapor_abi_t 末尾追加字段，不得改动已有字段顺序。
 *   3. 所有函数使用 VAPOR_CALL 调用约定，不跨边界抛异常、不跨边界传 STL。
 *   4. 所有权：函数「返回 / 写出」的句柄归调用者，必须 vapor_value_release；
 *      函数「参数」中的句柄一律为借用（borrowed），被调用方不得释放。
 *   5. 错误通过 vapor_status_t + vapor_last_error() 传递，不设 errno 依赖。
 *
 * 两种接入方式：
 *   A. 静态/动态链接：直接调用本头文件声明的 vapor_* 符号。
 *   B. dlopen 插件：导出 vapor_plugin_init（VAPOR_PLUGIN_INIT_NAME），
 *      由 vapor_plugin_load() 调用并传入 vapor_abi_t 函数表；插件只依赖本头文件。
 */
#ifndef VAPOR_EXPR_ABI_H
#define VAPOR_EXPR_ABI_H

#include <stddef.h>
#include <stdint.h>

#if defined(__cplusplus)
extern "C" {
#endif

/* ---- 符号可见性与调用约定（可由构建系统覆盖） ---------------------------- */
#ifndef VAPOR_API
#  if defined(_WIN32) && defined(VAPOR_ABI_BUILD)
#    define VAPOR_API __declspec(dllexport)
#  elif defined(_WIN32)
#    define VAPOR_API __declspec(dllimport)
#  elif defined(VAPOR_ABI_BUILD)
#    define VAPOR_API __attribute__((visibility("default")))
#  else
#    define VAPOR_API
#  endif
#endif
#ifndef VAPOR_CALL
#  if defined(_WIN32)
#    define VAPOR_CALL __cdecl
#  else
#    define VAPOR_CALL
#  endif
#endif

/* ---- 版本 / magic -------------------------------------------------------- */
#define VAPOR_ABI_VERSION_MAJOR 1
#define VAPOR_ABI_VERSION_MINOR 0
#define VAPOR_ABI_VERSION       1u        /* 传给插件与描述符 */
#define VAPOR_ABI_MAGIC         0x56504142u /* "VPAB" */
#define VAPOR_PLUGIN_INIT_NAME  "vapor_plugin_init"
#define VAPOR_PLUGIN_FINI_NAME  "vapor_plugin_fini"

/* 函数表修订号：R1 = 表达式扩展；R2 = 追加 IO / 宿主 / 数据面。
 * abi_version 保持 1（主版本不变），靠 struct_size 判断可用字段，
 * 老插件只访问自己编译时的前部字段，天然向前兼容。 */
#define VAPOR_ABI_REVISION      14u
/* R4 = 图形意图旁路 + 帧边界 + 能力探测；R5 = 属性/选择器/列 diff；abi_version 仍为 1 */

/* 能力位（vapor_abi_capabilities() 返回值） */
#define VAPOR_ABI_CAP_FUNCTION   (1u << 0)  /* 自定义函数 */
#define VAPOR_ABI_CAP_CONSTANT   (1u << 1)  /* 自定义常量 */
#define VAPOR_ABI_CAP_ATTR       (1u << 2)  /* 自定义属性/方法钩子 */
#define VAPOR_ABI_CAP_PLUGIN     (1u << 3)  /* dlopen 插件 */
#define VAPOR_ABI_CAP_EVAL       (1u << 4)  /* 直接求值 */
#define VAPOR_ABI_CAP_DEPS       (1u << 5)  /* 静态依赖分析 */
#define VAPOR_ABI_CAP_JSON       (1u << 6)  /* JSON 互转 */
#define VAPOR_ABI_CAP_IO         (1u << 7)  /* 可注入 IO/终端后端表（R2） */
#define VAPOR_ABI_CAP_HOST       (1u << 8)  /* 可注入宿主服务表（R2） */
#define VAPOR_ABI_CAP_DATA       (1u << 9)  /* 数据面编解码入口（R2） */
#define VAPOR_ABI_CAP_APP        (1u << 10) /* App 控制面（R3） */
#define VAPOR_ABI_CAP_COMPONENT  (1u << 11) /* 组件渲染器 ABI（R3） */
#define VAPOR_ABI_CAP_GRAPHIC    (1u << 12) /* 图形意图旁路 / epoch 注册表（R4） */
#define VAPOR_ABI_CAP_FRAME      (1u << 13) /* 帧边界与 commit 顺序（R4） */
#define VAPOR_ABI_CAP_CAPS       (1u << 14) /* 出口层能力探测 caps_install/detect（R4） */
#define VAPOR_ABI_CAP_ATTRS      (1u << 15) /* 命名属性位掩码 / span 表（R5；R1 的 ATTR 是钩子） */
#define VAPOR_ABI_CAP_SELECTOR   (1u << 16) /* CSS 风格属性选择器（R5） */
#define VAPOR_ABI_CAP_COL_DIFF   (1u << 17) /* 列级脏区 diff，与行级并存可切换（R5） */
#define VAPOR_ABI_CAP_ATTENTION  (1u << 18) /* 组件注意力：焦点/视口/计算/能力统一预算面（R6） */
#define VAPOR_ABI_CAP_PARALLEL   (1u << 19) /* 固定 worker pool：昂贵纯计算并行，commit 仍串行（R7） */
#define VAPOR_ABI_CAP_TASK       (1u << 20) /* 任务图 / epoch / deadline / drain（R7） */
#define VAPOR_ABI_CAP_REPLAY     (1u << 21) /* 边界补齐：epoch 同步 / budget 截断 / host 真接入 / 写状态可观测（R8） */
#define VAPOR_ABI_CAP_REPLAY_QUEUE (1u << 22) /* 写状态 API 主线程重放队列（R9） */
#define VAPOR_ABI_CAP_COST_PROFILE (1u << 23) /* cost 真实耗时剖析替代字节启发式（R9） */
#define VAPOR_ABI_CAP_EFFECT_OWNER (1u << 24) /* effect name 反查组件归属（R9） */
/* R10 用 1<<25~1<<28；剩余 1<<29~1<<31 共 3 位。caps 是位掩码，不是版本号。 */
#define VAPOR_ABI_CAP_SCROLL       (1u << 25) /* 滚动契约表 vapor_scroll_t（B1） */
#define VAPOR_ABI_CAP_TERM_MISC    (1u << 26) /* 终端杂项能力表 vapor_term_misc_t（B2） */
#define VAPOR_ABI_CAP_REACTIVE_DIAG (1u << 27) /* 响应式只读诊断（A5） */
#define VAPOR_ABI_CAP_TRACE_SINK   (1u << 28) /* 统一 trace 总线 / 帧历史（D4） */
/* R11 用尽 caps 剩余 3 位：0xFFFFFFFF = 32 位全 1。C 组模型升级，不再纯追加语义。 */
#define VAPOR_ABI_CAP_CELL_GRID     (1u << 29) /* Cell 网格 + Layer + 脏区 + z-index 合成（C1） */
#define VAPOR_ABI_CAP_DRAW_BUS      (1u << 30) /* 指令总线：backend 拿结构化绘制描述（C2） */
#define VAPOR_ABI_CAP_GRAPHIC_HANDLE (1u << 31) /* 图形句柄化 vapor_graphic_t（C3） */

/* ---- opaque 句柄 --------------------------------------------------------- */
typedef struct vapor_value_s   vapor_value_t;   /* 动态值 */
typedef struct vapor_ctx_s     vapor_ctx_t;     /* 名字 -> 值 上下文 */
typedef struct vapor_plugin_s  vapor_plugin_t;  /* 已加载插件 */
typedef struct vapor_app_s     vapor_app_t;     /* 应用实例（R3） */
typedef struct vapor_component_ctx_s vapor_component_ctx_t; /* 组件渲染上下文（R3，借用） */
struct vapor_abi;                              /* 稳定函数表，定义在下方 */
typedef struct vapor_abi       vapor_abi_t;

/* ---- 状态码 -------------------------------------------------------------- */
typedef enum vapor_status {
    VAPOR_OK                    = 0,
    VAPOR_ERR_INVALID_ARG       = 1,  /* 空指针 / 非法参数 */
    VAPOR_ERR_BAD_VERSION       = 2,  /* struct_size / abi_version 不匹配 */
    VAPOR_ERR_BAD_MAGIC         = 3,
    VAPOR_ERR_NOT_FOUND         = 4,  /* 名字 / 插件不存在 */
    VAPOR_ERR_ALREADY_EXISTS    = 5,  /* 重复注册（未带替换标记） */
    VAPOR_ERR_TYPE_MISMATCH     = 6,  /* 值类型不符 */
    VAPOR_ERR_ARITY             = 7,  /* 参数个数越界 */
    VAPOR_ERR_BUFFER_TOO_SMALL  = 8,  /* 调用者缓冲区不足，*needed 已填 */
    VAPOR_ERR_EVAL              = 9,  /* 表达式求值失败（详见 last_error） */
    VAPOR_ERR_PLUGIN            = 10, /* dlopen / dlsym / init 失败 */
    VAPOR_ERR_INTERNAL          = 11, /* 内部 C++ 异常被拦截 */
    VAPOR_ERR_UNSUPPORTED       = 12  /* 当前构建未启用该能力 */
} vapor_status_t;

/* 与 Value::K 一一对应，数值冻结，新增类型只能追加 */
typedef enum vapor_type {
    VAPOR_TYPE_NONE     = 0,
    VAPOR_TYPE_BOOL     = 1,
    VAPOR_TYPE_INT      = 2,
    VAPOR_TYPE_REAL     = 3,
    VAPOR_TYPE_STR      = 4,
    VAPOR_TYPE_LIST     = 5,
    VAPOR_TYPE_DICT     = 6,
    VAPOR_TYPE_CALLABLE = 7
} vapor_type_t;

/* ---- 回调原型 ------------------------------------------------------------ */
/* 自定义函数：args 为借用句柄数组，*out 写一个新句柄（所有权交回引擎）。
 * 返回非 VAPOR_OK 时，异常被渲染成 "<ExtError: ...>" 字符串，不中断整帧。 */
typedef vapor_status_t (VAPOR_CALL *vapor_ext_fn_t)(
    void* user, const vapor_value_t* const* args, size_t argc, vapor_value_t** out);

/* 自定义属性/方法钩子：self 为借用句柄；命中时写 *out 并返回 VAPOR_OK，
 * 返回 VAPOR_ERR_NOT_FOUND 表示未命中，交由引擎内建属性规则处理。 */
typedef vapor_status_t (VAPOR_CALL *vapor_ext_attr_fn_t)(
    void* user, const vapor_value_t* self, const char* name, vapor_value_t** out);

/* 用户数据析构（注销 / 插件卸载时调用一次；可为空） */
typedef void (VAPOR_CALL *vapor_destroy_fn_t)(void* user);

/* =========================================================================
 * R13 新描述符（caps 已用满 32 位，能力改用「修订号 + 名字字符串」协商）
 * ========================================================================= */
/* D5：插件元数据 + 依赖声明 + 能力协商 */
typedef struct vapor_plugin_meta {
    uint32_t struct_size;
    uint32_t abi_version;
    const char* name;
    const char* version;
    const char* deps;            /* '\n' 分隔的插件名 */
    const char* capabilities;    /* '\n' 分隔的所需能力名 */
    const char* description;
} vapor_plugin_meta_t;

/* D2：parser provider —— 宿主可整体替换/扩展表达式求值后端 */
typedef vapor_status_t (VAPOR_CALL *vapor_parser_eval_fn)(void* user, const char* expr,
                                                          void** out_value);
typedef size_t         (VAPOR_CALL *vapor_parser_deps_fn)(void* user, const char* expr,
                                                          char* buf, size_t cap);
typedef vapor_status_t (VAPOR_CALL *vapor_parser_expand_fn)(void* user, const char* expr,
                                                            char* buf, size_t cap);
typedef struct vapor_parser_provider {
    uint32_t struct_size;
    uint32_t abi_version;
    vapor_parser_eval_fn   eval;    /* 可选：完全接管求值，out 用 vapor_value_t* */
    vapor_parser_expand_fn expand;  /* 可选：语法降级到内建求值器 */
    vapor_parser_deps_fn   deps;    /* 可选：静态依赖分析 */
    void* user;
    vapor_destroy_fn_t destroy;
} vapor_parser_provider_t;

/* C3：OSC8 超链接升格为带 id/placement/生命周期的对象 */
typedef struct vapor_hyperlink {
    uint64_t id;
    const char* url;
    int32_t  row, col, width, z;
    uint64_t epoch;
    vapor_destroy_fn_t delete_cb;
} vapor_hyperlink_t;


/* =========================================================================
 * R2：IO / 终端后端表 vapor_io_t
 * 引擎 → 宿主方向的回调表。安装后 tty_out / read_key / dimensions / is_tty /
 * 帧时钟改走这张表；未安装或回调为空的项回落引擎自带 POSIX 实现。
 * 引擎 clone 整张表（含 user 的生命周期由 destroy 负责），调用者不必长期持表。
 * ========================================================================= */
typedef struct vapor_io {
    uint32_t struct_size;   /* = sizeof(vapor_io_t) */
    uint32_t abi_version;   /* = VAPOR_ABI_VERSION */
    /* 输出：必须能接受任意字节（含 NUL 与 CSI/OSC 控制符）；返回非 OK 时引擎记
     * last_error 并回落 stdout，不会抛异常到渲染管线。 */
    vapor_status_t (VAPOR_CALL *write)(void* user, const char* bytes, size_t n);
    vapor_status_t (VAPOR_CALL *flush)(void* user);
    /* 键盘：写入 buf（最多 cap 字节，可含 NUL），返回实际字节数；0 = 无输入。 */
    size_t         (VAPOR_CALL *read_key)(void* user, char* buf, size_t cap, double timeout);
    /* 尺寸：写 w/h；返回 NOT_FOUND 表示宿主不提供，回落后备探测。 */
    vapor_status_t (VAPOR_CALL *dimensions)(void* user, int32_t* w, int32_t* h);
    int32_t        (VAPOR_CALL *is_tty)(void* user);   /* 1 = 真终端，0 = 非 TTY */
    double         (VAPOR_CALL *now)(void* user);       /* 单调秒，用于帧/耗时统计 */
    void*          user;
    vapor_destroy_fn_t destroy;
} vapor_io_t;

/* =========================================================================
 * R2：宿主服务表 vapor_host_t
 * 用「group.method(args) -> value」一个分派回调覆盖 vfs / pkg / mpx / debug /
 * host / cfg 等全部宿主对象，避免把 20+ 个方法逐个冻进 ABI。
 * 语义对齐 _bindings.py 的「宿主注入对象字典」：引擎按 group 生成 dict of VFn，
 * 调用时转成 (group, method, args)；返回 VAPOR_ERR_NOT_FOUND 表示该 group/method
 * 不提供，引擎回落到中性默认实现（内存 VFS / 包注册表 / 调试日志）。
 * ========================================================================= */
typedef vapor_status_t (VAPOR_CALL *vapor_host_call_fn)(
    void* user, const char* group, const char* method,
    const vapor_value_t* const* args, size_t argc, vapor_value_t** out);
typedef int32_t (VAPOR_CALL *vapor_host_probe_fn)(void* user, const char* group);

typedef struct vapor_host {
    uint32_t struct_size;
    uint32_t abi_version;
    vapor_host_call_fn  call;    /* 必填 */
    vapor_host_probe_fn probe;   /* 可选：1 = 该 group 由宿主提供 */
    void* user;
    vapor_destroy_fn_t destroy;
} vapor_host_t;

/* =========================================================================
 * R10 新描述符（全部 struct_size + abi_version 打头；不改动任何既有描述符）
 * ========================================================================= */
/* B1 滚动契约表：二选一契约里选「引擎持 ring buffer + 视口」，宿主通过回调接管
 * 滚动区/滚动动作/scrollback。vapor_io_t 冻结 72B，故必须另开新表。 */
typedef vapor_status_t (VAPOR_CALL *vapor_scroll_region_fn)(void* user, int32_t top, int32_t bottom);
typedef vapor_status_t (VAPOR_CALL *vapor_scroll_move_fn)(void* user, int32_t n, int32_t down);
typedef size_t         (VAPOR_CALL *vapor_scroll_view_fn)(void* user, int32_t top,
                                                          char* buf, size_t cap);
typedef vapor_status_t (VAPOR_CALL *vapor_scroll_attach_fn)(void* user, int64_t ring_size);
typedef struct vapor_scroll {
    uint32_t struct_size;
    uint32_t abi_version;
    vapor_scroll_region_fn set_region;   /* CSI {top};{bottom}r 由引擎生成后交 io.write */
    vapor_scroll_move_fn   scroll;       /* CSI nS / nT */
    vapor_scroll_view_fn   view;         /* 宿主提供 scrollback 视口内容（可选） */
    vapor_scroll_attach_fn attach;       /* 通知宿主 ring buffer 容量变化（可选） */
    void* user;
    vapor_destroy_fn_t destroy;
} vapor_scroll_t;
#define VAPOR_SCROLL_SIZE_V1      sizeof(vapor_scroll_t)

typedef struct vapor_scroll_stats {
    uint32_t struct_size;
    uint32_t abi_version;
    int64_t  scroll_ops;          /* 真实调用点：scroll_shift / decstbm */
    int32_t  region_top, region_bottom;
    int64_t  ring_size;
    int32_t  viewport_top, viewport_h;
    int32_t  attached;
    int64_t  host_scrolls;        /* 宿主 scroll 回调成功次数 */
} vapor_scroll_stats_t;

/* B2 终端杂项能力表：别塞进 io 表。emit 函数由引擎拼好 OSC/CSI 交 io.write。 */
typedef vapor_status_t (VAPOR_CALL *vapor_misc_fn)(void* user, const char* bytes, size_t n);
typedef struct vapor_term_misc {
    uint32_t struct_size;
    uint32_t abi_version;
    vapor_misc_fn clipboard;      /* OSC52 */
    vapor_misc_fn title;          /* OSC0/2 */
    vapor_misc_fn bell;           /* BEL */
    vapor_misc_fn cursor;         /* DECSCUSR 形状 / 显隐 */
    vapor_misc_fn raw_mode;       /* raw mode 归属通知 */
    void* user;
    vapor_destroy_fn_t destroy;
} vapor_term_misc_t;

/* D4 trace 总线 sink：汇 debug_trace / task_trace / attention / io_stats / GraphicError */
typedef vapor_status_t (VAPOR_CALL *vapor_trace_emit_fn)(void* user, const char* source,
                                                         const char* message, double now);
typedef struct vapor_trace_sink {
    uint32_t struct_size;
    uint32_t abi_version;
    vapor_trace_emit_fn emit;
    void* user;
    vapor_destroy_fn_t destroy;
} vapor_trace_sink_t;

/* =========================================================================
 * R11：C 组模型升级（结构化绘制面）—— 用户明确允许放宽红线：
 *  新表旁路让 backend 拿结构化描述，write 降级 raw passthrough 逃生舱。
 *  既有 vapor_io_t / tty_out 调用点 / 旧字节路径仍保留为回落，不删不改。
 * ========================================================================= */
/* C2 指令总线：backend 拿结构化绘制描述而非拼好的 CSI/OSC 字节串。
 * 五个回调都在主线程 compose 期触发；raw 是唯一字节逃生舱。 */
typedef vapor_status_t (VAPOR_CALL *vapor_draw_cell_fn)(void* user, int32_t layer,
        int32_t row, int32_t col, uint32_t cp, int32_t width,
        int32_t fg, int32_t bg, uint32_t attrs);
typedef vapor_status_t (VAPOR_CALL *vapor_draw_rect_fn)(void* user, int32_t layer,
        int32_t r0, int32_t c0, int32_t r1, int32_t c1);
typedef vapor_status_t (VAPOR_CALL *vapor_draw_layer_fn)(void* user, int32_t layer, int32_t z);
typedef vapor_status_t (VAPOR_CALL *vapor_draw_compose_fn)(void* user,
        const char* desc_json, size_t n);
typedef vapor_status_t (VAPOR_CALL *vapor_draw_raw_fn)(void* user,
        const char* bytes, size_t n);
typedef struct vapor_draw {
    uint32_t struct_size;
    uint32_t abi_version;
    vapor_draw_cell_fn  draw_cell;
    vapor_draw_rect_fn  dirty_rect;
    vapor_draw_layer_fn layer_begin;
    vapor_draw_compose_fn compose;
    vapor_draw_raw_fn   raw;
    void* user;
    vapor_destroy_fn_t  destroy;
} vapor_draw_t;

/* C3 图形句柄化：与帧 diff 联动的稳定对象（id/placement/z/epoch/数据源）。
 * R13 起 source_kind=1 的内存载荷可由 vapor_image_decode / graphic_from_image
 * 经 stb_image 真实解码与重采样；此处只放描述串，像素走结构化绘制面。 */
typedef struct vapor_graphic {
    uint32_t struct_size;
    uint32_t abi_version;
    uint64_t id;
    int32_t  row, col, w, h, z;
    const char* source;
    int32_t  source_kind;      /* 0=path 1=mem 2=host_cb 3=url */
    int32_t  format;           /* 0=auto 1=png 2=jpeg 3=rgba */
    uint64_t epoch;
    void*    user;
    vapor_destroy_fn_t delete_cb;
} vapor_graphic_t;

/* D3 能力探测可配：自定义查询序列（\n 分隔）与 XTVERSION 白名单（\n 分隔） */
typedef struct vapor_probe_config {
    uint32_t struct_size;
    uint32_t abi_version;
    const char* queries;             /* \n 分隔，空 = 用内置序列 */
    const char* xtversion_whitelist; /* \n 分隔的 term 名→backend 提示 */
    int32_t  timeout_ms;             /* 0 = 内置短超时 */
    int32_t  flags;
} vapor_probe_config_t;

/* 数据面格式：value_encode / value_decode 共用 */
typedef enum vapor_data_format {
    VAPOR_DATA_JSON    = 0,  /* UTF-8 文本 */
    VAPOR_DATA_CBOR    = 1,
    VAPOR_DATA_MSGPACK = 2,
    VAPOR_DATA_UBJSON  = 3,
    VAPOR_DATA_BASE64  = 4,  /* encode: 字符串值→base64 文本；decode: 反向 */
    VAPOR_DATA_REPR    = 5   /* 仅 encode：Python repr() 形式文本 */
} vapor_data_format_t;

/* =========================================================================
 * R3：组件渲染器描述符
 * 自定义 tag 的渲染结果：一个字符串值（按 \n 拆行）或字符串列表值。
 * ctx 是借用句柄，只在 render 回调期间有效，不得跨回调保存或释放。
 * 引擎内部把回调登记进 register_component()，因此 .or 的 Reuse/组件降级路径
 * 与 VDOM 的 <tag> 路径共用同一个注册表。
 * ========================================================================= */
typedef vapor_status_t (VAPOR_CALL *vapor_component_render_fn)(
    void* user, vapor_component_ctx_t* ctx, vapor_value_t** out);

typedef struct vapor_component_desc {
    uint32_t struct_size;
    uint32_t abi_version;
    const char* name;                  /* tag 名，[A-Za-z_][A-Za-z0-9_]* */
    vapor_component_render_fn render; /* 必填 */
    void* user;
    vapor_destroy_fn_t destroy;
    const char* doc;
    /* ---- R4 纯追加：仅当 struct_size >= VAPOR_COMPONENT_DESC_SIZE_R4 时可见 ---- */
    vapor_status_t (VAPOR_CALL *graphic_render)(void* user,
                                                vapor_component_ctx_t* ctx);
    /* ---- R7 纯追加：任务 cost 估算提示，不新增组件回调、签名不变 ---- */
    int32_t        cost_hint;       /* 0 = 由引擎按 source 字节数 / 表达式节点数估算 */
} vapor_component_desc_t;

/* R3 尺寸 = graphic_render 追加前的偏移量；R4 尺寸 = cost_hint 追加前的偏移量；
 * R7 尺寸 = 完整结构体。纯追加，R3/R4 组件原样能跑。 */
#define VAPOR_COMPONENT_DESC_SIZE_R7 (sizeof(vapor_component_desc_t))
#define VAPOR_COMPONENT_DESC_SIZE_R4 (offsetof(vapor_component_desc_t, cost_hint))
#define VAPOR_COMPONENT_DESC_SIZE_R3 (offsetof(vapor_component_desc_t, graphic_render))

/* =========================================================================
 * R4：能力描述符 / 帧描述符 / 图形意图
 * 全部以 struct_size + abi_version 打头；老插件不装即等价于无图形能力。
 * ========================================================================= */
/* 出口后端枚举 */
enum vapor_graphic_backend {
    VAPOR_GB_NONE            = 0,
    VAPOR_GB_HALFBLOCK       = 1,  /* ▀ + 24 位色；引擎内产行，无编码器 */
    VAPOR_GB_SIXEL           = 2,
    VAPOR_GB_KITTY_GRAPHICS  = 3,
    VAPOR_GB_ITERM2          = 4
};

typedef struct vapor_caps {
    uint32_t struct_size;
    uint32_t abi_version;
    int32_t  backend;              /* enum vapor_graphic_backend */
    int32_t  cell_px_w, cell_px_h; /* CSI 16 t */
    int32_t  sixel_regs, sixel_geom;/* XTSMGRAPHICS */
    int32_t  kitty_placeholders;   /* R4 恒 0 */
    int32_t  kitty_inband_only;    /* R4 恒 1（禁止 shm / 文件路径） */
    int32_t  sync_output;          /* CSI ?2026 h/l */
    int32_t  tmux_passthrough;     /* ESC P tmux; 信封 */
    uint64_t max_bitmap_bytes;     /* 解码像素上限，编码器硬裁剪 */
    int32_t  clipboard_osc52;
    int32_t  kbd_csi_u;
    uint64_t probe_epoch;          /* resize / 重装载时递增 */
} vapor_caps_t;

typedef struct vapor_frame {
    uint32_t struct_size;
    uint32_t abi_version;
    uint64_t render_seq;
    uint64_t epoch;
    int32_t  sync_output;
    int32_t  reserved;
} vapor_frame_t;

/* 图形意图：与行 diff 并列的旁路节点，绝不进 vector<string> / frames 快照。
 * 字段与文档第四节一一对应；placement 单位为 cell。 */
typedef struct vapor_graphic_intent {
    uint32_t struct_size;
    uint32_t abi_version;
    uint64_t id;                   /* 稳定 id：For 用项 key，Cond 保留，Reuse 重放 */
    int32_t  z;                    /* R4 只用于同 row 排序 */
    int32_t  row, col, w, h;       /* placement，单位 cell */
    const char* source;            /* 路径 / 内存 / 宿主回调 / url 的描述串 */
    int32_t  source_kind;          /* 0=path 1=mem 2=host_cb 3=url */
    int32_t  format;               /* encoder 提示：0=auto 1=png 2=jpeg 3=rgba */
    uint64_t owner_begin, owner_end; /* 插件 id 区间 [begin,end) */
    uint64_t epoch;
    void*    user;
    vapor_destroy_fn_t delete_cb;
    const char* encode_hint;
} vapor_graphic_intent_t;
typedef struct vapor_graphic_intent vapor_graphic_intent;

/* =========================================================================
 * R7：固定 worker pool —— 并行的是「产出副作用之前的昂贵纯计算」，不是渲染本身。
 * exec_ops 产行 / join_lines / merge_window / tty_out / commit 五步永远单线程串行；
 * 工作线程只产结构化产物，绝不碰 pty。
 * ========================================================================= */
enum vapor_task_kind {
    VAPOR_TASK_NONE           = 0,
    VAPOR_TASK_GRAPHIC_ENCODE = 1,  /* source → Sixel/Kitty/iTerm2/halfblock 载荷 */
    VAPOR_TASK_EXPR_EVAL      = 2,  /* expr::eval / interp 批量插值（吃 Ctx 快照） */
    VAPOR_TASK_SELECTOR       = 3,  /* 属性选择器谓词求值 */
    VAPOR_TASK_ATTR_MASK      = 4,  /* sgr_attr_resolve 降级链 / apply 出 mask 前缀 */
    VAPOR_TASK_DATA           = 5,  /* sha256 / or_verify / or_build / 6 格式往返 / json_ir */
    VAPOR_TASK_PLUGIN_RENDER  = 6,  /* desc.render：只读重入 */
    VAPOR_TASK_HOST_CALL      = 7,  /* host.call：出站，可能慢；只读重入 */
    VAPOR_TASK_CAPS_TABLE     = 8   /* caps 结果整理 / XTVERSION 白名单查表 */
};

/* lane 由 attention.weight 决定，只管饥饿顺序：高 lane 空了才给低 lane 放槽 */
enum vapor_task_lane {
    VAPOR_LANE_FOCUS    = 3,  /* focus_owner 所在组件 */
    VAPOR_LANE_VISIBLE  = 2,  /* viewport ∩ dirty */
    VAPOR_LANE_OFFSCREEN= 1,  /* 其余 */
    VAPOR_LANE_NONE     = 0
};

typedef struct vapor_parallel {
    uint32_t struct_size;
    uint32_t abi_version;
    int32_t  max_workers;       /* 0 = min(hw_concurrency, 4) 保守值 */
    uint32_t deadline_ms;       /* 与探测短超时同量级但独立；0 = 默认 100ms */
    uint32_t queue_capacity;    /* 0 = 默认 256 */
    uint64_t budget_bytes;      /* 本帧 place 序列字节预算；0 = 不限 */
    int32_t  flags;             /* 见 VAPOR_PARALLEL_FLAG_* */
    uint64_t epoch;
} vapor_parallel_t;
#define VAPOR_PARALLEL_FLAG_NO_WORKERS  (1 << 0)  /* 只建任务图不入池（确定性测试用） */
#define VAPOR_PARALLEL_FLAG_BIND_COST   (1 << 1)  /* 低 weight 高 cost 一律 defer */

/* 任务描述：输入是不可变快照（冻结 Ctx + 任务描述），绝不拿 State/App/TTY 引用 */
typedef struct vapor_task_desc {
    uint32_t struct_size;
    uint32_t abi_version;
    int32_t  kind;              /* enum vapor_task_kind */
    int32_t  lane;              /* enum vapor_task_lane，由 attention.weight 决定 */
    int32_t  cost;              /* 预估成本，定槽内序与入池资格，不是优先级 */
    uint64_t epoch;             /* 对齐 render_seq / probe_epoch / attention.epoch */
    uint64_t owner_begin, owner_end;  /* 插件 id 区间，drain 用 */
    char     key[32];           /* 结果归位键（图形 intent id / 组件 tag） */
    const void* input;          /* 借用：入队时由引擎深拷贝成不可变快照 */
    size_t   input_len;
    int32_t  flags;
} vapor_task_desc_t;

/* 结果自带 status：C++ 异常不跨线程，commit 侧灌回 last_error */
typedef struct vapor_task_result {
    uint32_t struct_size;
    uint32_t abi_version;
    uint64_t task_id;
    uint64_t epoch;
    int32_t  kind, lane, cost;
    int32_t  status;            /* vapor_status_t；0 = OK */
    int32_t  deferred;          /* 1 = deadline 超时，按 attention defer */
    int32_t  stale;             /* 1 = 代际过期，直接丢弃不进 commit/frames/replay */
    size_t   bytes_len;         /* 结构化产物长度（不含 NUL） */
    double   us_used;
    char     key[32];
    char     error[96];
} vapor_task_result_t;

typedef struct vapor_task_stats {
    uint32_t struct_size;
    uint32_t abi_version;
    int32_t  workers, queued, running, done, deferred, stale, cancelled;
    int32_t  lane_focus, lane_visible, lane_offscreen;
    uint64_t submitted, drained;
    uint64_t epoch;
    double   last_deadline_us, last_wait_us;
    size_t   bytes_produced;
} vapor_task_stats_t;

/* =========================================================================
 * R6：组件注意力机制（统一权重 / 预算面）
 * 不是新模型：把焦点、视口、计算、能力四路现成信号收编成一份本帧裁决。
 * 由 effect 依赖 + 视口可见区间 + 焦点 + 脏行号算出本帧哪些组件
 * 重算 / 重绘 / 图形 place / defer。全部以 struct_size + abi_version 打头。
 * ========================================================================= */
enum vapor_attention_decision {
    VAPOR_ATTN_SKIP          = 0,
    VAPOR_ATTN_RECOMPUTE     = 1,
    VAPOR_ATTN_REDRAW        = 2,
    VAPOR_ATTN_GRAPHIC_PLACE = 3,
    VAPOR_ATTN_DEFER         = 4
};

typedef struct vapor_attention {
    uint32_t struct_size;
    uint32_t abi_version;
    int32_t  budget_ops;        /* 一帧内允许重算的组件数；0 = 不限 */
    size_t   budget_bytes;      /* 一帧内允许 place / 编码字节；0 = 不限 */
    double   budget_us;         /* 帧预算（微秒，io.now）；0 = 不限 */
    int32_t  visible_top;       /* 视口可见行区间起点；0 = 自动用 1 */
    int32_t  visible_h;         /* 视口高度；0 = 自动用 app height */
    int32_t  focus_boost;       /* 命中 focus owner 的权重 */
    int32_t  visible_boost;     /* 落在可见行区间的权重 */
    int32_t  dirty_boost;       /* 脏行 ∩ 可见区间的权重 */
    int32_t  dep_boost;         /* expr_deps 命中变更名的权重 */
    int32_t  capability_cost;   /* 探测 / 编码等昂贵操作的附加成本 */
    int32_t  defer_carry;       /* DEFER 权重累积到下一帧，防饿死 */
    int32_t  probe_bind;        /* 昂贵操作只绑「被注意」的组件 */
    uint64_t epoch;
} vapor_attention_t;

typedef struct vapor_attention_item {
    uint32_t struct_size;
    uint32_t abi_version;
    char     key[32];
    int32_t  weight;
    int32_t  decision;          /* enum vapor_attention_decision */
    int32_t  focus;
    int32_t  in_viewport;
    int32_t  dirty;
    int32_t  deps_hit;
    int32_t  cost;
    int32_t  carried;
    int32_t  row, h;            /* 组件占据的行区间（视口求交用） */
    int32_t  has_graphic;
    uint64_t epoch;
    char     reason[64];
} vapor_attention_item_t;

typedef struct vapor_attention_stats {
    uint32_t struct_size;
    uint32_t abi_version;
    int32_t  candidates;
    int32_t  recompute, redraw, graphic_place, defer, skip;
    int32_t  visible_rows;
    int32_t  dirty_rows;
    int32_t  dirty_in_view;     /* patch_spans ∩ 屏幕可见行区间 */
    size_t   bytes_used;
    double   us_used;
    int32_t  ops_used;
    uint64_t epoch;
    char     focus_owner[32];
} vapor_attention_stats_t;

/* =========================================================================
 * R5：命名属性 / 属性选择器 / 列级 diff
 * 全部以 struct_size + abi_version 打头；老插件不装即等价于行级默认路径。
 * ========================================================================= */
typedef uint32_t vapor_attr_bits_t;

/* 内建属性位（与 sgr.cpp 的 flag_codes 一一对应） */
#define VAPOR_ATTR_BOLD              (1u << 0)   /* CSI 1m / 22m 粗体 */
#define VAPOR_ATTR_DIM               (1u << 1)   /* CSI 2m / 22m 变暗（faint） */
#define VAPOR_ATTR_ITALIC            (1u << 2)   /* CSI 3m / 23m */
#define VAPOR_ATTR_UNDERLINE         (1u << 3)   /* CSI 4m / 24m */
#define VAPOR_ATTR_BLINK             (1u << 4)   /* CSI 5m / 25m */
#define VAPOR_ATTR_REVERSE           (1u << 5)   /* CSI 7m / 27m */
#define VAPOR_ATTR_HIDDEN            (1u << 6)   /* CSI 8m / 28m */
#define VAPOR_ATTR_STRIKE            (1u << 7)   /* CSI 9m / 29m */
#define VAPOR_ATTR_HIGHLIGHT         (1u << 8)   /* CSI 1;7m / 22;27m 高亮 */
#define VAPOR_ATTR_DOUBLE_UNDERLINE  (1u << 9)   /* CSI 21m / 24m */
#define VAPOR_ATTR_OVERLINE          (1u << 10)  /* CSI 53m / 55m */
#define VAPOR_ATTR_FRAKTUR           (1u << 11)  /* CSI 20m / 23m */
#define VAPOR_ATTR_BUILTIN_LAST      (1u << 11)
#define VAPOR_ATTR_CUSTOM_FIRST      (1u << 12)

/* diff 模式：与行级并存可切换，默认 LINE 保证旧路径零变化 */
enum vapor_diff_mode {
    VAPOR_DIFF_LINE   = 0,   /* merge_window 行级 diff（R4 及以前） */
    VAPOR_DIFF_COLUMN = 1,   /* 列级脏区 diff */
    VAPOR_DIFF_AUTO   = 2,   /* 整帧二选一：估算两种产物字节数，取更省者 */
    VAPOR_DIFF_HYBRID = 3    /* 逐行混合：每行各自比较行级/列级代价，合并成一份产物 */
};

/* 自定义属性：name → SGR 开/关参数串（如 "1" / "22"），位从 CUSTOM_FIRST 起分配 */
typedef struct vapor_attr_def {
    uint32_t struct_size;
    uint32_t abi_version;
    const char* name;          /* [A-Za-z_][A-Za-z0-9_]* */
    const char* on_params;     /* SGR 参数串，不含 CSI 前缀与 m */
    const char* off_params;
    const char* alias_of;      /* 可选：已有属性名，复用其位 */
    const char* doc;
} vapor_attr_def_t;

/* 属性 span：某行某列范围应用了哪些属性（cell 单位，row 从 1 起） */
typedef struct vapor_attr_span {
    uint32_t struct_size;
    uint32_t abi_version;
    int32_t  row, col, w;      /* col/w 单位：显示列；row 从 1 起 */
    vapor_attr_bits_t bits;
    char     tag[32];          /* 可选：组件 tag / 命名区域 */
    uint64_t owner_begin, owner_end;
    uint64_t epoch;
} vapor_attr_span_t;

/* 属性选择器：[bold] [!dim] #tag @row @row:col @r1-r2:c1-c2 */
typedef struct vapor_attr_selector {
    uint32_t struct_size;
    uint32_t abi_version;
    vapor_attr_bits_t require;  /* 必须全有 */
    vapor_attr_bits_t forbid;   /* 必须全无 */
    int32_t  row_min, row_max;  /* -1 = 不限 */
    int32_t  col_min, col_max;
    char     tag[32];
    int32_t  match_mode;        /* 0 = 全部条件合取，1 = 任一条件 */
} vapor_attr_selector_t;

/* 列 diff 诊断（needed 字节串之外的可查询统计） */
typedef struct vapor_col_stats {
    uint32_t struct_size;
    uint32_t abi_version;
    int32_t  changed_lines;     /* 行级视角：变化行数 */
    int32_t  changed_cells;     /* 列级视角：变化 cell 数 */
    int32_t  runs;              /* 合并后的水平 run 数 */
    int32_t  columns;           /* 跨行归并出的列簇数 */
    size_t   line_bytes;        /* 行级产物字节数 */
    size_t   column_bytes;      /* 列级产物字节数 */
    int32_t  mode;              /* 实际采用的 enum vapor_diff_mode */
    /* ---- R5 混合 diff 扩展：struct_size >= VAPOR_COL_STATS_SIZE_HYBRID 时可见 ---- */
    size_t   hybrid_bytes;      /* 混合产物字节数 */
    int32_t  line_rows;         /* 选中行级重画的行数 */
    int32_t  column_rows;       /* 选中列级定位的行数 */
    int32_t  hybrid_saved;      /* 相对全行级省下的字节数 */
} vapor_col_stats_t;

#define VAPOR_COL_STATS_SIZE_R5      48u                       /* mode 字段为止 */
#define VAPOR_COL_STATS_SIZE_HYBRID  (sizeof(vapor_col_stats_t))

/* ---- 版本化描述符 -------------------------------------------------------- */
/* 用法：vapor_fn_desc_t d; memset(&d,0,sizeof d);
 *       d.struct_size = sizeof(vapor_fn_desc_t); d.abi_version = VAPOR_ABI_VERSION; ... */
typedef struct vapor_fn_desc {
    uint32_t          struct_size;   /* = sizeof(vapor_fn_desc_t) */
    uint32_t          abi_version;   /* = VAPOR_ABI_VERSION */
    const char*       name;          /* 表达式中的标识符，[A-Za-z_][A-Za-z0-9_]* */
    vapor_ext_fn_t    fn;            /* 必填 */
    void*             user;          /* 回调透传 */
    vapor_destroy_fn_t destroy;      /* 可选 */
    int32_t           min_args;      /* 最小参数个数 */
    int32_t           max_args;      /* 最大参数个数；-1 = 不限 */
    const char*       doc;           /* 可选，供 vapor_ext_doc() 查询 */
} vapor_fn_desc_t;

typedef struct vapor_attr_desc {
    uint32_t          struct_size;
    uint32_t          abi_version;
    vapor_type_t      type;          /* 作用的值类型；VAPOR_TYPE_NONE = 全类型 */
    const char*       name;          /* 属性名 */
    vapor_ext_attr_fn_t fn;
    void*             user;
    vapor_destroy_fn_t destroy;
} vapor_attr_desc_t;

/* 插件入口：abi 为引擎函数表；abi_version 为引擎主版本。
 * 返回 VAPOR_OK 表示注册成功；*out_user 可选地回传插件私有状态给 fini。 */
typedef vapor_status_t (VAPOR_CALL *vapor_plugin_init_fn)(
    const vapor_abi_t* abi, uint32_t abi_version, void** out_user);
typedef void (VAPOR_CALL *vapor_plugin_fini_fn)(void* user);

/* =========================================================================
 * R14 新描述符：动画时间轴 / 页面栈 / CSS 语义 / 模块系统
 * 全部 struct_size + abi_version 打头；不改任何既有描述符尺寸。
 * ========================================================================= */
typedef enum vapor_easing {
    VAPOR_EASE_LINEAR     = 0,
    VAPOR_EASE_IN         = 1,  /* quadratic */
    VAPOR_EASE_OUT        = 2,
    VAPOR_EASE_IN_OUT     = 3,
    VAPOR_EASE_SPRING     = 4,  /* damped spring: stiffness / damping */
    VAPOR_EASE_BOUNCE     = 5
} vapor_easing_t;

/* 动画：duration / easing / spring / delay / repeat 全部显式 */
typedef struct vapor_anim {
    uint32_t struct_size;
    uint32_t abi_version;
    char     name[64];
    char     target[64];     /* 组件 tag / 类名（进注意力脏集合） */
    char     prop[32];       /* x/y/opacity/color/width/progress/blink/... */
    double   from, to;
    double   duration_ms;
    double   delay_ms;
    int32_t  easing;         /* enum vapor_easing */
    double   spring_stiffness;
    double   spring_damping;
    int32_t  repeat;         /* -1 = 无限 */
    char     module[64];     /* 所属模块（跨文件配置） */
} vapor_anim_t;

typedef struct vapor_anim_stats {
    uint32_t struct_size;
    uint32_t abi_version;
    int32_t  tracks;         /* 已注册动画轨道数 */
    int32_t  active;         /* 本帧活动轨道数 */
    int32_t  dirty_tags;     /* 本帧塞进脏集合的组件数 */
    int32_t  repeats;        /* 累计 repeat 次数 */
    uint64_t frames;         /* 已 tick 帧数 */
    double   now;
    int32_t  spans_written;  /* 属性 span 跟随动画写入次数 */
    int32_t  cells_written;  /* 结构化 cell 跟随动画写入次数 */
} vapor_anim_stats_t;

/* 页面：栈 / keep-alive / 焦点 / 页面级 store */
typedef struct vapor_page {
    uint32_t struct_size;
    uint32_t abi_version;
    char     name[64];
    char     module[64];
    char     component[64];
    char     store[64];
    char     focus[64];      /* 返回时恢复的 focus owner */
    int32_t  keep_alive;     /* 1 = 切走保留 store + 帧快照 + 焦点 */
} vapor_page_t;

/* CSS 语义规则（api 可不同，保留类/属性/状态/主题语义） */
typedef struct vapor_css_rule {
    uint32_t struct_size;
    uint32_t abi_version;
    char     selector[128];  /* .btn / [disabled] / .btn:focus / #panel */
    char     props[256];     /* color=#rrggbb; bold=1; fallback=halfblock; ... */
    char     module[64];
} vapor_css_rule_t;

/* 模块：跨文件组织，imports/exports 显式，符号按 module::symbol 隔离 */
typedef struct vapor_module {
    uint32_t struct_size;
    uint32_t abi_version;
    char     name[64];
    char     path[256];
    char     imports[256];   /* '\n' 或 ',' 分隔的模块名 */
    char     exports[256];   /* "*" 或符号名列表 */
} vapor_module_t;

/* =========================================================================
 * 稳定函数表：传给 dlopen 插件。字段只能在末尾追加，不得重排/删除/改签名。
 * ========================================================================= */
struct vapor_abi {
    uint32_t struct_size;            /* = sizeof(vapor_abi_t) */
    uint32_t abi_version;            /* = VAPOR_ABI_VERSION */
    uint32_t magic;                  /* = VAPOR_ABI_MAGIC */

    /* -- 版本 / 诊断 -- */
    uint32_t     (VAPOR_CALL *version)(void);
    uint32_t     (VAPOR_CALL *capabilities)(void);
    const char*  (VAPOR_CALL *build_id)(void);
    const char*  (VAPOR_CALL *status_message)(vapor_status_t st);
    size_t       (VAPOR_CALL *last_error)(char* buf, size_t cap);

    /* -- 值：构造（返回新句柄，调用者 release） -- */
    vapor_value_t* (VAPOR_CALL *value_none)(void);
    vapor_value_t* (VAPOR_CALL *value_bool)(int32_t v);
    vapor_value_t* (VAPOR_CALL *value_int)(int64_t v);
    vapor_value_t* (VAPOR_CALL *value_real)(double v);
    vapor_value_t* (VAPOR_CALL *value_str)(const char* s);          /* NUL 结尾 */
    vapor_value_t* (VAPOR_CALL *value_strn)(const char* s, size_t n); /* 可含 NUL */
    vapor_value_t* (VAPOR_CALL *value_list)(void);
    vapor_value_t* (VAPOR_CALL *value_dict)(void);
    vapor_value_t* (VAPOR_CALL *value_clone)(const vapor_value_t* v);

    /* -- 值：生命周期（参数为借用） -- */
    void          (VAPOR_CALL *value_release)(vapor_value_t* v);
    vapor_type_t  (VAPOR_CALL *value_type)(const vapor_value_t* v);
    int32_t       (VAPOR_CALL *value_get_bool)(const vapor_value_t* v);
    int64_t       (VAPOR_CALL *value_get_int)(const vapor_value_t* v);
    double        (VAPOR_CALL *value_get_real)(const vapor_value_t* v);
    size_t        (VAPOR_CALL *value_str_size)(const vapor_value_t* v);
    size_t        (VAPOR_CALL *value_str_copy)(const vapor_value_t* v,
                                               char* buf, size_t cap);
    size_t        (VAPOR_CALL *value_len)(const vapor_value_t* v);
    vapor_value_t* (VAPOR_CALL *value_at)(const vapor_value_t* v, size_t index);
    vapor_value_t* (VAPOR_CALL *value_dict_get)(const vapor_value_t* v, const char* key);
    vapor_status_t (VAPOR_CALL *value_list_append)(vapor_value_t* v, const vapor_value_t* x);
    vapor_status_t (VAPOR_CALL *value_dict_set)(vapor_value_t* v, const char* key,
                                                const vapor_value_t* x);
    vapor_status_t (VAPOR_CALL *value_call)(const vapor_value_t* fn,
                                            const vapor_value_t* const* args,
                                            size_t argc, vapor_value_t** out);
    /* 字符串化：写 buf（最多 cap 字节，含结尾 NUL），返回所需总字节数 */
    size_t        (VAPOR_CALL *value_stringify)(const vapor_value_t* v,
                                                int32_t repr, char* buf, size_t cap);

    /* -- 上下文 -- */
    vapor_ctx_t*   (VAPOR_CALL *ctx_new)(void);
    vapor_ctx_t*   (VAPOR_CALL *ctx_new_default)(void);  /* 内建 + 已注册扩展 */
    void           (VAPOR_CALL *ctx_free)(vapor_ctx_t* c);
    vapor_status_t (VAPOR_CALL *ctx_set)(vapor_ctx_t* c, const char* name,
                                         const vapor_value_t* v);
    vapor_value_t* (VAPOR_CALL *ctx_get)(const vapor_ctx_t* c, const char* name);
    int32_t        (VAPOR_CALL *ctx_has)(const vapor_ctx_t* c, const char* name);
    vapor_status_t (VAPOR_CALL *ctx_del)(vapor_ctx_t* c, const char* name);
    size_t         (VAPOR_CALL *ctx_count)(const vapor_ctx_t* c);

    /* -- 求值 / 静态分析 -- */
    vapor_status_t (VAPOR_CALL *expr_eval)(const char* expr, vapor_ctx_t* c,
                                           vapor_value_t** out);
    /* 依赖名以 '\n' 分隔写入 buf；返回所需字节数（含 NUL） */
    size_t         (VAPOR_CALL *expr_deps)(const char* expr, char* buf, size_t cap,
                                           size_t* needed);

    /* -- 扩展注册（全局表，install_builtins / expr_deps 自动感知） -- */
    vapor_status_t (VAPOR_CALL *ext_register_function)(const vapor_fn_desc_t* desc);
    vapor_status_t (VAPOR_CALL *ext_register_constant)(const char* name,
                                                       const vapor_value_t* v);
    vapor_status_t (VAPOR_CALL *ext_register_attr)(const vapor_attr_desc_t* desc);
    vapor_status_t (VAPOR_CALL *ext_unregister)(const char* name);
    void           (VAPOR_CALL *ext_clear)(void);
    size_t         (VAPOR_CALL *ext_count)(void);
    size_t         (VAPOR_CALL *ext_name_at)(size_t i, char* buf, size_t cap);
    const char*    (VAPOR_CALL *ext_doc)(const char* name);

    /* -- 插件（无 dlopen 能力的构建里返回 VAPOR_ERR_UNSUPPORTED） -- */
    vapor_status_t (VAPOR_CALL *plugin_load)(const char* path, vapor_plugin_t** out);
    void           (VAPOR_CALL *plugin_unload)(vapor_plugin_t* p);
    const char*    (VAPOR_CALL *plugin_path)(const vapor_plugin_t* p);

    /* ---- R2 追加区（不得插入到上方任何字段之前） -------------------------
     * IO / 终端后端 */
    vapor_status_t (VAPOR_CALL *io_install)(const vapor_io_t* io);
    void           (VAPOR_CALL *io_clear)(void);
    int32_t        (VAPOR_CALL *io_installed)(void);
    /* 宿主服务表 */
    vapor_status_t (VAPOR_CALL *host_install)(const vapor_host_t* host);
    void           (VAPOR_CALL *host_clear)(void);
    int32_t        (VAPOR_CALL *host_installed)(void);
    size_t         (VAPOR_CALL *host_groups)(char* buf, size_t cap);
    /* 数据面 */
    vapor_status_t (VAPOR_CALL *value_from_json)(const char* text, vapor_value_t** out);
    size_t         (VAPOR_CALL *value_to_json)(const vapor_value_t* v, int32_t pretty,
                                               char* buf, size_t cap);
    vapor_status_t (VAPOR_CALL *value_encode)(const vapor_value_t* v, int32_t format,
                                              char* buf, size_t cap, size_t* needed);
    vapor_status_t (VAPOR_CALL *value_decode)(int32_t format, const char* bytes,
                                              size_t n, vapor_value_t** out);
    vapor_status_t (VAPOR_CALL *sha256_hex)(const char* data, size_t n, char out[65]);
    size_t         (VAPOR_CALL *or_verify)(const char* src, size_t n,
                                           char* buf, size_t cap);
    vapor_status_t (VAPOR_CALL *configure)(const char* json);
    size_t         (VAPOR_CALL *get_json)(const char* name, char* buf, size_t cap);
    /* 模板 → .or JSON IR（纯数据面，不落盘）；返回所需字节数含结尾 NUL */
    size_t         (VAPOR_CALL *or_build)(const char* tpl, char* buf, size_t cap);

    /* ---- R3 追加区（不得插入到上方任何字段之前） -------------------------
     * App 控制面 */
    vapor_status_t (VAPOR_CALL *app_create)(const char* tpl, const char* data_json,
                                            int32_t width, vapor_app_t** out);
    void           (VAPOR_CALL *app_free)(vapor_app_t* a);
    size_t         (VAPOR_CALL *app_render)(vapor_app_t* a, char* buf, size_t cap);
    size_t         (VAPOR_CALL *app_set)(vapor_app_t* a, const char* name,
                                         const vapor_value_t* v, char* buf, size_t cap);
    size_t         (VAPOR_CALL *app_dispatch)(vapor_app_t* a, const char* event,
                                              const char* target, const char* args_json,
                                              char* buf, size_t cap);
    size_t         (VAPOR_CALL *app_frame_tick)(vapor_app_t* a, double now,
                                                char* buf, size_t cap);
    size_t         (VAPOR_CALL *app_mount)(vapor_app_t* a, int32_t clear,
                                           char* buf, size_t cap);
    vapor_status_t (VAPOR_CALL *app_unmount)(vapor_app_t* a);
    vapor_status_t (VAPOR_CALL *app_close)(vapor_app_t* a);
    /* what: snapshot/frame_stats/vapor_info/vapor_stats/or_info/size/diff/patch/
     *       replay/frames/debug_trace/termux_info/mouse_caps */
    size_t         (VAPOR_CALL *app_json)(vapor_app_t* a, const char* what,
                                           char* buf, size_t cap);
    vapor_status_t (VAPOR_CALL *app_eval)(vapor_app_t* a, const char* expr,
                                           vapor_value_t** out);
    vapor_status_t (VAPOR_CALL *app_inject_json)(vapor_app_t* a, const char* json);
    vapor_status_t (VAPOR_CALL *app_provide)(vapor_app_t* a, const char* name,
                                             const vapor_value_t* v);
    vapor_status_t (VAPOR_CALL *app_on_key)(vapor_app_t* a, const char* name,
                                             const char* expr);
    /* 组件渲染器 */
    vapor_status_t (VAPOR_CALL *component_register)(const vapor_component_desc_t* d);
    vapor_status_t (VAPOR_CALL *component_unregister)(const char* name);
    size_t         (VAPOR_CALL *component_count)(void);
    size_t         (VAPOR_CALL *component_name_at)(size_t i, char* buf, size_t cap);
    size_t         (VAPOR_CALL *component_info)(const char* name, char* buf, size_t cap);
    /* 组件渲染上下文（借用句柄，仅回调期间有效） */
    vapor_status_t (VAPOR_CALL *ctx_eval)(vapor_component_ctx_t* c,
                                           const char* expr, vapor_value_t** out);
    size_t         (VAPOR_CALL *ctx_interp)(vapor_component_ctx_t* c,
                                             const char* text, char* buf, size_t cap);
    vapor_status_t (VAPOR_CALL *ctx_prop)(vapor_component_ctx_t* c,
                                           const char* name, vapor_value_t** out);
    vapor_status_t (VAPOR_CALL *ctx_child)(vapor_component_ctx_t* c,
                                            int32_t index, vapor_value_t** out);
    int32_t        (VAPOR_CALL *ctx_width)(vapor_component_ctx_t* c);
    vapor_status_t (VAPOR_CALL *ctx_region)(vapor_component_ctx_t* c, int32_t out[4]);
    size_t         (VAPOR_CALL *ctx_tag)(vapor_component_ctx_t* c,
                                          char* buf, size_t cap);
    size_t         (VAPOR_CALL *ctx_text)(vapor_component_ctx_t* c,
                                           char* buf, size_t cap);
    size_t         (VAPOR_CALL *ctx_color)(vapor_component_ctx_t* c,
                                            char* buf, size_t cap);
    /* 直接以 JSON VNode / 节点列表作为根（让纯 C 宿主能挂自定义 tag） */
    vapor_status_t (VAPOR_CALL *app_create_json)(const char* root_json,
                                                  const char* data_json,
                                                  int32_t width, vapor_app_t** out);
    size_t         (VAPOR_CALL *app_dispatch_key)(vapor_app_t* a, const char* name,
                                                   const char* args_json,
                                                   char* buf, size_t cap);

    /* ---- R4 追加区（不得插入到上方任何字段之前） -------------------------
     * 能力探测（宿主/出口层） */
    vapor_status_t (VAPOR_CALL *caps_install)(const vapor_caps_t* caps);
    void           (VAPOR_CALL *caps_clear)(void);
    int32_t        (VAPOR_CALL *caps_installed)(void);
    vapor_status_t (VAPOR_CALL *caps_detect)(vapor_caps_t* out);
    /* 帧边界与 commit（内部驱动 delete → diff → place 顺序） */
    vapor_status_t (VAPOR_CALL *frame_begin)(uint64_t render_seq,
                                              vapor_frame_t** out);
    size_t         (VAPOR_CALL *frame_commit)(vapor_frame_t* f,
                                               char* buf, size_t cap);
    /* 组件 ctx 图形访问器（ctx 仍只在 render 回调期有效） */
    vapor_status_t (VAPOR_CALL *ctx_caps)(vapor_component_ctx_t* c,
                                           vapor_value_t** out);
    vapor_status_t (VAPOR_CALL *ctx_graphic_place)(vapor_component_ctx_t* c,
                                                    const vapor_graphic_intent_t* it);
    vapor_status_t (VAPOR_CALL *ctx_graphic_delete)(vapor_component_ctx_t* c,
                                                     uint64_t id);
    uint64_t       (VAPOR_CALL *ctx_graphic_key)(vapor_component_ctx_t* c,
                                                  const char* key);

    /* ---- R5 追加区（不得插入到上方任何字段之前） -------------------------
     * 命名属性注册表 */
    vapor_status_t (VAPOR_CALL *attr_register)(const vapor_attr_def_t* d,
                                                vapor_attr_bits_t* out_bit);
    vapor_status_t (VAPOR_CALL *attr_unregister)(const char* name);
    size_t         (VAPOR_CALL *attr_count)(void);
    size_t         (VAPOR_CALL *attr_name_at)(size_t i, char* buf, size_t cap);
    size_t         (VAPOR_CALL *attr_info)(const char* name, char* buf, size_t cap);
    vapor_status_t (VAPOR_CALL *attr_place)(const vapor_attr_span_t* span);
    void           (VAPOR_CALL *attr_clear)(void);
    /* 属性选择器 */
    vapor_status_t (VAPOR_CALL *attr_selector_compile)(const char* spec,
                                                        vapor_attr_selector_t* out);
    size_t         (VAPOR_CALL *attr_select)(const vapor_attr_selector_t* sel,
                                              char* buf, size_t cap);
    size_t         (VAPOR_CALL *attr_spans_json)(char* buf, size_t cap);
    /* 列级脏区 diff，与行级并存可切换 */
    int32_t        (VAPOR_CALL *diff_mode)(void);
    vapor_status_t (VAPOR_CALL *diff_mode_set)(int32_t mode);
    size_t         (VAPOR_CALL *col_diff)(const char* prev, const char* next,
                                           char* buf, size_t cap);
    vapor_status_t (VAPOR_CALL *col_diff_stats)(vapor_col_stats_t* out);
    /* 组件 ctx 属性访问器（组件只声明/只读，不自己发查询） */
    vapor_status_t (VAPOR_CALL *ctx_attr_place)(vapor_component_ctx_t* c,
                                                 const vapor_attr_span_t* span);
    vapor_attr_bits_t (VAPOR_CALL *ctx_attr_bits)(vapor_component_ctx_t* c);
    /* 便捷：把 bits 编译成 SGR 开序列（不落盘、不发送） */
    size_t         (VAPOR_CALL *attr_apply)(vapor_attr_bits_t bits,
                                              char* buf, size_t cap);
    /* ---- R5 混合 diff 扩展（不得插入到上方任何字段之前） ----------------- */
    size_t         (VAPOR_CALL *hybrid_diff)(const char* prev, const char* next,
                                              char* buf, size_t cap);

    /* ---- R6 追加区（不得插入到上方任何字段之前） -------------------------
     * 组件注意力：统一权重 / 预算面 */
    vapor_status_t (VAPOR_CALL *attention_install)(const vapor_attention_t* a);
    void           (VAPOR_CALL *attention_clear)(void);
    int32_t        (VAPOR_CALL *attention_installed)(void);
    size_t         (VAPOR_CALL *attention_focus)(char* buf, size_t cap);
    vapor_status_t (VAPOR_CALL *attention_focus_set)(const char* key);
    vapor_status_t (VAPOR_CALL *attention_viewport)(int32_t* top, int32_t* h);
    vapor_status_t (VAPOR_CALL *attention_viewport_set)(int32_t top, int32_t h);
    vapor_status_t (VAPOR_CALL *attention_watch)(const char* key,
                                                  const char* deps_csv,
                                                  int32_t row, int32_t h);
    vapor_status_t (VAPOR_CALL *attention_dirty_rows)(const int32_t* rows, size_t n);
    size_t         (VAPOR_CALL *attention_frame)(uint64_t render_seq,
                                                  char* buf, size_t cap);
    size_t         (VAPOR_CALL *attention_decisions)(char* buf, size_t cap);
    vapor_status_t (VAPOR_CALL *attention_stats)(vapor_attention_stats_t* out);
    /* 组件 ctx 注意力访问器（组件只读，不自己发查询） */
    int32_t        (VAPOR_CALL *ctx_attention_weight)(vapor_component_ctx_t* c);
    int32_t        (VAPOR_CALL *ctx_attention_decision)(vapor_component_ctx_t* c);
    size_t         (VAPOR_CALL *ctx_attention_focus)(vapor_component_ctx_t* c,
                                                      char* buf, size_t cap);

    /* ---- R7 追加区（不得插入到上方任何字段之前） -------------------------
     * 固定 worker pool / 任务图：只并行昂贵纯计算 */
    vapor_status_t (VAPOR_CALL *parallel_install)(const vapor_parallel_t* p);
    void           (VAPOR_CALL *parallel_clear)(void);
    int32_t        (VAPOR_CALL *parallel_configured)(void);
    vapor_status_t (VAPOR_CALL *parallel_budget)(uint64_t budget_bytes,
                                                  uint32_t deadline_ms);
    vapor_status_t (VAPOR_CALL *task_submit)(const vapor_task_desc_t* d,
                                              uint64_t* out_task_id);
    vapor_status_t (VAPOR_CALL *task_cancel)(uint64_t task_id);
    vapor_status_t (VAPOR_CALL *task_drain)(uint64_t owner_begin, uint64_t owner_end);
    vapor_status_t (VAPOR_CALL *task_stats)(vapor_task_stats_t* out);
    vapor_status_t (VAPOR_CALL *task_wait)(double now, uint32_t timeout_ms);
    vapor_status_t (VAPOR_CALL *task_take)(uint64_t task_id,
                                            vapor_task_result_t* out,
                                            char* bytes, size_t cap,
                                            size_t* needed);
    size_t         (VAPOR_CALL *task_results)(char* buf, size_t cap);
    size_t         (VAPOR_CALL *task_trace)(char* buf, size_t cap);

    /* ---- R8 追加区（不得插入到上方任何字段之前） -------------------------
     * 边界补齐：epoch 同步 bump / budget_bytes 逐条截断 / HOST_CALL 真接入 /
     * 写状态 API 不再静默丢失。不改任何既有描述符尺寸（纯函数指针追加）。 */
    vapor_status_t (VAPOR_CALL *parallel_epoch_bump)(void);
    uint64_t       (VAPOR_CALL *parallel_epoch)(void);
    uint64_t       (VAPOR_CALL *parallel_state_write_touches)(void);
    uint64_t       (VAPOR_CALL *parallel_budget_deferred)(void);
    uint64_t       (VAPOR_CALL *parallel_host_calls)(void);
    uint64_t       (VAPOR_CALL *parallel_epoch_bumps)(void);

    /* ---- R9 追加区（不得插入到上方任何字段之前） -------------------------
     * 收口：写状态重放队列 / 真实耗时剖析 / 组件回调真绑定 / effect 归属。
     * 仍然只追加函数指针，不改任何既有描述符尺寸。 */
    vapor_status_t (VAPOR_CALL *parallel_replay_drain)(void);
    uint64_t       (VAPOR_CALL *parallel_replay_applied)(void);
    uint64_t       (VAPOR_CALL *parallel_replay_dropped)(void);
    vapor_status_t (VAPOR_CALL *parallel_cost_observe)(int32_t kind, double us);
    size_t         (VAPOR_CALL *parallel_cost_profile)(char* buf, size_t cap);
    vapor_status_t (VAPOR_CALL *parallel_effect_owner)(const char* effect_key,
                                                        const char* tag);
    size_t         (VAPOR_CALL *parallel_effect_trace)(char* buf, size_t cap);

    /* ---- R10 追加区（不得插入到上方任何字段之前） ------------------------
     * A5 响应式只读诊断 / B1 滚动契约 / B2 终端杂项 / D4 trace 总线。
     * 新表带 struct_size+abi_version 打头；既有描述符尺寸一字不改。 */
    vapor_status_t (VAPOR_CALL *scroll_install)(const vapor_scroll_t* t);
    void           (VAPOR_CALL *scroll_clear)(void);
    int32_t        (VAPOR_CALL *scroll_installed)(void);
    vapor_status_t (VAPOR_CALL *scroll_apply)(const char* prev, const char* next,
                                              int32_t down, char* buf, size_t cap);
    size_t         (VAPOR_CALL *scroll_view)(char* buf, size_t cap);
    vapor_status_t (VAPOR_CALL *scroll_stats)(vapor_scroll_stats_t* out);
    vapor_status_t (VAPOR_CALL *term_misc_install)(const vapor_term_misc_t* t);
    void           (VAPOR_CALL *term_misc_clear)(void);
    int32_t        (VAPOR_CALL *term_misc_installed)(void);
    vapor_status_t (VAPOR_CALL *term_misc_emit)(int32_t op, const char* text);
    size_t         (VAPOR_CALL *reactive_diag)(vapor_app_t* a, char* buf, size_t cap);
    vapor_status_t (VAPOR_CALL *trace_sink_install)(const vapor_trace_sink_t* t);
    void           (VAPOR_CALL *trace_sink_clear)(void);
    int32_t        (VAPOR_CALL *trace_sink_installed)(void);
    vapor_status_t (VAPOR_CALL *trace_emit)(const char* source, const char* message);
    size_t         (VAPOR_CALL *trace_history)(char* buf, size_t cap);
    size_t         (VAPOR_CALL *frame_history)(vapor_app_t* a, int32_t n, int32_t mode,
                                               char* buf, size_t cap);

    /* ---- R11 追加区：C1/C2/C3 + D3 -------------------------------------- */
    vapor_status_t (VAPOR_CALL *draw_install)(const vapor_draw_t* t);
    void           (VAPOR_CALL *draw_clear)(void);
    int32_t        (VAPOR_CALL *draw_installed)(void);
    vapor_status_t (VAPOR_CALL *draw_cell)(int32_t layer, int32_t row, int32_t col,
                                           uint32_t cp, int32_t width,
                                           int32_t fg, int32_t bg, uint32_t attrs);
    vapor_status_t (VAPOR_CALL *draw_dirty_rect)(int32_t layer, int32_t r0, int32_t c0,
                                                 int32_t r1, int32_t c1);
    vapor_status_t (VAPOR_CALL *draw_layer)(int32_t z, int32_t visible, int32_t* out);
    size_t         (VAPOR_CALL *draw_frame)(char* buf, size_t cap);
    vapor_status_t (VAPOR_CALL *draw_compose)(void);
    vapor_status_t (VAPOR_CALL *draw_raw)(const char* bytes);
    vapor_status_t (VAPOR_CALL *graphic_create)(const vapor_graphic_t* g);
    vapor_status_t (VAPOR_CALL *graphic_destroy)(uint64_t id);
    int32_t        (VAPOR_CALL *graphic_query)(uint64_t id, vapor_graphic_t* out);
    size_t         (VAPOR_CALL *graphic_list)(char* buf, size_t cap);
    int32_t        (VAPOR_CALL *graphic_count)(void);
    vapor_status_t (VAPOR_CALL *probe_config_install)(const vapor_probe_config_t* p);
    void           (VAPOR_CALL *probe_config_clear)(void);
    int32_t        (VAPOR_CALL *probe_config_installed)(void);
    size_t         (VAPOR_CALL *probe_config_view)(char* buf, size_t cap);

    /* ---- R13 追加区（没有旧东西要兼容，但仍只在末尾追加以保持 struct_size 判定） ----
     * caps 已满：能力发现改用 vapor_abi_revision + vapor_capability_query(name)。 */
    uint32_t       (VAPOR_CALL *abi_revision)(void);
    int32_t        (VAPOR_CALL *capability_query)(const char* name);
    size_t         (VAPOR_CALL *capability_names)(char* buf, size_t cap);
    int32_t        (VAPOR_CALL *capability_count)(void);
    /* A4 App 构造面补全 */
    vapor_status_t (VAPOR_CALL *app_create_full)(const char* json, vapor_app_t** out);
    vapor_status_t (VAPOR_CALL *app_create_html)(const char* html, const char* data_json,
                                                 int32_t width, vapor_app_t** out);
    vapor_status_t (VAPOR_CALL *app_on_key_event)(vapor_app_t* a, const char* key,
                                                  const char* event);
    size_t         (VAPOR_CALL *app_construct_view)(vapor_app_t* a, char* buf, size_t cap);
    /* A2 注意力驱动 auto_refresh / 帧预算闭合 */
    double         (VAPOR_CALL *attention_auto_refresh)(vapor_app_t* a, double sec);
    double         (VAPOR_CALL *auto_refresh_tick)(vapor_app_t* a, double now);
    double         (VAPOR_CALL *frame_budget_ms)(double ms);
    size_t         (VAPOR_CALL *frame_timing_view)(char* buf, size_t cap);
    /* D2 表达式语法扩展 */
    vapor_status_t (VAPOR_CALL *parser_provider_install)(const vapor_parser_provider_t* p);
    void           (VAPOR_CALL *parser_provider_clear)(void);
    int32_t        (VAPOR_CALL *parser_provider_installed)(void);
    size_t         (VAPOR_CALL *expr_expand)(const char* expr, char* buf, size_t cap);
    size_t         (VAPOR_CALL *expr_eval_ext)(const char* expr, char* buf, size_t cap);
    /* D1 .or 互通收尾 */
    vapor_status_t (VAPOR_CALL *or_segments_align)(const char* in_path, const char* out_path);
    vapor_status_t (VAPOR_CALL *or_inject_data)(const char* path, const char* json);
    size_t         (VAPOR_CALL *vapor_key)(const char* tpl, const char* data_json,
                                           char* buf, size_t cap);
    size_t         (VAPOR_CALL *or_interop_view)(char* buf, size_t cap);
    /* D5 插件元数据 */
    vapor_status_t (VAPOR_CALL *plugin_meta_install)(const vapor_plugin_meta_t* m);
    size_t         (VAPOR_CALL *plugin_query)(const char* name, char* buf, size_t cap);
    size_t         (VAPOR_CALL *plugin_meta_list)(char* buf, size_t cap);
    int32_t        (VAPOR_CALL *capability_negotiate)(const char* needed);
    /* C3 真实解码 + OSC8 升格 */
    size_t         (VAPOR_CALL *image_decode)(const void* data, size_t len,
                                              char* buf, size_t cap);
    vapor_status_t (VAPOR_CALL *graphic_from_image)(uint64_t id, const void* data, size_t len,
                                                    int32_t w, int32_t h);
    vapor_status_t (VAPOR_CALL *hyperlink_create)(const vapor_hyperlink_t* h);
    vapor_status_t (VAPOR_CALL *hyperlink_destroy)(uint64_t id);
    int32_t        (VAPOR_CALL *hyperlink_query)(uint64_t id, vapor_hyperlink_t* out);
    size_t         (VAPOR_CALL *hyperlink_list)(char* buf, size_t cap);
    int32_t        (VAPOR_CALL *hyperlink_count)(void);
    /* R11 §7：commit 五步整体迁到结构化面 */
    vapor_status_t (VAPOR_CALL *commit_structured)(uint64_t render_seq,
                                                    const char* line_diff, int32_t graphic_dirty);
    int32_t        (VAPOR_CALL *commit_structured_installed)(void);
    size_t         (VAPOR_CALL *commit_view)(char* buf, size_t cap);

    /* ---- R14 追加区（不得插入到上方任何字段之前） ------------------------
     * 动画时间轴 / 页面栈与 store / CSS 语义 / 跨文件模块系统。
     * caps 已满，新能力走 vapor_capability_query(name) 命名能力。 */
    vapor_status_t (VAPOR_CALL *anim_create)(const vapor_anim_t* a);
    vapor_status_t (VAPOR_CALL *anim_destroy)(const char* name);
    size_t         (VAPOR_CALL *anim_list)(char* buf, size_t cap);
    int32_t        (VAPOR_CALL *anim_count)(void);
    vapor_status_t (VAPOR_CALL *anim_start)(const char* name, double now);
    vapor_status_t (VAPOR_CALL *anim_stop)(const char* name);
    vapor_status_t (VAPOR_CALL *anim_tick)(double now, uint64_t render_seq);
    size_t         (VAPOR_CALL *anim_value)(const char* name, char* buf, size_t cap);
    vapor_status_t (VAPOR_CALL *anim_stats)(vapor_anim_stats_t* out);
    vapor_status_t (VAPOR_CALL *page_push)(const vapor_page_t* p);
    vapor_status_t (VAPOR_CALL *page_pop)(char* buf, size_t cap);
    vapor_status_t (VAPOR_CALL *page_back)(char* buf, size_t cap);
    vapor_status_t (VAPOR_CALL *page_replace)(const vapor_page_t* p);
    size_t         (VAPOR_CALL *page_current)(char* buf, size_t cap);
    size_t         (VAPOR_CALL *page_list)(char* buf, size_t cap);
    int32_t        (VAPOR_CALL *page_depth)(void);
    vapor_status_t (VAPOR_CALL *page_store_set)(const char* page, const char* key,
                                                const char* json);
    size_t         (VAPOR_CALL *page_store_get)(const char* page, const char* key,
                                                char* buf, size_t cap);
    size_t         (VAPOR_CALL *page_view)(char* buf, size_t cap);
    vapor_status_t (VAPOR_CALL *css_load)(const char* module, const char* text);
    vapor_status_t (VAPOR_CALL *css_rule_add)(const vapor_css_rule_t* r);
    size_t         (VAPOR_CALL *css_query)(const char* selector, const char* state,
                                           char* buf, size_t cap);
    vapor_status_t (VAPOR_CALL *css_theme)(const char* name);
    size_t         (VAPOR_CALL *css_classes)(const char* module, char* buf, size_t cap);
    size_t         (VAPOR_CALL *css_view)(char* buf, size_t cap);
    vapor_status_t (VAPOR_CALL *css_clear)(void);
    vapor_status_t (VAPOR_CALL *module_load_file)(const char* path, char* buf, size_t cap);
    vapor_status_t (VAPOR_CALL *module_load)(const char* name, const char* text);
    vapor_status_t (VAPOR_CALL *module_import)(const char* mod, const char* from,
                                               const char* symbols);
    vapor_status_t (VAPOR_CALL *module_export)(const char* mod, const char* symbols);
    size_t         (VAPOR_CALL *module_resolve)(const char* mod, const char* symbol,
                                                char* buf, size_t cap);
    size_t         (VAPOR_CALL *module_symbols)(const char* mod, char* buf, size_t cap);
    size_t         (VAPOR_CALL *module_view)(char* buf, size_t cap);
    vapor_status_t (VAPOR_CALL *module_clear)(void);
};

/* 函数表尺寸探测：插件用 abi->struct_size >= VAPOR_ABI_SIZE_Rn 判断该修订可用。
 * 依赖 <stddef.h> 的 offsetof；sizeof 成员表达式不求值，合法常量表达式。 */
#define VAPOR_ABI_FIELD_END(f) (offsetof(vapor_abi_t, f) + sizeof(((vapor_abi_t*)0)->f))
#define VAPOR_ABI_SIZE_R1      VAPOR_ABI_FIELD_END(plugin_path)
#define VAPOR_ABI_SIZE_R2      VAPOR_ABI_FIELD_END(or_build)
#define VAPOR_ABI_SIZE_R3      VAPOR_ABI_FIELD_END(app_dispatch_key)
#define VAPOR_ABI_SIZE_R4      VAPOR_ABI_FIELD_END(ctx_graphic_key)
#define VAPOR_ABI_SIZE_R5         VAPOR_ABI_FIELD_END(attr_apply)
#define VAPOR_ABI_SIZE_R5_HYBRID VAPOR_ABI_FIELD_END(hybrid_diff)
#define VAPOR_ABI_SIZE_R6         VAPOR_ABI_FIELD_END(ctx_attention_focus)
#define VAPOR_ABI_SIZE_R7         VAPOR_ABI_FIELD_END(task_trace)
#define VAPOR_ABI_SIZE_R8         VAPOR_ABI_FIELD_END(parallel_epoch_bumps)
#define VAPOR_ABI_SIZE_R9         VAPOR_ABI_FIELD_END(parallel_effect_trace)
#define VAPOR_ABI_SIZE_R10        VAPOR_ABI_FIELD_END(frame_history)
#define VAPOR_ABI_SIZE_R11        VAPOR_ABI_FIELD_END(probe_config_view)
#define VAPOR_ABI_SIZE_R13        VAPOR_ABI_FIELD_END(commit_view)
#define VAPOR_ABI_SIZE_R14        VAPOR_ABI_FIELD_END(module_clear)

/* =========================================================================
 * 直接链接使用的导出符号（签名与 vapor_abi_t 字段一一对应）
 * ========================================================================= */
VAPOR_API uint32_t     VAPOR_CALL vapor_abi_version(void);
VAPOR_API uint32_t     VAPOR_CALL vapor_abi_capabilities(void);
VAPOR_API const char*  VAPOR_CALL vapor_abi_build_id(void);
VAPOR_API const vapor_abi_t* VAPOR_CALL vapor_abi_table(void);
VAPOR_API const char*  VAPOR_CALL vapor_status_message(vapor_status_t st);
VAPOR_API size_t       VAPOR_CALL vapor_last_error(char* buf, size_t cap);

VAPOR_API vapor_value_t* VAPOR_CALL vapor_value_none(void);
VAPOR_API vapor_value_t* VAPOR_CALL vapor_value_bool(int32_t v);
VAPOR_API vapor_value_t* VAPOR_CALL vapor_value_int(int64_t v);
VAPOR_API vapor_value_t* VAPOR_CALL vapor_value_real(double v);
VAPOR_API vapor_value_t* VAPOR_CALL vapor_value_str(const char* s);
VAPOR_API vapor_value_t* VAPOR_CALL vapor_value_strn(const char* s, size_t n);
VAPOR_API vapor_value_t* VAPOR_CALL vapor_value_list(void);
VAPOR_API vapor_value_t* VAPOR_CALL vapor_value_dict(void);
VAPOR_API vapor_value_t* VAPOR_CALL vapor_value_clone(const vapor_value_t* v);
VAPOR_API void           VAPOR_CALL vapor_value_release(vapor_value_t* v);
VAPOR_API vapor_type_t   VAPOR_CALL vapor_value_type(const vapor_value_t* v);
VAPOR_API int32_t        VAPOR_CALL vapor_value_get_bool(const vapor_value_t* v);
VAPOR_API int64_t        VAPOR_CALL vapor_value_get_int(const vapor_value_t* v);
VAPOR_API double         VAPOR_CALL vapor_value_get_real(const vapor_value_t* v);
VAPOR_API size_t         VAPOR_CALL vapor_value_str_size(const vapor_value_t* v);
VAPOR_API size_t         VAPOR_CALL vapor_value_str_copy(const vapor_value_t* v,
                                                        char* buf, size_t cap);
VAPOR_API size_t         VAPOR_CALL vapor_value_len(const vapor_value_t* v);
VAPOR_API vapor_value_t* VAPOR_CALL vapor_value_at(const vapor_value_t* v, size_t index);
VAPOR_API vapor_value_t* VAPOR_CALL vapor_value_dict_get(const vapor_value_t* v,
                                                        const char* key);
VAPOR_API vapor_status_t VAPOR_CALL vapor_value_list_append(vapor_value_t* v,
                                                           const vapor_value_t* x);
VAPOR_API vapor_status_t VAPOR_CALL vapor_value_dict_set(vapor_value_t* v,
                                                        const char* key,
                                                        const vapor_value_t* x);
VAPOR_API vapor_status_t VAPOR_CALL vapor_value_call(const vapor_value_t* fn,
                                                    const vapor_value_t* const* args,
                                                    size_t argc, vapor_value_t** out);
VAPOR_API size_t         VAPOR_CALL vapor_value_stringify(const vapor_value_t* v,
                                                         int32_t repr, char* buf,
                                                         size_t cap);

VAPOR_API vapor_ctx_t*   VAPOR_CALL vapor_ctx_new(void);
VAPOR_API vapor_ctx_t*   VAPOR_CALL vapor_ctx_new_default(void);
VAPOR_API void           VAPOR_CALL vapor_ctx_free(vapor_ctx_t* c);
VAPOR_API vapor_status_t VAPOR_CALL vapor_ctx_set(vapor_ctx_t* c, const char* name,
                                                  const vapor_value_t* v);
VAPOR_API vapor_value_t* VAPOR_CALL vapor_ctx_get(const vapor_ctx_t* c,
                                                  const char* name);
VAPOR_API int32_t        VAPOR_CALL vapor_ctx_has(const vapor_ctx_t* c,
                                                  const char* name);
VAPOR_API vapor_status_t VAPOR_CALL vapor_ctx_del(vapor_ctx_t* c, const char* name);
VAPOR_API size_t         VAPOR_CALL vapor_ctx_count(const vapor_ctx_t* c);

VAPOR_API vapor_status_t VAPOR_CALL vapor_expr_eval(const char* expr,
                                                   vapor_ctx_t* c,
                                                   vapor_value_t** out);
VAPOR_API size_t         VAPOR_CALL vapor_expr_deps(const char* expr, char* buf,
                                                   size_t cap, size_t* needed);

VAPOR_API vapor_status_t VAPOR_CALL vapor_ext_register_function(const vapor_fn_desc_t* desc);
VAPOR_API vapor_status_t VAPOR_CALL vapor_ext_register_constant(const char* name,
                                                              const vapor_value_t* v);
VAPOR_API vapor_status_t VAPOR_CALL vapor_ext_register_attr(const vapor_attr_desc_t* desc);
VAPOR_API vapor_status_t VAPOR_CALL vapor_ext_unregister(const char* name);
VAPOR_API void           VAPOR_CALL vapor_ext_clear(void);
VAPOR_API size_t         VAPOR_CALL vapor_ext_count(void);
VAPOR_API size_t         VAPOR_CALL vapor_ext_name_at(size_t i, char* buf, size_t cap);
VAPOR_API const char*    VAPOR_CALL vapor_ext_doc(const char* name);

VAPOR_API vapor_status_t VAPOR_CALL vapor_plugin_load(const char* path,
                                                     vapor_plugin_t** out);
VAPOR_API void           VAPOR_CALL vapor_plugin_unload(vapor_plugin_t* p);
VAPOR_API const char*    VAPOR_CALL vapor_plugin_path(const vapor_plugin_t* p);

/* =========================================================================
 * R2 导出符号（签名与 vapor_abi_t 的 R2 字段一一对应）
 * ========================================================================= */
VAPOR_API vapor_status_t VAPOR_CALL vapor_io_install(const vapor_io_t* io);
VAPOR_API void           VAPOR_CALL vapor_io_clear(void);
VAPOR_API int32_t        VAPOR_CALL vapor_io_installed(void);
VAPOR_API vapor_status_t VAPOR_CALL vapor_host_install(const vapor_host_t* host);
VAPOR_API void           VAPOR_CALL vapor_host_clear(void);
VAPOR_API int32_t        VAPOR_CALL vapor_host_installed(void);
VAPOR_API size_t         VAPOR_CALL vapor_host_groups(char* buf, size_t cap);

VAPOR_API vapor_status_t VAPOR_CALL vapor_value_from_json(const char* text,
                                                         vapor_value_t** out);
VAPOR_API size_t         VAPOR_CALL vapor_value_to_json(const vapor_value_t* v,
                                                       int32_t pretty, char* buf,
                                                       size_t cap);
VAPOR_API vapor_status_t VAPOR_CALL vapor_value_encode(const vapor_value_t* v,
                                                      int32_t format, char* buf,
                                                      size_t cap, size_t* needed);
VAPOR_API vapor_status_t VAPOR_CALL vapor_value_decode(int32_t format,
                                                      const char* bytes, size_t n,
                                                      vapor_value_t** out);
VAPOR_API vapor_status_t VAPOR_CALL vapor_sha256_hex(const char* data, size_t n,
                                                    char out[65]);
VAPOR_API size_t         VAPOR_CALL vapor_or_verify(const char* src, size_t n,
                                                   char* buf, size_t cap);
VAPOR_API vapor_status_t VAPOR_CALL vapor_configure(const char* json);
VAPOR_API size_t         VAPOR_CALL vapor_get_json(const char* name, char* buf,
                                                  size_t cap);
VAPOR_API size_t         VAPOR_CALL vapor_or_build(const char* tpl, char* buf,
                                                  size_t cap);

/* =========================================================================
 * R3 导出符号（签名与 vapor_abi_t 的 R3 字段一一对应）
 * ========================================================================= */
VAPOR_API vapor_status_t VAPOR_CALL vapor_app_create(const char* tpl,
                                                    const char* data_json,
                                                    int32_t width, vapor_app_t** out);
VAPOR_API void           VAPOR_CALL vapor_app_free(vapor_app_t* a);
VAPOR_API size_t         VAPOR_CALL vapor_app_render(vapor_app_t* a, char* buf, size_t cap);
VAPOR_API size_t         VAPOR_CALL vapor_app_set(vapor_app_t* a, const char* name,
                                                  const vapor_value_t* v,
                                                  char* buf, size_t cap);
VAPOR_API size_t         VAPOR_CALL vapor_app_dispatch(vapor_app_t* a,
                                                       const char* event,
                                                       const char* target,
                                                       const char* args_json,
                                                       char* buf, size_t cap);
VAPOR_API size_t         VAPOR_CALL vapor_app_frame_tick(vapor_app_t* a, double now,
                                                         char* buf, size_t cap);
VAPOR_API size_t         VAPOR_CALL vapor_app_mount(vapor_app_t* a, int32_t clear,
                                                    char* buf, size_t cap);
VAPOR_API vapor_status_t VAPOR_CALL vapor_app_unmount(vapor_app_t* a);
VAPOR_API vapor_status_t VAPOR_CALL vapor_app_close(vapor_app_t* a);
VAPOR_API size_t         VAPOR_CALL vapor_app_json(vapor_app_t* a, const char* what,
                                                    char* buf, size_t cap);
VAPOR_API vapor_status_t VAPOR_CALL vapor_app_eval(vapor_app_t* a, const char* expr,
                                                    vapor_value_t** out);
VAPOR_API vapor_status_t VAPOR_CALL vapor_app_inject_json(vapor_app_t* a,
                                                          const char* json);
VAPOR_API vapor_status_t VAPOR_CALL vapor_app_provide(vapor_app_t* a,
                                                       const char* name,
                                                       const vapor_value_t* v);
VAPOR_API vapor_status_t VAPOR_CALL vapor_app_on_key(vapor_app_t* a,
                                                      const char* name,
                                                      const char* expr);

VAPOR_API vapor_status_t VAPOR_CALL vapor_component_register(const vapor_component_desc_t* d);
VAPOR_API vapor_status_t VAPOR_CALL vapor_component_unregister(const char* name);
VAPOR_API size_t         VAPOR_CALL vapor_component_count(void);
VAPOR_API size_t         VAPOR_CALL vapor_component_name_at(size_t i, char* buf, size_t cap);
VAPOR_API size_t         VAPOR_CALL vapor_component_info(const char* name,
                                                         char* buf, size_t cap);

VAPOR_API vapor_status_t VAPOR_CALL vapor_ctx_eval(vapor_component_ctx_t* c,
                                                    const char* expr,
                                                    vapor_value_t** out);
VAPOR_API size_t         VAPOR_CALL vapor_ctx_interp(vapor_component_ctx_t* c,
                                                      const char* text,
                                                      char* buf, size_t cap);
VAPOR_API vapor_status_t VAPOR_CALL vapor_ctx_prop(vapor_component_ctx_t* c,
                                                    const char* name,
                                                    vapor_value_t** out);
VAPOR_API vapor_status_t VAPOR_CALL vapor_ctx_child(vapor_component_ctx_t* c,
                                                     int32_t index,
                                                     vapor_value_t** out);
VAPOR_API int32_t        VAPOR_CALL vapor_ctx_width(vapor_component_ctx_t* c);
VAPOR_API vapor_status_t VAPOR_CALL vapor_ctx_region(vapor_component_ctx_t* c,
                                                      int32_t out[4]);
VAPOR_API size_t         VAPOR_CALL vapor_ctx_tag(vapor_component_ctx_t* c,
                                                   char* buf, size_t cap);
VAPOR_API size_t         VAPOR_CALL vapor_ctx_text(vapor_component_ctx_t* c,
                                                    char* buf, size_t cap);
VAPOR_API size_t         VAPOR_CALL vapor_ctx_color(vapor_component_ctx_t* c,
                                                     char* buf, size_t cap);
VAPOR_API vapor_status_t VAPOR_CALL vapor_app_create_json(const char* root_json,
                                                          const char* data_json,
                                                          int32_t width,
                                                          vapor_app_t** out);
VAPOR_API size_t         VAPOR_CALL vapor_app_dispatch_key(vapor_app_t* a,
                                                            const char* name,
                                                            const char* args_json,
                                                            char* buf, size_t cap);

/* =========================================================================
 * R4 导出符号（签名与 vapor_abi_t 的 R4 字段一一对应）
 * ========================================================================= */
VAPOR_API vapor_status_t VAPOR_CALL vapor_caps_install(const vapor_caps_t* caps);
VAPOR_API void           VAPOR_CALL vapor_caps_clear(void);
VAPOR_API int32_t        VAPOR_CALL vapor_caps_installed(void);
VAPOR_API vapor_status_t VAPOR_CALL vapor_caps_detect(vapor_caps_t* out);
VAPOR_API vapor_status_t VAPOR_CALL vapor_frame_begin(uint64_t render_seq,
                                                      vapor_frame_t** out);
VAPOR_API size_t         VAPOR_CALL vapor_frame_commit(vapor_frame_t* f,
                                                       char* buf, size_t cap);
VAPOR_API vapor_status_t VAPOR_CALL vapor_ctx_caps(vapor_component_ctx_t* c,
                                                    vapor_value_t** out);
VAPOR_API vapor_status_t VAPOR_CALL vapor_ctx_graphic_place(
    vapor_component_ctx_t* c, const vapor_graphic_intent_t* it);
VAPOR_API vapor_status_t VAPOR_CALL vapor_ctx_graphic_delete(
    vapor_component_ctx_t* c, uint64_t id);
VAPOR_API uint64_t       VAPOR_CALL vapor_ctx_graphic_key(
    vapor_component_ctx_t* c, const char* key);

/* =========================================================================
 * R5 导出符号（签名与 vapor_abi_t 的 R5 字段一一对应）
 * ========================================================================= */
VAPOR_API vapor_status_t VAPOR_CALL vapor_attr_register(const vapor_attr_def_t* d,
                                                         vapor_attr_bits_t* out_bit);
VAPOR_API vapor_status_t VAPOR_CALL vapor_attr_unregister(const char* name);
VAPOR_API size_t         VAPOR_CALL vapor_attr_count(void);
VAPOR_API size_t         VAPOR_CALL vapor_attr_name_at(size_t i, char* buf, size_t cap);
VAPOR_API size_t         VAPOR_CALL vapor_attr_info(const char* name, char* buf, size_t cap);
VAPOR_API vapor_status_t VAPOR_CALL vapor_attr_place(const vapor_attr_span_t* span);
VAPOR_API void           VAPOR_CALL vapor_attr_clear(void);
VAPOR_API vapor_status_t VAPOR_CALL vapor_attr_selector_compile(
    const char* spec, vapor_attr_selector_t* out);
VAPOR_API size_t         VAPOR_CALL vapor_attr_select(const vapor_attr_selector_t* sel,
                                                       char* buf, size_t cap);
VAPOR_API size_t         VAPOR_CALL vapor_attr_spans_json(char* buf, size_t cap);
VAPOR_API int32_t        VAPOR_CALL vapor_diff_mode(void);
VAPOR_API vapor_status_t VAPOR_CALL vapor_diff_mode_set(int32_t mode);
VAPOR_API size_t         VAPOR_CALL vapor_col_diff(const char* prev, const char* next,
                                                    char* buf, size_t cap);
VAPOR_API vapor_status_t VAPOR_CALL vapor_col_diff_stats(vapor_col_stats_t* out);
VAPOR_API vapor_status_t VAPOR_CALL vapor_ctx_attr_place(
    vapor_component_ctx_t* c, const vapor_attr_span_t* span);
VAPOR_API vapor_attr_bits_t VAPOR_CALL vapor_ctx_attr_bits(vapor_component_ctx_t* c);
VAPOR_API size_t         VAPOR_CALL vapor_attr_apply(vapor_attr_bits_t bits,
                                                       char* buf, size_t cap);
VAPOR_API size_t         VAPOR_CALL vapor_hybrid_diff(const char* prev,
                                                       const char* next,
                                                       char* buf, size_t cap);

/* =========================================================================
 * R6 导出符号（签名与 vapor_abi_t 的 R6 字段一一对应）
 * ========================================================================= */
VAPOR_API vapor_status_t VAPOR_CALL vapor_attention_install(const vapor_attention_t* a);
VAPOR_API void           VAPOR_CALL vapor_attention_clear(void);
VAPOR_API int32_t        VAPOR_CALL vapor_attention_installed(void);
VAPOR_API size_t         VAPOR_CALL vapor_attention_focus(char* buf, size_t cap);
VAPOR_API vapor_status_t VAPOR_CALL vapor_attention_focus_set(const char* key);
VAPOR_API vapor_status_t VAPOR_CALL vapor_attention_viewport(int32_t* top, int32_t* h);
VAPOR_API vapor_status_t VAPOR_CALL vapor_attention_viewport_set(int32_t top, int32_t h);
VAPOR_API vapor_status_t VAPOR_CALL vapor_attention_watch(const char* key,
                                                           const char* deps_csv,
                                                           int32_t row, int32_t h);
VAPOR_API vapor_status_t VAPOR_CALL vapor_attention_dirty_rows(
    const int32_t* rows, size_t n);
VAPOR_API size_t         VAPOR_CALL vapor_attention_frame(uint64_t render_seq,
                                                           char* buf, size_t cap);
VAPOR_API size_t         VAPOR_CALL vapor_attention_decisions(char* buf, size_t cap);
VAPOR_API vapor_status_t VAPOR_CALL vapor_attention_stats(vapor_attention_stats_t* out);
VAPOR_API int32_t        VAPOR_CALL vapor_ctx_attention_weight(vapor_component_ctx_t* c);
VAPOR_API int32_t        VAPOR_CALL vapor_ctx_attention_decision(vapor_component_ctx_t* c);
VAPOR_API size_t         VAPOR_CALL vapor_ctx_attention_focus(vapor_component_ctx_t* c,
                                                               char* buf, size_t cap);

/* =========================================================================
 * R7 导出符号（签名与 vapor_abi_t 的 R7 字段一一对应）
 * ========================================================================= */
VAPOR_API vapor_status_t VAPOR_CALL vapor_parallel_install(const vapor_parallel_t* p);
VAPOR_API void           VAPOR_CALL vapor_parallel_clear(void);
VAPOR_API int32_t        VAPOR_CALL vapor_parallel_configured(void);
VAPOR_API vapor_status_t VAPOR_CALL vapor_parallel_budget(uint64_t budget_bytes,
                                                           uint32_t deadline_ms);
VAPOR_API vapor_status_t VAPOR_CALL vapor_task_submit(const vapor_task_desc_t* d,
                                                       uint64_t* out_task_id);
VAPOR_API vapor_status_t VAPOR_CALL vapor_task_cancel(uint64_t task_id);
VAPOR_API vapor_status_t VAPOR_CALL vapor_task_drain(uint64_t owner_begin,
                                                      uint64_t owner_end);
VAPOR_API vapor_status_t VAPOR_CALL vapor_task_stats(vapor_task_stats_t* out);
VAPOR_API vapor_status_t VAPOR_CALL vapor_task_wait(double now, uint32_t timeout_ms);
VAPOR_API vapor_status_t VAPOR_CALL vapor_task_take(uint64_t task_id,
                                                      vapor_task_result_t* out,
                                                      char* bytes, size_t cap,
                                                      size_t* needed);
VAPOR_API size_t         VAPOR_CALL vapor_task_results(char* buf, size_t cap);
VAPOR_API size_t         VAPOR_CALL vapor_task_trace(char* buf, size_t cap);

/* =========================================================================
 * R8 导出符号（边界补齐；不新增/改动任何既有描述符尺寸）
 * ========================================================================= */
VAPOR_API vapor_status_t VAPOR_CALL vapor_parallel_epoch_bump(void);
VAPOR_API uint64_t       VAPOR_CALL vapor_parallel_epoch(void);
VAPOR_API uint64_t       VAPOR_CALL vapor_parallel_state_write_touches(void);
VAPOR_API uint64_t       VAPOR_CALL vapor_parallel_budget_deferred(void);
VAPOR_API uint64_t       VAPOR_CALL vapor_parallel_host_calls(void);
VAPOR_API uint64_t       VAPOR_CALL vapor_parallel_epoch_bumps(void);

/* =========================================================================
 * R9 导出符号（收口；不新增/改动任何既有描述符尺寸）
 * ========================================================================= */
VAPOR_API vapor_status_t VAPOR_CALL vapor_parallel_replay_drain(void);
VAPOR_API uint64_t       VAPOR_CALL vapor_parallel_replay_applied(void);
VAPOR_API uint64_t       VAPOR_CALL vapor_parallel_replay_dropped(void);
VAPOR_API vapor_status_t VAPOR_CALL vapor_parallel_cost_observe(int32_t kind, double us);
VAPOR_API size_t         VAPOR_CALL vapor_parallel_cost_profile(char* buf, size_t cap);
VAPOR_API vapor_status_t VAPOR_CALL vapor_parallel_effect_owner(const char* effect_key,
                                                                const char* tag);
VAPOR_API size_t         VAPOR_CALL vapor_parallel_effect_trace(char* buf, size_t cap);

/* =========================================================================
 * R10 导出符号（A5 / B1 / B2 / D4；新表，不改既有描述符尺寸）
 * ========================================================================= */
VAPOR_API vapor_status_t VAPOR_CALL vapor_scroll_install(const vapor_scroll_t* t);
VAPOR_API void           VAPOR_CALL vapor_scroll_clear(void);
VAPOR_API int32_t        VAPOR_CALL vapor_scroll_installed(void);
VAPOR_API vapor_status_t VAPOR_CALL vapor_scroll_apply(const char* prev, const char* next,
                                                       int32_t down, char* buf, size_t cap);
VAPOR_API size_t         VAPOR_CALL vapor_scroll_view(char* buf, size_t cap);
VAPOR_API vapor_status_t VAPOR_CALL vapor_scroll_stats(vapor_scroll_stats_t* out);
VAPOR_API vapor_status_t VAPOR_CALL vapor_term_misc_install(const vapor_term_misc_t* t);
VAPOR_API void           VAPOR_CALL vapor_term_misc_clear(void);
VAPOR_API int32_t        VAPOR_CALL vapor_term_misc_installed(void);
VAPOR_API vapor_status_t VAPOR_CALL vapor_term_misc_emit(int32_t op, const char* text);
VAPOR_API size_t         VAPOR_CALL vapor_reactive_diag(vapor_app_t* a, char* buf, size_t cap);
VAPOR_API vapor_status_t VAPOR_CALL vapor_trace_sink_install(const vapor_trace_sink_t* t);
VAPOR_API void           VAPOR_CALL vapor_trace_sink_clear(void);
VAPOR_API int32_t        VAPOR_CALL vapor_trace_sink_installed(void);
VAPOR_API vapor_status_t VAPOR_CALL vapor_trace_emit(const char* source, const char* message);
VAPOR_API size_t         VAPOR_CALL vapor_trace_history(char* buf, size_t cap);
VAPOR_API size_t         VAPOR_CALL vapor_frame_history(vapor_app_t* a, int32_t n,
                                                       int32_t mode, char* buf, size_t cap);

/* =========================================================================
 * R11 导出符号（C1 Cell 网格 / C2 指令总线 / C3 图形句柄 / D3 探测可配）
 * ========================================================================= */
VAPOR_API vapor_status_t VAPOR_CALL vapor_draw_install(const vapor_draw_t* t);
VAPOR_API void           VAPOR_CALL vapor_draw_clear(void);
VAPOR_API int32_t        VAPOR_CALL vapor_draw_installed(void);
VAPOR_API vapor_status_t VAPOR_CALL vapor_draw_cell(int32_t layer, int32_t row, int32_t col,
                                                    uint32_t cp, int32_t width,
                                                    int32_t fg, int32_t bg, uint32_t attrs);
VAPOR_API vapor_status_t VAPOR_CALL vapor_draw_dirty_rect(int32_t layer, int32_t r0,
                                                          int32_t c0, int32_t r1, int32_t c1);
VAPOR_API vapor_status_t VAPOR_CALL vapor_draw_layer(int32_t z, int32_t visible, int32_t* out);
VAPOR_API size_t         VAPOR_CALL vapor_draw_frame(char* buf, size_t cap);
VAPOR_API vapor_status_t VAPOR_CALL vapor_draw_compose(void);
VAPOR_API vapor_status_t VAPOR_CALL vapor_draw_raw(const char* bytes);
VAPOR_API vapor_status_t VAPOR_CALL vapor_graphic_create(const vapor_graphic_t* g);
VAPOR_API vapor_status_t VAPOR_CALL vapor_graphic_destroy(uint64_t id);
VAPOR_API int32_t        VAPOR_CALL vapor_graphic_query(uint64_t id, vapor_graphic_t* out);
VAPOR_API size_t         VAPOR_CALL vapor_graphic_list(char* buf, size_t cap);
VAPOR_API int32_t        VAPOR_CALL vapor_graphic_count(void);
VAPOR_API vapor_status_t VAPOR_CALL vapor_probe_config_install(const vapor_probe_config_t* p);
VAPOR_API void           VAPOR_CALL vapor_probe_config_clear(void);
VAPOR_API int32_t        VAPOR_CALL vapor_probe_config_installed(void);
VAPOR_API size_t         VAPOR_CALL vapor_probe_config_view(char* buf, size_t cap);

/* =========================================================================
 * R13 导出符号（caps 后继机制 / A2 / A4 / C3 / D1 / D2 / D4 / D5 / 结构化 commit）
 * ========================================================================= */
VAPOR_API uint32_t       VAPOR_CALL vapor_abi_revision(void);
VAPOR_API int32_t        VAPOR_CALL vapor_capability_query(const char* name);
VAPOR_API size_t         VAPOR_CALL vapor_capability_names(char* buf, size_t cap);
VAPOR_API int32_t        VAPOR_CALL vapor_capability_count(void);
VAPOR_API vapor_status_t VAPOR_CALL vapor_app_create_full(const char* json, vapor_app_t** out);
VAPOR_API vapor_status_t VAPOR_CALL vapor_app_create_html(const char* html, const char* data_json,
                                                         int32_t width, vapor_app_t** out);
VAPOR_API vapor_status_t VAPOR_CALL vapor_app_on_key_event(vapor_app_t* a, const char* key,
                                                           const char* event);
VAPOR_API size_t         VAPOR_CALL vapor_app_construct_view(vapor_app_t* a, char* buf, size_t cap);
VAPOR_API double         VAPOR_CALL vapor_attention_auto_refresh(vapor_app_t* a, double sec);
VAPOR_API double         VAPOR_CALL vapor_auto_refresh_tick(vapor_app_t* a, double now);
VAPOR_API double         VAPOR_CALL vapor_frame_budget_ms(double ms);
VAPOR_API size_t         VAPOR_CALL vapor_frame_timing_view(char* buf, size_t cap);
VAPOR_API vapor_status_t VAPOR_CALL vapor_parser_provider_install(const vapor_parser_provider_t* p);
VAPOR_API void           VAPOR_CALL vapor_parser_provider_clear(void);
VAPOR_API int32_t        VAPOR_CALL vapor_parser_provider_installed(void);
VAPOR_API size_t         VAPOR_CALL vapor_expr_expand(const char* expr, char* buf, size_t cap);
VAPOR_API size_t         VAPOR_CALL vapor_expr_eval_ext(const char* expr, char* buf, size_t cap);
VAPOR_API vapor_status_t VAPOR_CALL vapor_or_segments_align(const char* in_path, const char* out_path);
VAPOR_API vapor_status_t VAPOR_CALL vapor_or_inject_data(const char* path, const char* json);
VAPOR_API size_t         VAPOR_CALL vapor_vapor_key(const char* tpl, const char* data_json,
                                                    char* buf, size_t cap);
VAPOR_API size_t         VAPOR_CALL vapor_or_interop_view(char* buf, size_t cap);
VAPOR_API vapor_status_t VAPOR_CALL vapor_plugin_meta_install(const vapor_plugin_meta_t* m);
VAPOR_API size_t         VAPOR_CALL vapor_plugin_query(const char* name, char* buf, size_t cap);
VAPOR_API size_t         VAPOR_CALL vapor_plugin_meta_list(char* buf, size_t cap);
VAPOR_API int32_t        VAPOR_CALL vapor_capability_negotiate(const char* needed);
VAPOR_API size_t         VAPOR_CALL vapor_image_decode(const void* data, size_t len,
                                                       char* buf, size_t cap);
VAPOR_API vapor_status_t VAPOR_CALL vapor_graphic_from_image(uint64_t id, const void* data,
                                                            size_t len, int32_t w, int32_t h);
VAPOR_API vapor_status_t VAPOR_CALL vapor_hyperlink_create(const vapor_hyperlink_t* h);
VAPOR_API vapor_status_t VAPOR_CALL vapor_hyperlink_destroy(uint64_t id);
VAPOR_API int32_t        VAPOR_CALL vapor_hyperlink_query(uint64_t id, vapor_hyperlink_t* out);
VAPOR_API size_t         VAPOR_CALL vapor_hyperlink_list(char* buf, size_t cap);
VAPOR_API int32_t        VAPOR_CALL vapor_hyperlink_count(void);
VAPOR_API vapor_status_t VAPOR_CALL vapor_commit_structured(uint64_t render_seq,
                                                            const char* line_diff,
                                                            int32_t graphic_dirty);
VAPOR_API int32_t        VAPOR_CALL vapor_commit_structured_installed(void);
VAPOR_API size_t         VAPOR_CALL vapor_commit_view(char* buf, size_t cap);

/* =========================================================================
 * R14 导出符号（动画 / 页面 / CSS 语义 / 跨文件模块）
 * ========================================================================= */
VAPOR_API vapor_status_t VAPOR_CALL vapor_anim_create(const vapor_anim_t* a);
VAPOR_API vapor_status_t VAPOR_CALL vapor_anim_destroy(const char* name);
VAPOR_API size_t         VAPOR_CALL vapor_anim_list(char* buf, size_t cap);
VAPOR_API int32_t        VAPOR_CALL vapor_anim_count(void);
VAPOR_API vapor_status_t VAPOR_CALL vapor_anim_start(const char* name, double now);
VAPOR_API vapor_status_t VAPOR_CALL vapor_anim_stop(const char* name);
VAPOR_API vapor_status_t VAPOR_CALL vapor_anim_tick(double now, uint64_t render_seq);
VAPOR_API size_t         VAPOR_CALL vapor_anim_value(const char* name, char* buf, size_t cap);
VAPOR_API vapor_status_t VAPOR_CALL vapor_anim_stats(vapor_anim_stats_t* out);
VAPOR_API vapor_status_t VAPOR_CALL vapor_page_push(const vapor_page_t* p);
VAPOR_API vapor_status_t VAPOR_CALL vapor_page_pop(char* buf, size_t cap);
VAPOR_API vapor_status_t VAPOR_CALL vapor_page_back(char* buf, size_t cap);
VAPOR_API vapor_status_t VAPOR_CALL vapor_page_replace(const vapor_page_t* p);
VAPOR_API size_t         VAPOR_CALL vapor_page_current(char* buf, size_t cap);
VAPOR_API size_t         VAPOR_CALL vapor_page_list(char* buf, size_t cap);
VAPOR_API int32_t        VAPOR_CALL vapor_page_depth(void);
VAPOR_API vapor_status_t VAPOR_CALL vapor_page_store_set(const char* page, const char* key,
                                                        const char* json);
VAPOR_API size_t         VAPOR_CALL vapor_page_store_get(const char* page, const char* key,
                                                        char* buf, size_t cap);
VAPOR_API size_t         VAPOR_CALL vapor_page_view(char* buf, size_t cap);
VAPOR_API vapor_status_t VAPOR_CALL vapor_css_load(const char* module, const char* text);
VAPOR_API vapor_status_t VAPOR_CALL vapor_css_rule_add(const vapor_css_rule_t* r);
VAPOR_API size_t         VAPOR_CALL vapor_css_query(const char* selector, const char* state,
                                                    char* buf, size_t cap);
VAPOR_API vapor_status_t VAPOR_CALL vapor_css_theme(const char* name);
VAPOR_API size_t         VAPOR_CALL vapor_css_classes(const char* module, char* buf, size_t cap);
VAPOR_API size_t         VAPOR_CALL vapor_css_view(char* buf, size_t cap);
VAPOR_API vapor_status_t VAPOR_CALL vapor_css_clear(void);
VAPOR_API vapor_status_t VAPOR_CALL vapor_module_load_file(const char* path, char* buf, size_t cap);
VAPOR_API vapor_status_t VAPOR_CALL vapor_module_load(const char* name, const char* text);
VAPOR_API vapor_status_t VAPOR_CALL vapor_module_import(const char* mod, const char* from,
                                                        const char* symbols);
VAPOR_API vapor_status_t VAPOR_CALL vapor_module_export(const char* mod, const char* symbols);
VAPOR_API size_t         VAPOR_CALL vapor_module_resolve(const char* mod, const char* symbol,
                                                         char* buf, size_t cap);
VAPOR_API size_t         VAPOR_CALL vapor_module_symbols(const char* mod, char* buf, size_t cap);
VAPOR_API size_t         VAPOR_CALL vapor_module_view(char* buf, size_t cap);
VAPOR_API vapor_status_t VAPOR_CALL vapor_module_clear(void);

/* ---- 鼠标追踪输入模式（不占 vapor_abi_t 字段，纯追加导出） ----------------
 * 开启 ?1000h/?1002h/?1006h 追踪后，stdin 必须保持 ICANON|ECHO 关闭；
 * 否则终端内核会把到达的 SGR 鼠标序列回显到屏幕（协议字节原样穿透）。
 * enable: 1=进入持久 non-ECHO 并保存原 termios；0=恢复；<0=只查询。
 * 返回当前持久 raw 状态（1/0）；stdin 非 tty 时无副作用并返回 0。
 * vapor_io_install 在 is_tty 为真时会自动开启，vapor_io_clear 自动恢复。 */
VAPOR_API int32_t VAPOR_CALL vapor_tty_raw(int32_t enable);

#if defined(__cplusplus)
} /* extern "C" */
#endif

#endif /* VAPOR_EXPR_ABI_H */
