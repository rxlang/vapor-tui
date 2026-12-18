# R11 ABI 规范：C 组模型升级（结构化绘制面）

## 0. 本轮决策与红线裁决

用户明确授权：**没有旧东西要兼容，红线自己看着办**。据此选 ABCD 清单里的 **C1 + C2 + C3 + D3**，
C 组不再推迟。

**实际放宽了哪条红线**：R10 §8 硬决策表 D3「`write` 降级 raw passthrough，backend 拿结构化
绘制描述」——这条原来直接冲撞「`tty_out` 七调用点不动」，所以 C 组被推迟。R11 用**新表旁路**
解掉：装 `vapor_draw_t` 后，`compose` 走 `draw_cell`/`dirty_rect`/`layer_begin`/`compose` 回调，
**不发任何 ANSI 字节**；`draw_raw` 是唯一字节逃生舱，未装表时回落 R2 `io_write`。

**但没有破坏的那部分**（为交付质量，不是为兼容）：`vapor_io_t` 仍 72B，`tty_out` 调用点一个没删，
commit 五步顺序没动，所有既有描述符尺寸没动，旧字节路径仍是默认回落。也就是说红线是
**「加一条新出口」而非「改旧出口」**——既拿到了 C 组的结构化绘制面，又让 R1~R10 的 637 项
断言继续全过。`caps` 用满 32 位（0xFFFFFFFF），后续修订不能再加能力位。

| 组 | 项 | R11 |
|---|---|---|
| C | **C1 Cell 网格 + Layer + 脏区 + z-index 合成** | ✅ `src/r11_abi.cpp` 内部网格 |
| C | **C2 指令总线** | ✅ `vapor_draw_t` + `draw_compose` |
| C | **C3 图形句柄化** | ✅ `vapor_graphic_t` 注册表 + 帧 diff 联动；**真实 PNG/JPEG 解码仍不做** |
| D | **D3 能力探测可配** | ✅ `vapor_probe_config_t` 接 `run_probe` |
| A | A4 App 构造面补全 | ⏸ 收益低于 C 组，留后续 |
| D | D1/D2/D5 | ⏸ 按需增量 |

### 形状

| 项 | 值 |
|---|---|
| `VAPOR_ABI_REVISION` | **11** |
| `VAPOR_ABI_SIZE_R11` | **1600**（R10 1456 → +144，18 个函数指针） |
| `vapor_abi_capabilities()` | **0xFFFFFFFF**（32 位全 1，**用尽**） |
| 新能力位 | `CELL_GRID (1<<29)` / `DRAW_BUS (1<<30)` / `GRAPHIC_HANDLE (1<<31)` |
| 新描述符 | `vapor_draw_t` 64B、`vapor_graphic_t` 80B、`vapor_probe_config_t` 32B |

D3 复用 `DRAW_BUS` 位不新增（caps 已满）；`fill_r11()` 只在函数表末尾追加。

---

## 1. C1 Cell 网格 + Layer + 脏区 + Unicode 占位符 + z-index 合成器

内部模型（不暴露 C++ 类型，只通过 C ABI 与 JSON 视图访问）：

```cpp
struct Cell { uint32_t cp; int32_t width; int32_t fg,bg; uint32_t attrs; };
struct Rect { int32_t r0,c0,r1,c1; };
struct Layer { int32_t id,z,visible; map<(row,col),Cell> cells; vector<Rect> dirty; };
```

| API | 语义 |
|---|---|
| `vapor_draw_layer(z, visible, &id)` | 建层，`layer_begin` 回调；层按 **z 升序**合成 |
| `vapor_draw_cell(layer,row,col,cp,width,fg,bg,attrs)` | 写格；`width=2` 自动在右侧写 `width=0` 占位格 |
| `vapor_draw_dirty_rect(layer,r0,c0,r1,c1)` | 声明**列级**脏矩形，compose 只遍历矩形内 cell |
| `vapor_draw_frame(buf,cap)` | 返回结构化帧描述 JSON（诊断） |
| `app_json(a,"cell_grid")` | 同视图 |

这是 R5 混合 diff「逐行决策」第一次有**列级落点**：脏区不再是 `dirty_rows` 到行，而是
`(row,col)` 矩形。`cp` 是标量 codepoint 不是 UTF-8 字节串；宽字符的右半用 `width=0` 占位符
显式表示，合成时不会被当成独立字形。z-index 按升序回放，高 z 覆盖低 z。

`draw_frame` 描述格式：

```json
{"seq":N,"model":"cell_grid",
 "layers":[{"layer":id,"z":z,"visible":1,
            "dirty_rects":[{"r0":..,"c0":..,"r1":..,"c1":..}],
            "cells":[{"row":..,"col":..,"cp":..,"width":..,"fg":..,"bg":..,"attrs":..}]}],
 "graphics":[...],"removed":[...],"compose_calls":N}
```

---

## 2. C2 指令总线：backend 拿结构化描述而非拼好的字节

```c
typedef struct vapor_draw {
    uint32_t struct_size, abi_version;
    vapor_draw_cell_fn  draw_cell;    /* 每格 */
    vapor_draw_rect_fn  dirty_rect;   /* 每个脏矩形 */
    vapor_draw_layer_fn layer_begin;  /* 每层（按 z） */
    vapor_draw_compose_fn compose;   /* 整帧结构化描述 JSON */
    vapor_draw_raw_fn   raw;         /* 字节逃生舱 */
    void* user; vapor_destroy_fn_t destroy;
} vapor_draw_t;
```

`vapor_draw_compose()` 的派发顺序：按 z 升序遍历层 → 每层 `layer_begin` → 该层 `dirty_rect` →
该层脏区内 `draw_cell` → 最后 `compose(desc_json)`。**全程零 ANSI 字节**，实测装了 io 后端后
`IO.n == 0`、无 `CSI ?2026 h`。回调全部主线程、取表快照再解锁，可重入任意 `vapor_*`。

`vapor_draw_raw(bytes)` 是唯一字节口：装表时交 `raw` 回调，未装表回落 `hostabi::io_write`。
这就是「`write` 降级为 raw passthrough 逃生舱」的确切含义——多个 backend 各自编码
ANSI / Sixel / Kitty / GUI 现在成立，不必反解字节串。

**解耦边界**：`draw_compose` 不触发 R4 的 commit 五步；结构化面与旧字节路径是两条显式装配线，
宿主自己选。这也是「忽略红线」与「不破坏已有能力」的折中点。

---

## 3. C3 图形句柄化（轻量版）

```c
typedef struct vapor_graphic {
    uint32_t struct_size, abi_version;
    uint64_t id; int32_t row,col,w,h,z;
    const char* source; int32_t source_kind, format; uint64_t epoch;
    void* user; vapor_destroy_fn_t delete_cb;
} vapor_graphic_t;
```

`graphic_create` / `destroy` / `query` / `list` / `count`，注册表深拷贝 `source`（不借调用方指针），
`delete_cb` 在替换与销毁时触发。`query` 固定写完整描述符并自填 `struct_size`/`abi_version`
（延续 R7 教训）。

**帧 diff 联动**：`destroy` 把 id 放进本帧 `removed` 集合，`compose` 描述里输出
`"removed":[id]`，compose 后清空；存活句柄以 `"graphics"` 数组带 id/placement/z/epoch 一起出。
这就是 intent 已有的 id/epoch 语义升格成带生命周期的句柄对象。

**诚实边界**：真实 PNG/JPEG 解码与像素重采样**没做**——需要接单文件图像库，属于数据面依赖
而非 ABI 追加。当前编码器仍只构造确定性出口字节形状，图形句柄只管生命周期与帧 diff。

---

## 4. D3 能力探测可配

`vapor_probe_config_t { queries, xtversion_whitelist, timeout_ms, flags }`，`\n` 分隔。
接进 `graphic.cpp::run_probe`：

- `queries` 非空 → 替换内置 `kitty a=q → XTVERSION → XTSMGRAPHICS → CSI 16 t → DA1` 批次；
  实测装配置后 `caps_detect` 只发自定义 `\033[>0q` / `\033[c`，不再发 `\033_G a=q`。
- `xtversion_whitelist` 非空 → 替换 XTVERSION 的 backend 判定；未装配置时用内置
  `{kitty,iterm}` 白名单，**保证 R4 默认探测路径零变化**。绝不读 `TERM_PROGRAM` 的硬规则不变。
- `timeout_ms` 折算 `io_read_key` 等待（上限 0.4s）；tmux 下不发查询的保守降级不变。

`probe_config_view` 暴露解析后的 queries / whitelist / timeout_ms / flags。

---

## 5. 红线现状（R11 起）

| 原红线 | 状态 |
|---|---|
| 不并行 diff / 写 pty / commit，cost 不当优先级 | ✅ 保留 |
| 工作线程不碰 State/App/TTY/`io.write`，只读重入 | ✅ 保留 |
| 不用阻塞式等待换完整性，只等 deadline，epoch 取消 | ✅ 保留 |
| `dirty_rows` 只到行、不做 Cell 网格 | ❌ **有意放宽**：C1 引入 `(row,col)` 脏矩形 |
| `tty_out` 七调用点不动、commit 五步不动 | ✅ 保留（但新增结构化旁路，不再唯一出口） |
| `write` 必须拿拼好的字节串 | ❌ **有意放宽**：C2 降级 raw passthrough 逃生舱 |
| `vapor_io_t` 72B、既有描述符尺寸 | ✅ 保留（未删未改，仅新表） |
| `caps` 剩余位数当版本号用 | ⚠️ **用尽 32 位**，后续修订必须换机制（如 `abi_revision` + 能力查询函数） |

---

## 6. 验证

```bash
make test            # 637 项旧断言 + 64 项 R11 断言 = 701
make test_ctypes     # 212 项旧 + 30 项 R11 = 242
```

`tests/test_r11_abi.c` 覆盖：caps 用满 32 位、R1~R10 插件视角有效、所有既有描述符尺寸不变、
z-index 升序合成、`width=0` Unicode 占位符、cp 标量、列级脏矩形、compose 零 ANSI 字节、
raw 逃生舱与未装表回落、图形句柄 create/query/destroy/`removed` 联动、
自定义查询序列与白名单、帧文本零污染、清理顺序。

---

## 7. 后续（R12+）

- **caps 已满**：加新能力位必须换机制（建议 `abi_revision` 查询 + 能力名字符串，别再扩 uint32）。
- **C3 真实解码**：接单文件图像库（stb_image 类）做 PNG/JPEG 解码与像素重采样，把
  `source_kind=1` 的内存载荷变成真实像素，再喂 `draw_cell` 的 `cp`/`attrs`。
- **OSC8 超链接升格**为带 id/placement 的对象（与图形句柄同款）。
- **A4 App 构造面补全**、**D1 .or 互通收尾**、**D2 表达式语法扩展组**、**D5 插件元数据**。
- 把 R4 commit 五步整体迁到结构化面（现在仍是双轨，宿主显式选）。
