# @rxlang/vapor

**Vapor TUI** —— Python [Vapor](https://github.com/Textualize/vapor) 5.2.0 的完整 C++17 等价实现，一个高性能终端 UI 引擎，并作为 x-lang 的 ABI 2 原生扩展发布。

## 特性

- 完整 C++17 等价实现（约 1.8 万行），对齐 Python Vapor 5.2.0
- 纯 C ABI `libvapor.so`（199 个符号）+ R1–R14 扩展 ABI，800+ 项测试
- 模板渲染、响应式状态、SGR 样式、宽字符（CJK）显示宽度、Markdown/MDX 等能力
- 作为 x-lang 原生包，通过 ABI 2 一键导出，脚本里直接 `import vapor` 调用
- 六平台预编译：glibc（x86_64 / i686 / aarch64 / armv7）+ bionic（aarch64 / armv7，Termux / Android）

## 在 x-lang 中使用

```x
import vapor

print(vapor.vp_version())            # 5.2.0
print(vapor.vp_render("hi {{ n }}", "n", "7"))
print(vapor.vp_eval("1 + 2 * 3"))    # 7
print(vapor.vp_width("中文ab"))      # 6
```

安装：

```sh
xen install @rxlang/vapor
```

导出的函数（ABI 2）：`vp_version` / `vp_render` / `vp_eval` / `vp_width` / `vp_strip` 等。

## 源码与协议

- 源码：<https://github.com/rxlang/vapor-tui>
- 许可：MIT（第三方组件声明见仓库 `THIRD_PARTY_NOTICES.md`）
- 完整技术文档见仓库 `docs/README_FULL.md`
