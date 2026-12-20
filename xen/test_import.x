# @rxlang/vapor 原生包端到端测试：ABI2 一键导出的普通 C++ 函数
import vapor

esc = chr(27)

print("version=" + vapor.vp_version())
print("tui=" + vapor.vp_tui_version())
print("render=" + vapor.vp_render("hello {{ n }}", "n", "7"))
print("eval=" + vapor.vp_eval("1 + 2 * 3"))
print("width=" + str(vapor.vp_width("中文ab")))
print("strip=" + vapor.vp_strip(esc + "[31mred" + esc + "[0m"))
print("paint_len=" + str(len(vapor.vp_paint("hi", "bold"))))
print("md=" + vapor.vp_md("# Title", 40))

# TTY 窄腰（原 vaportui 包，已并入官方包）
vapor.set_autosize(false)
print("tty_init=" + str(vapor.init(80, 24)))
print("tty_cols=" + str(vapor.cols()))
print("tty_rows=" + str(vapor.rows()))
print("tty_pad=[" + vapor.pad("hi", 5) + "]")
print("tty_clip=[" + vapor.clip("abcdef", 3) + "]")
vapor.mouse(false)
vapor.beep()
# draw(list) ABI2 容器传参
vapor.draw(["hello", "world"], "T", "F")
vapor.finish()
print("tty_ok")
