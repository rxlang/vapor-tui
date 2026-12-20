#!/usr/bin/env bash
# @rxlang/vapor 原生包端到端测试
# 前置：本机已装好 xen（$XEN 指定路径，默认 ../x-lang/build/native/xen）
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
cd "$HERE"

XEN="${XEN:-../../x-lang/build/native/xen}"
X_HOME="${X_HOME:-/tmp/vapor_xhome_test}"
export X_HOME
rm -rf "$X_HOME"

echo "== 打包 =="
"$XEN" pack build . -o vapor-test.xe >/dev/null

echo "== 安装 =="
"$XEN" install vapor-test.xe >/dev/null

echo "== import + 调用所有导出函数 =="
OUT="$("$XEN" run test_import.x)"
echo "$OUT"

echo "== 断言 =="
assert() { printf '%s' "$OUT" | grep -qF "$1" || { echo "FAIL: 缺少 $1"; exit 1; }; }
assert "version=5.2.0"
assert "render=hello 7"
assert "eval=7"
assert "width=6"
assert "strip=red"
assert "tty_init=True"
assert "tty_cols=80"
assert "tty_rows=24"
assert "tty_pad=[hi   ]"
assert "tty_clip=[abc]"
assert "tty_ok"

# 精确布尔校验
CHK="$("$XEN" run /dev/stdin <<'EOF'
import vapor
e = chr(27)
assert vapor.vp_version() == "5.2.0"
assert vapor.vp_render("hello {{ n }}", "n", "7") == "hello 7"
assert vapor.vp_eval("1 + 2 * 3") == "7"
assert vapor.vp_width("中文ab") == 6
assert vapor.vp_strip(e + "[31mred" + e + "[0m") == "red"
# TTY 窄腰 + 双模块注册（原 vaportui 包已并入）
vapor.set_autosize(False)
assert vapor.init(80, 24) == True
assert vapor.cols() == 80
assert vapor.rows() == 24
assert vapor.pad("hi", 5) == "hi   "
assert vapor.clip("abcdef", 3) == "abc"
vapor.draw(["hello", "world"], "T", "F")
vapor.finish()
import vaportui
assert vaportui.cols() == 80
assert vaportui.pad("x", 3) == "x  "
print("ALL_ASSERT_OK")
EOF
)"
echo "$CHK" | grep -q "ALL_ASSERT_OK" || { echo "FAIL: 断言未通过"; exit 1; }

rm -f vapor-test.xe
echo "E2E OK"
