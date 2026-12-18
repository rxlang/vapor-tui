# R6 ABI 规范：组件注意力机制

R6 把「焦点注意力 / 视口注意力 / 计算注意力 / 能力注意力」四路**散落的现成件**收编成一份**统一的权重 / 预算面**，由 effect 依赖 + 视口可见区间 + 焦点 + 脏行号算出本帧哪些组件**重算、哪些重绘、哪些图形 place、哪些 defer**。

**不是新模型**：不建 scene graph、不建 Cell 网格、不引入新的渲染路径。R1~R5 的函数表、`vapor_io_t`、`tty_out` 七个调用点、`merge_window`、R4 commit 五步、R3 组件 ABI 返回值形状全部原样保留。

R1 `docs/EXPR_ABI.md`，R2 `docs/HOST_ABI.md`，R3 `docs/APP_ABI.md`，R4 `docs/GRAPHIC_ABI.md`，R5 `docs/ATTR_ABI.md`，整体拓扑 `docs/ARCHITECTURE.md`。

---

## 0. 四路现成件与「缺的那一刀」

| 注意力 | 现成件 | 缺的那一刀（R6 补上） |
|---|---|---|
| 焦点 | `on_key` / `dispatch_key` / `key_handlers`、`HitRegion` / `region()` / `hit()` / `mouse_handlers` | **没有「当前 focus owner」这个可读状态**，导致所有组件 effect 平权 → `attention_focus()` 可读 + `note_focus` 由 `hit()` 自动写 |
| 视口 | `disp_width` / `clip` / `pad`、`size`、`check_resize` / `watch_resize`、`CSI {i};1H` | `patch_spans` 已返回变化行号，但**没和「屏幕可见行区间」求交** → `dirty_in_viewport()` 求交 + `stats.dirty_in_view` |
| 计算 | `install_render_effect`、effect 队列、`expr::deps`、`frame_tick(now)`、`ticks` / `frame_hooks` / `io.now` | **没有帧预算与优先级，一帧内全量 exec_ops** → `budget_ops` / `budget_us` + 权重排序 + `recompute_allowed` / `effect_order` |
| 能力 | `vapor_caps_t.probe_epoch`、`max_bitmap_bytes`、探测短超时、halfblock 回落 | **昂贵操作（探测/编码/传图）没绑定「被注意的组件」** → `probe_bind` / `capability_cost` + `place_allowed` / `probe_allowed` |

**统一裁决**：

```
weight = focus_boost·focus
       + visible_boost·(row 区间 ∩ 可见区间)
       + dirty_boost·(脏行 ∩ 可见区间 ∩ row 区间)
       + dep_boost·(expr_deps / watch deps ∩ 本帧变更名)
       + carried(def 累积)
cost   = 1 + capability_cost·has_graphic
```
按 weight 降序，逐个在 `budget_ops` / `budget_bytes` / `budget_us` 内给 decision：

| decision | 条件 |
|---|---|
| `GRAPHIC_PLACE` | 有图形 intent 且 `probe_bind` 放行，且 focus / dirty / deps 命中 |
| `RECOMPUTE` | dirty 或 deps 命中 |
| `REDRAW` | 仅视口可见、有权重、无变化 |
| `DEFER` | 超预算，或有权重但不可见/无脏（carry 累积到下一帧防饿死） |
| `SKIP` | weight = 0 |

---

## 1. R6 追加段的确切形状

| 项 | 值 |
|---|---|
| `VAPOR_ABI_VERSION` | **仍为 1** |
| `VAPOR_ABI_REVISION` | **6**（仅信息位） |
| `vapor_abi_t.struct_size` | `VAPOR_ABI_SIZE_R6` = **1120**（R5_HYBRID 1000 → +120） |
| 新增能力位 | `ATTENTION (1<<18)` |
| `vapor_abi_capabilities()` | **524287**（0x7FFFF，19 位全 1） |
| `vapor_io_t` | **仍 72B，未改** |
| `tty_out` 既有调用点 | **7 个一个都不动**；R4 commit / R5 独立 diff 出口仍原样 |

**纯追加**：R6 的 13 个函数指针追加在 `hybrid_diff` 之后，`VAPOR_ABI_SIZE_R5` / `_R5_HYBRID` 宏值不变。老插件按各自修订尺寸判断，照跑。

**三张新描述符**（都以 `struct_size + abi_version` 打头）：

| 类型 | 大小 | 内容 |
|---|---|---|
| `vapor_attention_t` | 80B | `budget_ops` / `budget_bytes` / `budget_us`、`visible_top` / `visible_h`、四路 boost、`capability_cost` / `defer_carry` / `probe_bind` / `epoch` |
| `vapor_attention_item_t` | 160B | `key` / `weight` / `decision` / `focus` / `in_viewport` / `dirty` / `deps_hit` / `cost` / `carried` / `row,h` / `has_graphic` / `epoch` / `reason` |
| `vapor_attention_stats_t` | 112B | `candidates` / 五类 decision 计数 / `visible_rows` / `dirty_rows` / **`dirty_in_view`** / `bytes_used` / `us_used` / `ops_used` / `epoch` / `focus_owner` |

`attention_stats` 固定写完整 `vapor_attention_stats_t`（不要求调用方预先初始化 `struct_size`），实现侧填好 `struct_size` / `abi_version`。

### R6 函数组（13 个）

| 组 | 函数 |
|---|---|
| 安装 | `attention_install` / `attention_clear` / `attention_installed` |
| 焦点 | `attention_focus`（**可读状态**）/ `attention_focus_set` |
| 视口 | `attention_viewport` / `attention_viewport_set` |
| 计算 | `attention_watch(key, deps_csv, row, h)` / `attention_dirty_rows(rows,n)` / `attention_frame` |
| 诊断 | `attention_decisions` / `attention_stats` |
| 组件 ctx | `ctx_attention_weight` / `ctx_attention_decision` / `ctx_attention_focus`（组件只读，不自己发查询） |

沿用 R1 以来全部规则：返回句柄归调用者、参数一律借用、字符串类返回 needed（含 NUL）、状态码 + 线程局部 `last_error`、C++ 异常不跨边界。

**`vapor_component_desc_t` 不改**（R4 已追加 `graphic_render`，R6 只用 ctx 访问器）；组件 ABI 的「返回字符串 / 字符串列表」形状保持不变。

---

## 2. 四路信号的接线点（只改这些）

| 信号 | 接线点 | 做了什么 |
|---|---|---|
| 焦点 | `App::hit()` | 命中 `HitRegion` 时 `attention::note_focus(key)` 写全局可读 focus owner |
| 焦点 | `App::dispatch_key()` | `note_key(name)`：键盘事件名作为焦点线索（不覆盖已有 region 焦点）+ 记为 deps 变更 |
| 视口 | `App::do_render()` | 由 `prev`/`text` 零副作用算出变化行号（**与 `vapor_patch_spans()` 同义**），`note_dirty_rows` 注入；`settle` 里与 `[top, top+h)` 求交 |
| 计算 | `App::set()` / `dispatch_key()` | `note_change(name)` → `g_changed`，与 `attention_watch` 的 deps 求交 |
| 计算 | `App::frame_tick()` | `effect_order` 按权重排序 `owned_effects`，`recompute_allowed` 跳过 DEFER 项（**effect 不再平权**） |
| 能力 | `graphic::commit_frame()` | place 循环里 `place_allowed(tag)` 过滤，被 defer 的 `replay_placement(id)` **保留 id 下帧重放**，不删注册表 |
| 能力 | `graphic::run_probe()` | `probe_allowed()`：无被注意组件时跳过昂贵探测 |
| 排查 | `app_json` 三视图 | 扩 `attention` 列（`stats_json` 含 decisions），**不进帧文本** |

> **为什么不在帧起点直接调 `vapor_patch_spans()`**：它内部会调 `VaporRuntime::render()`，清 `events` 且 `++renders_`，会污染渲染统计。
> 因此 `do_render` 注入等价行号（零副作用），`vapor_patch_spans()` 保留为 `settle` 未注入时的现成件兜底。

### 候选集（收编而非另立模型）

`gather()` 汇总五个现成来源的并集：`attention_watch` 登记 → `App::regions`（HitRegion，自带 row/h）→ `graphic::intents_json` 的 tag（有图形 intent）→ `attr::spans_json` 的 tag（R5 属性）→ `components()` 注册表（默认 1/1）。未登记的 tag 不被拦截。

---

## 3. 帧预算与优先级

`vapor_attention_t` 未填 boost 时给保守默认（`focus=40 / visible=10 / dirty=25 / dep=15`，`capability_cost=20`），装了就能用。

- `budget_ops`：一帧内允许 `RECOMPUTE` + `GRAPHIC_PLACE` 的组件数（0 = 不限）
- `budget_bytes`：place / 编码字节预算（0 = 不限），按 `cost×8` 估算
- `budget_us`：`io.now` 单调时钟的帧预算（0 = 不限），结算中多次采样
- `defer_carry`：DEFER 的权重按该值累积到下一帧，避免低权重组件被焦点组件永久饿死
- `probe_bind`：昂贵探测/编码只绑「被注意」的组件（focus / viewport / dirty / deps 至少命中一项）

`attention_frame(render_seq, buf, cap)` 显式跑一次结算并返回 `stats_json`（`App::do_render` 已隐式调用，此处供宿主/自定义 backend 用）。

### 实证（`examples/attention_host.c`）

```
focus='panel'  visible=[5,11)  dirty={2,3,5,7,9,20}
→ dirty=6, in_view=3 （求交结果 5/7/9）
→ panel: focus(40)+viewport(10)+dirty(25)=75，权重最高
→ budget_ops=2 ⇒ 其余组件 DEFER，carry 累积，下帧权重抬升
```

R4 `<Image>` 在 attention 装了之后仍按 halfblock 出帧；`debug_trace` 才显示 `attention` 列，帧文本里没有注意力字节。

---

## 4. 清理挂钩（与 R4/R5 同构）

`app_free` → `component_unregister`（`rollback_tag` 淘汰 watch/carry）→ `plugin_unload`（`rollback_owner` 按插件 id 区间回滚 watch）→ `host_clear` → `io_clear`（`dispose_all`）。
`attention_clear()` 只关注意力面并重置 focus owner / viewport / watch / carry / decisions；`io_clear` 的 `dispose_all` 再兜底清一次。

---

## 5. 验证

```bash
make test            # 392 项旧断言 + R6 断言（tests/test_attention_abi.c）
make test_ctypes     # 93 项旧 + R6 跨语言实证
build/attention_host     # 纯 C 宿主：四路信号 → 统一预算裁决 → defer carry → 清理
```

`tests/test_attention_abi.c` 覆盖：修订契约 / 老插件视图 / focus owner 可读 / viewport 求交 / deps 命中 / 预算截断 / DEFER+carry / `probe_bind` 下 R4 帧文本不变 / `ctx_attention_*` 三个访问器 / 排查视图扩列 / 清理挂钩。

---

## 6. 已知边界

1. **默认关闭**：`attention_installed()==0` 时四路拦截全部返回 `true`，旧路径零变化。
2. `attention_frame` 是显式结算（`app=nullptr`），候选仍来自 `components()` 注册表；`App::do_render` 的隐式结算才有 `regions` 与 `patch_spans` 兜底。
3. 权重/预算是**字节与 ops 的启发式估算**，不解终端状态、不做真实耗时剖析；`budget_us` 用 `io.now`，未装 io 后端时回落宿主时钟。
4. `effect_order` 的 effect key 目前是 `effect:i` 序号，未从 `install_render_effect` 的 name 反查组件归属；`ctx_*` 访问器才是组件侧的精确权重来源。
5. `probe_bind` 只拦 `run_probe` 与 commit 的 place，不拦 `caps_install` 显式宿主安装（宿主主动装能力不受注意力裁决）。
6. 候选里来自 `components()` 的内置组件没有行区间信息，默认 `row=1,h=1`；只有登记了 `attention_watch` 或 `HitRegion` 的组件才参与精确的视口求交。
7. `defer_carry` 累积无上限衰减，极端长期聚焦单组件时其余候选权重会持续增长直至抢占预算——这是防饿死的预期行为，不是泄漏。
8. 与 R4/R5 一样，图形能力装了之后 commit 接管本帧行/列/混合 diff，宿主应走 `app_render`/`frame_commit` 循环，不再叠加 `app_mount` 整帧文本输出。

**R7 才启动**：从 effect name 反查组件归属做精确 effect 排序、真实耗时剖析替代字节启发式、注意力结果直接驱动 `frame_tick` 的 `auto_refresh` 调度。R6 明确不做 Cell 网格、Unicode 占位符、z-index 合成器、真实图像解码。
