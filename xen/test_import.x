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
