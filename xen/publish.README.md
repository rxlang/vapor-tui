# @rxlang/vapor

**Vapor TUI** —— Python [Vapor](https://github.com/Textualize/vapor) 5.2.0 的完整 C++17 等价实现，一个高性能终端 UI 引擎，并作为 x-lang 的 ABI 2 原生扩展发布。

## 安装

从 registry 安装（按当前平台自动选择对应的单平台小包，下载量比全平台包小 80% 以上）：

```sh
xen add @rxlang/vapor
```

> 说明：`xen add` 从 registry 下载并安装包；`xen install <file.xe>` 用于安装本地 `.xe` 文件，两者用途不同。

## 在 x-lang 中使用

```x
import vapor

print(vapor.vp_version())            # 5.2.0
print(vapor.vp_render("hi {{ n }}", "n", "7"))
print(vapor.vp_eval("1 + 2 * 3"))     # 7
print(vapor.vp_width("中文ab"))       # 6

# TTY 窄腰：终端生命周期 / 差分刷帧 / 键鼠 / resize
vapor.set_autosize(false)
vapor.init(80, 24)
vapor.draw(["hello", "world"], "Title", "Footer")
key = vapor.getkey(0.1)
vapor.finish()
```

## 特性

- 完整 C++17 等价实现（约 1.8 万行），对齐 Python Vapor 5.2.0
- 纯 C ABI `libvapor.so`（269 个符号）+ R1–R14 扩展 ABI，892 项测试
- 模板渲染、响应式状态、SGR 样式、宽字符（CJK）显示宽度、Markdown/MDX 等能力
- 鼠标协议穿透修复：开启 SGR 1006 追踪后保持 stdin 持久 non-ECHO，协议字节不再回显成可见文本
- 六平台预编译：glibc（x86_64 / i686 / aarch64 / armv7）+ bionic（aarch64 / armv7，Termux / Android）

## 导出的函数（ABI 2，共 19 个）

| 模块 | 函数 |
|---|---|
| `vapor` 引擎层 | `vp_version` `vp_tui_version` `vp_render` `vp_eval` `vp_strip` `vp_width` `vp_md` `vp_paint` |
| 生命周期 / 渲染 / 键鼠 | `init` `finish` `set_autosize` `mouse` `cols` `rows` `draw` `pad` `clip` `beep` `getkey` |

- `draw(list, title, footer)` 直接接收 x 列表，走 ABI 2 容器直达。
- TTY 窄腰 11 个函数同时注册到 `vapor` 和 `vaportui` 两个模块——原配套
  `vaportui` 包的脚本（如 `vaportui.init()`）零改动可用。

## 源码与协议

- 源码：<https://github.com/rxlang/vapor-tui>
- 许可：MIT（第三方组件声明见仓库 `THIRD_PARTY_NOTICES.md`）
- 完整技术文档见仓库 `docs/README_FULL.md`，鼠标修复见 `docs/MOUSE_INPUT.md`
