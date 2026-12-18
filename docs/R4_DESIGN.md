# R4 追加段字段设计（历史候选稿 · 已被八条硬决策取代）

> ⚠️ **本文是历史设计候选稿，不是当前实现规范。** R4 已按「八条硬决策」落地：
> `vapor_caps_t` / `vapor_frame_t` / `vapor_graphic_intent_t` + epoch 注册表，
> `vapor_component_desc_t` **纯追加 `graphic_render`**（不再冻结），
> 图形是**旁路意图**而非 `vapor_graphic_t` 句柄 + `graphic_*` 函数组。
> 当前规范见 **`docs/GRAPHIC_ABI.md`**，实现见 `src/graphic.cpp` / `src/graphic_abi.cpp`，
> 70 项断言见 `tests/test_graphic_abi.c`。本文保留仅供设计演进追溯。
>
> 原文（当时尚未实现）：本文只做**接口设计**：给出可直接抄进 `include/vapor/expr_abi.h` 的 C 字段定义、`vapor_abi_t` 的 R4 追加段、能力位/状态码、生命周期契约与迁移路径。
> 现状与三张已发布视图见 `docs/ARCHITECTURE.md`；R1/R2/R3 规范见 `docs/EXPR_ABI.md`、`docs/HOST_ABI.md`、`docs/APP_ABI.md`。

---

## 0. 两个决策的结论（先给答案）

| 决策点 | 结论 | 一句话理由 |
|---|---|---|
| **探测结果** | **另开 `vapor_caps_t`（纯数据快照），并把 `vapor_io_t` 冻结在 R2 形状** | 能力是「宿主→引擎的一次性数据」，IO 是「引擎→宿主的回调表」；方向、生命周期、消费方全不同，且扩 `vapor_io_t` 会破坏已发布的 `io_install` 尺寸校验 |
| **图形意图** | **独立旁路：`vapor_graphic_t` 句柄 + `vapor_graphic_desc_t` + 图形注册表 + `graphic_*` 函数组；`vapor_component_desc_t` 冻结不动** | 组件描述符是**静态注册项**，图形是**带 id/placement/delete 的跨帧运行时实例**；`render` 返回 `Value`、`ctx` 借用，语义与生命周期都冲突 |

由此 R4 形成 **5 张职责正交的表/描述符**，而不是把新能力继续往旧表里塞：

```mermaid
flowchart LR
  subgraph FROZEN["冻结（R2/R3 形状不变）"]
    IO["vapor_io_t · 72B<br/>回调表：raw 字节 / 输入 / 时钟"]
    HOST["vapor_host_t · 40B<br/>回调表：服务分派"]
    COMP["vapor_component_desc_t · 48B<br/>静态注册描述符"]
  end
  subgraph NEW["R4 新增"]
    CAPS["vapor_caps_t<br/>纯数据快照 · 无回调 · 无 destroy"]
    CMD["vapor_cmd_t<br/>回调表：结构化绘制指令总线"]
    GD["vapor_graphic_desc_t<br/>实例描述符 + vapor_graphic_t 句柄"]
  end
  CAPS -->|"告诉引擎能画什么"| CMD
  GD -->|"图形意图"| CMD
  COMP -.->|"render 回调中可调用<br/>graphic_place，但图形不归组件所有"| GD
  IO -.->|"降级为 raw passthrough 逃生舱"| CMD
```

| 名字 | 性质 | 方向 | 生命周期 | `struct_size` |
|---|---|---|---|---|
| `vapor_io_t` | 回调表（冻结） | 引擎 → 宿主 | 安装期，`destroy` 回调 | 72（不再变） |
| `vapor_host_t` | 回调表（冻结） | 引擎 → 宿主 | 安装期，`destroy` 回调 | 40 |
| `vapor_caps_t` | **数据快照**（新） | 宿主 → 引擎 | 引擎 clone 缓存，**无 user/destroy** | 版本化 |
| `vapor_cmd_t` | 回调表（新） | 引擎 → 宿主 | 安装期，`destroy` 回调 | 版本化 |
| `vapor_graphic_desc_t` | **实例描述符**（新） | 宿主 → 引擎 | 实例级，`destroy` 回调 | 版本化 |
| `vapor_component_desc_t` | 静态描述符（冻结） | 宿主 → 引擎 | 注册期，`destroy` 回调 | 48 |

---

## 1. 为什么不能扩 `vapor_io_t`：一个硬兼容证据

`src/host_abi.cpp` 的已发布校验是：

```c
if (io->struct_size < sizeof(vapor_io_t) || io->abi_version != VAPOR_ABI_VERSION)
    return VAPOR_ERR_BAD_VERSION;
```

`vapor_io_t` 现在 `sizeof = 72`。R2 编译的宿主填 `struct_size = 72`。一旦把 `probe_caps` 等字段追加到 `vapor_io_t`，`sizeof(vapor_io_t)` 变大，**R4 引擎会把所有 R2 宿主判成 `VAPOR_ERR_BAD_VERSION`** —— 这是真实可复现的回归，不是理论顾虑。要扩表就得把校验改成 `>= VAPOR_IO_SIZE_R2` 并引入尺寸下限常量，等于修改已发布语义。

更根本的是四条错配：

1. **方向反了**：`vapor_io_t` 全是「引擎调宿主」，能力探测结果是「宿主声明给引擎」。塞进去要新增一个「宿主调引擎填数据」的回调，表里同时存在两个方向的语义。
2. **生命周期错配**：`io_install` 用 `shared_ptr<void>` 持有 `user` 并在 `io_clear` 调 `destroy`。能力快照应该**脱离后端存活**——`io_clear` 之后引擎仍需知道「曾经支持 Kitty」，才能决定回落路径与 `<ComponentError>` 之外的降级策略。挂在 `user` 生命周期上会在卸载瞬间丢失判定依据。
3. **消费方不同**：caps 要被合成器、图形注册表、滚动策略、`app_json` 诊断视图、`.or` IR 编译期决策共同读取；IO 表只被 `tty_out`/`read_key`/`dimensions`/`frame_tick` 消费。挂在 IO 表里等价于「必须装 IO 后端才能报能力」，而 GUI/Web backend 恰恰不该装 POSIX IO 表。
4. **纯回调表被污染**：现有 6 个字段全是函数指针，尾部 `user`/`destroy`；混入整数/位掩码后，`io_snapshot()` 的整表 clone 会把可变数据也复制一份，读侧还要再判断「这份快照里的 caps 是不是最新的」。

所以：**`vapor_io_t` 冻结，能力独立成值类型**。想让 IO 后端「顺带」报能力，走 `caps_report()` 显式上报一次即可，不产生隐式耦合。

---

## 2. `vapor_caps_t`：能力快照的具体字段

### 2.1 位掩码用宏不用 enum

C99 的 enum 常量类型是 `int`，`1 << 48` 就会 UB。R4 的 64 位能力掩码一律用 `#define` + `uint64_t` 字段，这是刻意的，不要"顺手改成 enum"。

```c
/* ---- R4：能力位（uint64_t 掩码，分四段） ---- */
#define VAPOR_CAPS_MAGIC       0x56504353u  /* "VPCS" */

/* 渲染面 0..15 */
#define VAPOR_CAP_CELL_GRID       (1ull << 0)  /* 支持 cell 网格绘制 */
#define VAPOR_CAP_DIRTY_RECT      (1ull << 1)  /* 支持 (row,col) 脏区增量 */
#define VAPOR_CAP_LAYERS          (1ull << 2)  /* 支持 layer / z-order */
#define VAPOR_CAP_SGR_FOLD        (1ull << 3)  /* backend 自行折叠 SGR */
#define VAPOR_CAP_TRUECOLOR       (1ull << 4)
#define VAPOR_CAP_COLOR256        (1ull << 5)
#define VAPOR_CAP_OSC8            (1ull << 6)
#define VAPOR_CAP_UNICODE_WIDTH   (1ull << 7)  /* backend 认可引擎算的显示宽度 */
/* 滚动 16..31 */
#define VAPOR_CAP_SCROLL_REGION   (1ull << 16) /* DECSTBM 可用 */
#define VAPOR_CAP_SCROLLBACK      (1ull << 17) /* 存在 scrollback */
#define VAPOR_CAP_ALT_SCREEN      (1ull << 18) /* ?1049h 可用 */
#define VAPOR_CAP_VIEWPORT        (1ull << 19) /* 引擎可持有视口 */
#define VAPOR_CAP_RESIZE_EVENT    (1ull << 20)
#define VAPOR_CAP_SCROLL_OPS      (1ull << 21) /* CSI nS / nT 可用 */
/* 图形 32..47 */
#define VAPOR_CAP_SIXEL           (1ull << 32)
#define VAPOR_CAP_KITTY           (1ull << 33)
#define VAPOR_CAP_ITERM2          (1ull << 34)
#define VAPOR_CAP_GRAPHIC_PLACE   (1ull << 35) /* 按 placement 摆放 */
#define VAPOR_CAP_GRAPHIC_DELETE  (1ull << 36) /* 可显式删除 id */
#define VAPOR_CAP_GRAPHIC_Z       (1ull << 37) /* 图形可参与层序 */
#define VAPOR_CAP_GRAPHIC_ALPHA   (1ull << 38)
#define VAPOR_CAP_GRAPHIC_STREAM  (1ull << 39) /* 支持分块 source 回调 */
/* 输入 48..63 */
#define VAPOR_CAP_MOUSE_SGR       (1ull << 48)
#define VAPOR_CAP_MOUSE_X10       (1ull << 49)
#define VAPOR_CAP_KEY_REPORTING   (1ull << 50)
#define VAPOR_CAP_FOCUS_EVENT     (1ull << 51)
#define VAPOR_CAP_BRACKETED_PASTE (1ull << 52)

/* caps.flags：所有权与回落策略（不是能力，是契约选择） */
#define VAPOR_CAPS_F_HOST_OWNS_SCROLLBACK   (1u << 0)
#define VAPOR_CAPS_F_ENGINE_OWNS_SCROLLBACK (1u << 1)
#define VAPOR_CAPS_F_RAW_FALLBACK          (1u << 2) /* 允许退回 io.write 字节流 */
#define VAPOR_CAPS_F_AUTO_PROBE            (1u << 3) /* 允许引擎内建探测合并 */

/* 图形协议编号（uint32，无溢出问题） */
#define VAPOR_GRAPHIC_PROTO_NONE     0u
#define VAPOR_GRAPHIC_PROTO_SIXEL    1u
#define VAPOR_GRAPHIC_PROTO_KITTY    2u
#define VAPOR_GRAPHIC_PROTO_ITERM2   3u
#define VAPOR_GRAPHIC_PROTO_CUSTOM   4u

/* caps.present：哪些可选数值字段有效（避免用 0/-1 当哨兵） */
#define VAPOR_CAPS_P_SCROLLBACK_LINES (1ull << 0)
#define VAPOR_CAPS_P_LAYERS_MAX       (1ull << 1)
#define VAPOR_CAPS_P_CELL_PX          (1ull << 2)
#define VAPOR_CAPS_P_GRAPHIC_BYTES    (1ull << 3)
#define VAPOR_CAPS_P_GRAPHIC_PROTO    (1ull << 4)
#define VAPOR_CAPS_P_DIRTY_MAX        (1ull << 5)
```

### 2.2 结构体

```c
/* R4：能力快照。纯数据、无函数指针、无 user/destroy。
 * 宿主通过 caps_report() 上报；引擎 clone 并缓存，caps_get / caps_json 可查询。
 * 只在末尾追加；struct_size >= VAPOR_CAPS_SIZE_R4 才可读 R4 全部字段。 */
typedef struct vapor_caps {
    uint32_t struct_size;      /* = sizeof(vapor_caps_t) */
    uint32_t abi_version;      /* = VAPOR_ABI_VERSION（恒为 1） */
    uint32_t magic;            /* = VAPOR_CAPS_MAGIC */
    uint32_t flags;            /* VAPOR_CAPS_F_* */
    uint64_t present;          /* VAPOR_CAPS_P_*：可选字段有效位 */
    uint64_t caps;             /* VAPOR_CAP_* 能力位掩码 */
    int32_t  scrollback_lines; /* -1 = 终端拥有 / 0 = 无 / >0 = 缓冲行数 */
    int32_t  layers_max;       /* 0 = 不支持分层 */
    int32_t  cell_px_w;        /* 单元格像素宽，图形 placement 换算用 */
    int32_t  cell_px_h;        /* 单元格像素高 */
    uint32_t graphic_max_bytes;/* 单次传输上限，0 = 不限 */
    uint32_t graphic_proto;    /* VAPOR_GRAPHIC_PROTO_* */
    uint32_t dirty_rect_max;   /* 每帧最大脏区数，0 = 全画 */
} vapor_caps_t;
#define VAPOR_CAPS_SIZE_R4 (sizeof(vapor_caps_t))
```

**设计要点**

- `magic` 让引擎能识别「宿主填的是不是 caps 结构」，与 `vapor_abi_t.magic="VPAB"` 同套路。
- `present` 解决「`scrollback_lines=-1` 是合法值、`graphic_max_bytes=0` 是合法值」的哨兵歧义：未置位的字段一律按引擎默认，不猜 `0`。
- **不加 `reserved[N]`**：R1→R3 已经证明「末尾追加 + `struct_size` 判读」够用，加保留位反而诱导宿主乱填。R5 继续追加并定义 `VAPOR_CAPS_SIZE_R5`。
- `flags` 把「谁拥有 scrollback」显式化，正是 `docs/ARCHITECTURE.md` 第 9 节指出的悬空契约；`VAPOR_CAPS_F_RAW_FALLBACK` 决定 `vapor_io_t.write` 何时作为逃生舱启用。
- 引擎内建探测（`NO_COLOR`/`COLORTERM`/`TERM`/`isatty`/`ioctl`）在 `VAPOR_CAPS_F_AUTO_PROBE` 置位时**合并进** `caps_get` 的返回视图，`caps_report` 上报的是宿主声明值；`caps_json` 给 `app_json` 新增视图用。

---

## 3. `vapor_cmd_t`：结构化指令总线（替代「扩 IO 表」）

`vapor_io_t` 冻结后，R4 的绘制指令出口**另开一张回调表**。各 backend 在这里自己编码成 ANSI / Sixel / Kitty / GUI 绘制调用，而不是像现在这样收到拼好的字节串。

### 3.1 Cell 与指令表

```c
/* R4：单个单元格。OSC8 超链接从「行内字节」升级为 link_id 句柄。 */
#define VAPOR_CELL_ATTR_BOLD      (1u << 0)
#define VAPOR_CELL_ATTR_DIM       (1u << 1)
#define VAPOR_CELL_ATTR_ITALIC    (1u << 2)
#define VAPOR_CELL_ATTR_UNDERLINE (1u << 3)
#define VAPOR_CELL_ATTR_REVERSE   (1u << 4)
#define VAPOR_CELL_ATTR_STRIKE    (1u << 5)
#define VAPOR_CELL_COLOR_NONE     0u  /* 高 8 位 = 模式 */
#define VAPOR_CELL_COLOR_BASIC    1u
#define VAPOR_CELL_COLOR_256      2u
#define VAPOR_CELL_COLOR_RGB      3u
#define VAPOR_CELL_COLOR_PACK(mode, v) (((uint32_t)(mode) << 24) | ((uint32_t)(v) & 0x00ffffffu))

typedef struct vapor_cell {
    uint32_t struct_size;
    uint32_t cp;        /* Unicode 码点；0 = 空 */
    uint32_t width;     /* 显示宽度 0/1/2；0 = 组合字符或续占格 */
    uint32_t fg, bg;    /* VAPOR_CELL_COLOR_PACK 打包 */
    uint32_t attrs;     /* VAPOR_CELL_ATTR_* */
    uint64_t link_id;   /* OSC8 句柄 id；0 = 无 */
} vapor_cell_t;

/* R4：绘制指令总线。全部为「引擎 → 宿主」，缺项按 caps 回落。 */
typedef struct vapor_cmd {
    uint32_t struct_size;
    uint32_t abi_version;
    /* 帧边界：seq 单调递增，backend 可据此丢帧/幂等；present 表示一帧指令提交完毕 */
    vapor_status_t (VAPOR_CALL *begin_frame)(void* user, uint64_t seq,
                                             int32_t width, int32_t height);
    vapor_status_t (VAPOR_CALL *set_layer)(void* user, int32_t z);
    vapor_status_t (VAPOR_CALL *draw_cell)(void* user, int32_t row, int32_t col,
                                           const vapor_cell_t* cell);
    vapor_status_t (VAPOR_CALL *clear_rect)(void* user,
                                            int32_t r0, int32_t c0,
                                            int32_t r1, int32_t c1);
    vapor_status_t (VAPOR_CALL *set_scroll_region)(void* user,
                                                   int32_t top, int32_t bottom);
    vapor_status_t (VAPOR_CALL *scroll)(void* user, int32_t lines, int32_t down);
    vapor_status_t (VAPOR_CALL *graphic_place)(void* user,
                                                const vapor_graphic_t* g);
    vapor_status_t (VAPOR_CALL *graphic_delete)(void* user, uint64_t id);
    vapor_status_t (VAPOR_CALL *present)(void* user);
    void* user;
    vapor_destroy_fn_t destroy;
} vapor_cmd_t;
#define VAPOR_CMD_SIZE_R4 (sizeof(vapor_cmd_t))
```

- `begin_frame` 的 `seq` 对应现有 `App::render_seq` / `frame_seq`，把帧身份显式交给 backend。
- `present` 与 `io.flush` 不是一回事：`flush` 是字节缓冲刷新，`present` 是**一帧指令的提交边界**（GUI backend 在这里交换前后缓冲）。
- `clear_rect` 只用于脏区/滚动清理；没有 `draw_text` —— 文本一律走 `draw_cell`，保证「字符网格」是唯一模型，不再有「行字符串」第二条路径。
- 所有回调返回 `VAPOR_ERR_UNSUPPORTED` 时，引擎按 `caps` 判定是否回落 `vapor_io_t.write`（`RAW_FALLBACK`）；失败写 `last_error`，不中断整帧。

### 3.2 与现状的对应

| 现状（字节流） | R4 指令总线 |
|---|---|
| `merge_window` / `paint_frame` 行级 diff | `begin_frame` + `draw_cell` + `clear_rect`（脏区由引擎算好） |
| `CSI r` 恢复滚动区 | `set_scroll_region` |
| `scroll_shift` / `decstbm`（悬空工具函数） | `scroll` / `set_scroll_region` 正式接入 |
| `fold_sgr` 在进 sink 前折叠 | `VAPOR_CAP_SGR_FOLD` 置位时由 backend 负责 |
| OSC8 作为行内字节随行 diff | `vapor_cell_t.link_id` + `link_register` |
| `tty_out` 唯一出口 | `cmd_*` 主路径；`write` 仅在 `RAW_FALLBACK` 时启用 |

---

## 4. 图形独立旁路：`vapor_graphic_t` 与 `vapor_graphic_desc_t`

### 4.1 为什么不能塞进 `vapor_component_desc_t`

| 冲突点 | `vapor_component_desc_t`（R3，冻结 48B） | 图形意图需要 |
|---|---|---|
| 性质 | **静态注册项**：注册一次，按 tag 查表 | **动态实例**：多个、可增删改、跨帧存活 |
| `render` 返回值 | `vapor_value_t*`（字符串或列表），经 `rc.lines()` 拆行 | `id` + `placement` + `format` + `data` + `delete` |
| `ctx` 生命周期 | 借用句柄，**仅回调期间有效** | 图形句柄必须跨帧有效，卸载时发 `graphic_delete` 给 backend |
| 优先级链 | `appabi::is_abi_component(tag)` 优先于硬编码 tag 分支 | 属于**合成器阶段**（网格/层拍平之后），不在 `<tag>` 分派链上 |
| 回滚语义 | 插件 checkpoint 按 id 区间注销注册项 | 必须**逐个发 delete 指令**，否则终端侧残留图像 |
| 错误回落 | `<ComponentError: tag>` | 应是「该帧跳过图形 + 重放 placement」，不是渲染一行错误文本 |

结论：**`vapor_component_desc_t` 一个字段都不动**，图形走完全独立的注册表 + 指令回调。组件的接缝是「`render` 回调里通过函数表调 `graphic_place`」，返回的 `Value` 照旧可以是占位空格行，让合成器知道这里留白 —— 图形所有权仍归全局注册表。

### 4.2 字段定义

```c
/* expr_abi.h 的 opaque 句柄区（与 vapor_app_t 并列）需先加：
 *   typedef struct vapor_graphic_s vapor_graphic_t;
 * 以便 vapor_cmd_t 的 graphic_place 引用；实体只在 abi_handles.hpp 定义。
 *
 * abi_handles.hpp 追加（C++ 内部实体，C 侧仍是不完整类型）：
 *   struct vapor_graphic_s {
 *       uint64_t id;
 *       vapor_graphic_desc_t desc;      // clone（含 data 深拷贝或 source 回调）
 *       std::shared_ptr<void> owner;
 *       bool placed = false;
 *   };
 */
typedef struct vapor_graphic_s vapor_graphic_t;   /* opaque 句柄（R4） */

/* 流式数据源：offset 起读最多 cap 字节，写 *n 与 *eof */
typedef vapor_status_t (VAPOR_CALL *vapor_graphic_source_fn)(
    void* user, uint64_t offset, void* buf, size_t cap,
    size_t* n, int32_t* eof);

#define VAPOR_GRAPHIC_FMT_PNG         1u
#define VAPOR_GRAPHIC_FMT_JPEG        2u
#define VAPOR_GRAPHIC_FMT_RGBA        3u
#define VAPOR_GRAPHIC_FMT_SIXEL       4u
#define VAPOR_GRAPHIC_FMT_KITTY_CHUNK 5u
#define VAPOR_GRAPHIC_FMT_CUSTOM      6u

#define VAPOR_GRAPHIC_F_VISIBLE      (1u << 0)
#define VAPOR_GRAPHIC_F_REPLAY       (1u << 1) /* 帧失效时自动重放 placement */
#define VAPOR_GRAPHIC_F_TRANSPARENT  (1u << 2)
#define VAPOR_GRAPHIC_F_STREAM       (1u << 3) /* 使用 source 而非 data */

typedef struct vapor_graphic_placement {
    int32_t row, col;     /* 单元格锚点 */
    int32_t w, h;         /* 单元格跨度；0 = 按 px_* 或 intrinsic */
    int32_t px_w, px_h;   /* 像素尺寸；0 = 由 caps.cell_px_* 换算 */
    int32_t z;            /* 层序，受 caps.layers_max 约束 */
    uint32_t flags;       /* VAPOR_GRAPHIC_F_* */
} vapor_graphic_placement_t;

typedef struct vapor_graphic_desc {
    uint32_t struct_size;
    uint32_t abi_version;
    uint64_t id_hint;                  /* 0 = 引擎分配 */
    uint32_t format;                   /* VAPOR_GRAPHIC_FMT_* */
    const char* mime;                  /* 可选，仅诊断用 */
    const void* data;                  /* 借用指针，引擎 clone 时深拷贝 */
    size_t data_n;                     /* 二进制安全 */
    vapor_graphic_source_fn source;    /* 可选流式源，需 F_STREAM */
    vapor_graphic_placement_t place;
    void* user;
    vapor_destroy_fn_t destroy;
    const char* doc;
} vapor_graphic_desc_t;
#define VAPOR_GRAPHIC_DESC_SIZE_R4 (sizeof(vapor_graphic_desc_t))
```

`id` 是**引擎分配的 `uint64_t`**（`id_hint` 只是建议），保证插件卸载、组件重注册、`.or` 变体切换都不会撞号。`data` 深拷贝 + `shared_ptr<void>` 持有 `user`，卸载或 `graphic_delete` 时先给 backend 发 `graphic_delete(id)` 再释放，避免终端侧残留。

---

## 5. `vapor_abi_t` 的 R4 追加段（具体字段清单）

延续 R1→R3 的契约：`abi_version` 恒为 1，`VAPOR_ABI_REVISION = 4`，只在 `app_dispatch_key` 之后追加，不重排/不改签名。

```c
/* ---- 修订 / 能力位 ---- */
#define VAPOR_ABI_REVISION      4u
#define VAPOR_ABI_CAP_CAPS      (1u << 12) /* 能力快照入口（R4） */
#define VAPOR_ABI_CAP_CELL      (1u << 13) /* cell 网格 / 脏区 / 层（R4） */
#define VAPOR_ABI_CAP_SCROLL    (1u << 14) /* 显式滚动契约（R4） */
#define VAPOR_ABI_CAP_GRAPHIC   (1u << 15) /* 图形句柄旁路（R4） */
/* capabilities() 为 uint32_t，16 位用满；R5 若需更多位另开 caps64 入口 */

/* ---- 状态码：仅追加枚举值，不改已有数值 ---- */
    VAPOR_ERR_STALE_FRAME = 13,  /* 帧失效，需重放 graphic placement */
    VAPOR_ERR_CAP_LIMIT   = 14,  /* 超出 caps 声明上限（层/脏区/字节数） */
    VAPOR_ERR_LAYER       = 15,  /* 层序越界 */
    VAPOR_ERR_GRAPHIC     = 16,  /* 图形源/编码/删除失败 */

/* ---- R4 追加区（追加到 app_dispatch_key 之后） ---- */
    /* caps 组（4） */
    vapor_status_t (VAPOR_CALL *caps_report)(const vapor_caps_t* caps);
    vapor_status_t (VAPOR_CALL *caps_get)(vapor_caps_t* out);
    size_t         (VAPOR_CALL *caps_json)(char* buf, size_t cap);
    int32_t        (VAPOR_CALL *caps_installed)(void);

    /* cmd 指令总线组（3） */
    vapor_status_t (VAPOR_CALL *cmd_install)(const vapor_cmd_t* cmd);
    void           (VAPOR_CALL *cmd_clear)(void);
    int32_t        (VAPOR_CALL *cmd_installed)(void);

    /* cell 网格 / 层 / 脏区 / OSC8 句柄组（7） */
    vapor_status_t (VAPOR_CALL *frame_info)(uint64_t* seq, int32_t* w,
                                            int32_t* h, int32_t* layers);
    vapor_status_t (VAPOR_CALL *cell_at)(int32_t layer, int32_t row,
                                         int32_t col, vapor_cell_t* out);
    size_t         (VAPOR_CALL *dirty_rect_count)(void);
    vapor_status_t (VAPOR_CALL *dirty_rect_at)(size_t i, int32_t out[4]);
    vapor_status_t (VAPOR_CALL *frame_compose)(void);
    uint64_t       (VAPOR_CALL *link_register)(const char* url);
    vapor_status_t (VAPOR_CALL *link_release)(uint64_t link_id);

    /* 图形旁路组（8） */
    vapor_status_t (VAPOR_CALL *graphic_create)(const vapor_graphic_desc_t* d,
                                                vapor_graphic_t** out);
    vapor_status_t (VAPOR_CALL *graphic_place)(vapor_graphic_t* g,
                                               const vapor_graphic_placement_t* p);
    vapor_status_t (VAPOR_CALL *graphic_update)(vapor_graphic_t* g,
                                                const vapor_graphic_desc_t* d);
    vapor_status_t (VAPOR_CALL *graphic_delete)(vapor_graphic_t* g);
    size_t         (VAPOR_CALL *graphic_count)(void);
    uint64_t       (VAPOR_CALL *graphic_id_at)(size_t i);
    size_t         (VAPOR_CALL *graphic_info)(uint64_t id, char* buf, size_t cap);
    vapor_status_t (VAPOR_CALL *graphic_replay)(void);

    /* 显式滚动契约（4） */
    vapor_status_t (VAPOR_CALL *scroll_viewport)(int32_t top, int32_t lines);
    size_t         (VAPOR_CALL *scrollback_lines)(void);
    vapor_status_t (VAPOR_CALL *scroll_by)(int32_t lines, int32_t down);
    vapor_status_t (VAPOR_CALL *scroll_attach)(int32_t mode);
};

#define VAPOR_ABI_SIZE_R4  VAPOR_ABI_FIELD_END(scroll_attach)
```

**R4 追加 26 个函数指针**：caps 4 / cmd 3 / cell+link 7 / graphic 8 / scroll 4。
现有 `vapor_abi_t` 有 95 个字段（R1 49 / R2 16 / R3 30），R4 后为 **121 个字段**；
导出符号（`VAPOR_API` 声明）现有 96 个（含不在表内的 `vapor_abi_table`），R4 后为 **122 个**。
全部沿用 `VAPOR_API VAPOR_CALL` 与「签名与表字段一一对应」的既有规则，
`vapor_abi_table()` 返回的 `struct_size` 由 776 增至 `VAPOR_ABI_SIZE_R4`。

**兼容**：R1(408)/R2(536)/R3(776) 编译的插件检查 `abi->struct_size >= VAPOR_ABI_SIZE_Rn` 仍成立；`vapor_io_t`/`vapor_host_t`/`vapor_component_desc_t`/`vapor_fn_desc_t`/`vapor_attr_desc_t` 的 `sizeof` 一个都不变，`io_install`/`host_install` 的校验逻辑**零改动**。

---

## 6. 生命周期、所有权与错误契约

| 对象 | 返回/写出 | 参数 | 释放 |
|---|---|---|---|
| `caps_report` / `caps_get` | 值拷贝，引擎缓存 | `const vapor_caps_t*` 借用 | 无 destroy；`caps_report(NULL)` 清空为内建探测视图 |
| `cmd_install` | — | 表被 clone | `cmd_clear` 调 `destroy`，`shared_ptr<void>` 保活 `user` |
| `graphic_create` | 新 `vapor_graphic_t*` 归调用者 | `desc` 被深拷贝 | `graphic_delete` 先发 `cmd.graphic_delete(id)` 再释放；`destroy` 最后调 |
| `cell_at` / `dirty_rect_at` | 值写出 | 借用 | — |
| `graphic_info` | JSON 文本 needed | `id` 值 | — |
| `link_register` | `uint64_t` id | `url` 借用 | `link_release` |

统一规则沿用 R1-R3：C++ 异常不跨边界 → 状态码 + 线程局部 `last_error`；`buf=NULL`/`cap=0` 为合法的查询长度用法；字符串类返回「所需字节数含 NUL」，二进制类用 `status + needed`。

**新增的失败语义**：

- `VAPOR_ERR_CAP_LIMIT`：层序 > `layers_max`、脏区 > `dirty_rect_max`、`data_n` > `graphic_max_bytes` 时返回，不截断、不猜测。
- `VAPOR_ERR_STALE_FRAME`：`frame_info` 的 `seq` 与 `graphic_place` 记录的帧不一致时，`graphic_replay()` 按注册表顺序重发 placement；`VAPOR_GRAPHIC_F_REPLAY` 置位的图形在 `frame_compose` 时自动重放。
- `cmd.*` 回调失败：按 `VAPOR_CAPS_F_RAW_FALLBACK` 决定是否回落 `io.write`，否则写 `last_error` 并跳过该帧指令，不中断渲染。
- 图形源 `source` 失败返回 `VAPOR_ERR_GRAPHIC`，该帧跳过图形，其余网格照常绘制。

**插件联动**：`vapor_plugin_load` 在 init 前追加 `graphic_checkpoint()`（与现有 `component_checkpoint()` 并列）；init 失败 / `plugin_unload` 按区间**逐个 `graphic_delete`**（发 delete 指令），再回滚扩展与组件注册。这是对 R3「注销注册项」语义的必要补充——图形有终端侧副作用，不能只删表项。

---

## 7. 装配与一帧时序

```mermaid
sequenceDiagram
  participant H as 宿主
  participant ABI as vapor_abi_t (R4)
  participant E as 引擎（caps / 网格 / 图形注册表）
  participant CMD as vapor_cmd_t backend
  participant RAW as vapor_io_t (raw 逃生舱)

  H->>ABI: caps_report(&caps)   % 纯数据，无回调
  ABI->>E: clone + 合并内建探测
  H->>ABI: cmd_install(&cmd)
  H->>ABI: component_register / app_create_json（R3 不变）
  H->>ABI: graphic_create(&desc)
  ABI->>E: 分配 id · 深拷贝 data · 入注册表
  H->>ABI: graphic_place(g, &place)

  H->>ABI: app_render / app_frame_tick
  ABI->>E: do_render → 写 cell 网格 + layer + 脏区
  E->>E: frame_compose（按 caps 选编码目标）
  E->>CMD: begin_frame(seq,w,h)
  loop 每个脏区 cell
    E->>CMD: set_layer(z) / draw_cell(row,col,&cell)
  end
  E->>CMD: set_scroll_region(top,bottom) / scroll(lines,down)
  loop 待摆放图形（含 F_REPLAY 重放）
    E->>CMD: graphic_place(g) 或 graphic_delete(id)
  end
  E->>CMD: present()
  CMD-->>H: backend 自行编码 ANSI / Sixel / Kitty / GUI

  Note over E,RAW: cmd 回调返回 UNSUPPORTED 且 caps.F_RAW_FALLBACK
  E->>RAW: write(已拼好的字节串) → flush
  H->>ABI: app_free → graphic_delete → component_unregister → cmd_clear → io_clear
```

### 回落矩阵

| 条件 | 行为 |
|---|---|
| `caps_installed=0` | 用引擎内建探测填充默认 caps（等价现状：truecolor/256/basic/none + isatty） |
| `cmd_installed=0` | **完全走现状** `tty_out` 字节流路径，`vector<string>` 行级 diff 不变 |
| `cmd.*` 返回 `UNSUPPORTED` + `F_RAW_FALLBACK` | 该帧回落 `io.write`；仍无 IO 表则 `fwrite(stdout)` |
| `VAPOR_CAP_GRAPHIC_*` 未置位 | `graphic_*` 返回 `VAPOR_ERR_UNSUPPORTED`，组件里对它的调用渲染成 `<ExtError: ...>`，帧不中断 |
| `layers_max=0` | `set_layer` 不调用，全部 `z=0`；`VAPOR_ERR_LAYER` 只在该模式下显式传 z≠0 时返回 |
| `dirty_rect_max=0` | 全帧 `draw_cell`，等价 `paint_frame` 的 `full` 分支 |
| `HOST_OWNS_SCROLLBACK` | `scroll_viewport`/`scrollback_lines` 只读查询；引擎不建 ring buffer |
| `ENGINE_OWNS_SCROLLBACK` | 引擎持有 ring buffer + 视口，`scroll_attach` 绑定后端 scroll 指令 |

---

## 8. 落地顺序（对现有实现的迁移路径）

设计上刻意让每一步都能独立验证、且**不破坏 R1-R3 的 246 项断言**：

1. **纯增量**：加 `vapor_caps_t` + `caps_report/get/json/installed` + 4 个能力位 + 4 个状态码。零行为变化，`caps_get` 先返回内建探测视图。
2. **双路径并存**：加 `vapor_cmd_t` + `cmd_install/clear/installed`。`paint_frame` 在 `cmd_installed` 时走指令总线，否则原样 `tty_out`；`cmd_install`/`cmd_clear` 同步 `TTY::_frame_valid`（对齐现有 `io_install` 的做法）。
3. **模型下沉**：引擎内部把 `vector<string>` 降为合成器的**一种输出**。新增 cell 网格 + layer 列表 + `(row,col)` 脏区 diff；三条产行路径（VDOM / VaporRuntime / OrRuntime）改为写网格，`frame_compose` 按 caps 选编码目标。此时 `merge_window`/`paint_frame` 成为 raw 回落路径的实现，不再唯一。
4. **图形旁路**：图形注册表 + `graphic_*` 8 个入口 + `cmd.graphic_place/delete`，与 `frame_compose`/`graphic_replay` 联动；`vapor_component_desc_t` 保持 48 字节不变，示例里演示「组件 render 回调调 `graphic_place`」。
5. **滚动契约**：把悬空的 `scroll_shift` / `decstbm` 接进 `set_scroll_region` / `scroll`，`scroll_attach` 按 caps flags 决定引擎 ring buffer 还是宿主视口。
6. **OSC8 句柄化**：从 `sgr::hyperlink` 的行内字节迁到 `vapor_cell_t.link_id` + `link_register/link_release`；raw 回落路径仍输出 OSC8 字节，保证非 R4 宿主行为不变。
7. **文档与测试**：`docs/ARCHITECTURE.md` 第 9/10 节从「边界/设想」改为「已实现」，新增 `tests/test_r4_abi.c`，ctypes 侧补「Python backend 收到 `draw_cell` 指令」的实证。

---

## 9. 明确不做的事

- **不动 `vapor_io_t` / `vapor_host_t` / `vapor_component_desc_t` / `vapor_fn_desc_t` / `vapor_attr_desc_t` 的 `sizeof`**，不改 `io_install` / `host_install` 的校验表达式。
- **不给 `vapor_caps_t` 加函数指针、`user` 或 `destroy`**：它一旦变成回调表，就退化成第二个 `vapor_host_t`，前面 4 条错配全部回来。引擎不主动调宿主做能力探测（`caps_refresh` 这类回调不设），由宿主 `caps_report` 重报。
- **不在 `vapor_component_desc_t` 里加 `graphic` / `placement` 字段**，也不改 `render` 回调签名或 `out` 的 `Value` 类型。
- **不暴露 C++ 异常、STL 类型或 `shared_ptr` 语义**；`vapor_graphic_t` 与其他句柄同规则。
- **不做网络/RPC、并发渲染契约**：R4 仍建议单线程、无重入；`present` 是唯一同步点。
- **不把 `capabilities()` 改成 64 位**：它是 `uint32_t` 且 R1 插件已按此编译；16 位用满后另开 `caps64` 入口，不改签名。

---

## 附录：R4 新增符号速查

| 类别 | 名称 |
|---|---|
| 类型 | `vapor_caps_t`、`vapor_cmd_t`、`vapor_cell_t`、`vapor_graphic_t`(opaque)、`vapor_graphic_placement_t`、`vapor_graphic_desc_t` |
| 回调 | `vapor_graphic_source_fn` |
| 常量 | `VAPOR_CAPS_MAGIC`、`VAPOR_CAP_*`、`VAPOR_CAPS_F_*`、`VAPOR_CAPS_P_*`、`VAPOR_GRAPHIC_PROTO_*`、`VAPOR_CELL_*`、`VAPOR_GRAPHIC_FMT_*`、`VAPOR_GRAPHIC_F_*` |
| 尺寸宏 | `VAPOR_CAPS_SIZE_R4`、`VAPOR_CMD_SIZE_R4`、`VAPOR_GRAPHIC_DESC_SIZE_R4`、`VAPOR_ABI_SIZE_R4` |
| 能力位 | `CAP_CAPS(1<<12)` / `CAP_CELL(1<<13)` / `CAP_SCROLL(1<<14)` / `CAP_GRAPHIC(1<<15)` |
| 状态码 | `ERR_STALE_FRAME=13` / `ERR_CAP_LIMIT=14` / `ERR_LAYER=15` / `ERR_GRAPHIC=16` |
| 函数组 | caps 4 · cmd 3 · cell/link 7 · graphic 8 · scroll 4 = **R4 追加 26 个表字段 / 26 个导出符号**；函数表 95 → 121 字段，导出符号 96 → 122 |
| 内部实体 | `abi_handles.hpp` 追加 `struct vapor_graphic_s`；`app_ext.hpp` 追加 `graphic_checkpoint()` / `graphic_rollback()` |

### 实测尺寸（设计稿抄录后以 `gcc -std=c99 -Wall -Wextra` 编译通过）

```
caps=64  cmd=96  cell=32  graphic_desc=112  placement=32
abi R3=776  io=72  host=40  component_desc=48   （R4 不动这四个数）
```

`VAPOR_CELL_COLOR_PACK(VAPOR_CELL_COLOR_RGB, 0xff5f5f)` → `0x03ff5f5f`，
`VAPOR_CAPS_MAGIC` → `0x56504353`；64 位掩码高位（`1ull<<48`、`1ull<<52`）在 C99 下无溢出告警。
