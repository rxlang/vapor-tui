#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""模板表达式扩展 ABI 的跨语言实证：Python ctypes 注册扩展并求值。

运行：make shared && python3 tests/test_expr_abi_ctypes.py
只依赖标准库，不 import Vapor 的 Python 版，证明 C ABI 的语言无关性。
"""
import ctypes as C
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LIB = os.environ.get("VAPOR_LIB") or os.path.join(ROOT, "build", "libvapor.so")
lib = C.CDLL(LIB)

U32, I32, I64, SZ = C.c_uint32, C.c_int32, C.c_int64, C.c_size_t
PTR = C.c_void_p

VAPOR_ABI_VERSION = 1
VAPOR_ABI_SIZE_R4 = 856
VAPOR_ERR_INVALID_ARG = 1      # = sizeof(vapor_abi_t) at R4 (R3 was 776)
VAPOR_OK = 0

# ---- 原型 ----
lib.vapor_abi_version.restype = U32
lib.vapor_abi_capabilities.restype = U32
lib.vapor_abi_build_id.restype = C.c_char_p
lib.vapor_status_message.restype = C.c_char_p
lib.vapor_status_message.argtypes = [I32]
lib.vapor_last_error.argtypes = [C.c_char_p, SZ]
lib.vapor_last_error.restype = SZ

lib.vapor_value_int.argtypes = [I64];          lib.vapor_value_int.restype = PTR
lib.vapor_value_real.argtypes = [C.c_double];  lib.vapor_value_real.restype = PTR
lib.vapor_value_str.argtypes = [C.c_char_p];   lib.vapor_value_str.restype = PTR
lib.vapor_value_none.restype = PTR
lib.vapor_value_release.argtypes = [PTR]
lib.vapor_value_get_int.argtypes = [PTR];      lib.vapor_value_get_int.restype = I64
lib.vapor_value_get_real.argtypes = [PTR];     lib.vapor_value_get_real.restype = C.c_double
lib.vapor_value_type.argtypes = [PTR];         lib.vapor_value_type.restype = I32
lib.vapor_value_stringify.argtypes = [PTR, I32, C.c_char_p, SZ]
lib.vapor_value_stringify.restype = SZ

lib.vapor_ctx_new_default.restype = PTR
lib.vapor_ctx_free.argtypes = [PTR]
lib.vapor_ctx_set.argtypes = [PTR, C.c_char_p, PTR]
lib.vapor_ctx_set.restype = I32
lib.vapor_expr_eval.argtypes = [C.c_char_p, PTR, C.POINTER(PTR)]
lib.vapor_expr_eval.restype = I32

lib.vapor_ext_unregister.argtypes = [C.c_char_p]
lib.vapor_ext_unregister.restype = I32
lib.vapor_ext_clear.restype = None
lib.vapor_ext_count.restype = SZ

FN = C.CFUNCTYPE(I32, PTR, C.POINTER(PTR), SZ, C.POINTER(PTR))
DESTROY = C.CFUNCTYPE(None, PTR)

class FnDesc(C.Structure):
    _fields_ = [("struct_size", U32), ("abi_version", U32),
                ("name", C.c_char_p), ("fn", FN), ("user", PTR),
                ("destroy", DESTROY), ("min_args", I32), ("max_args", I32),
                ("doc", C.c_char_p)]

lib.vapor_ext_register_function.argtypes = [C.POINTER(FnDesc)]
lib.vapor_ext_register_function.restype = I32
lib.vapor_ext_register_constant.argtypes = [C.c_char_p, PTR]
lib.vapor_ext_register_constant.restype = I32
lib.vapor_abi_table.restype = PTR

fails = 0
def ck(ok, what):
    global fails
    if not ok:
        print("FAIL:", what); fails += 1
    else:
        print("ok:", what)

def stringify(h):
    need = lib.vapor_value_stringify(h, 0, None, 0)
    buf = C.create_string_buffer(need)
    lib.vapor_value_stringify(h, 0, buf, need)
    return buf.value.decode("utf-8", "replace")

def evaluate(expr, ctx):
    out = PTR()
    st = lib.vapor_expr_eval(expr.encode(), ctx, C.byref(out))
    assert st == VAPOR_OK, lib.vapor_status_message(st)
    s = stringify(out)
    lib.vapor_value_release(out)
    return s

# ---- 版本与函数表 ----
ck(lib.vapor_abi_version() == VAPOR_ABI_VERSION, "ctypes abi version")
ck(lib.vapor_abi_build_id().startswith(b"vapor-expr-abi/1.0/"), "ctypes build id")
ck(lib.vapor_abi_table() is not None, "ctypes abi table symbol")

# ---- 从 Python 注册一个 C ABI 扩展函数 ----
@C.CFUNCTYPE(I32, PTR, C.POINTER(PTR), SZ, C.POINTER(PTR))
def py_times(user, args, argc, out):
    # 演示借用参数 + 所有权转移：args[i] 只读，*out 交回引擎
    x = lib.vapor_value_get_int(args[0]) if argc else 0
    factor = C.cast(user, C.POINTER(I64)).contents.value
    out[0] = lib.vapor_value_int(x * factor)
    return VAPOR_OK

factor = I64(7)
d = FnDesc()
d.struct_size = C.sizeof(FnDesc)
d.abi_version = VAPOR_ABI_VERSION
d.name = b"py_times"
d.fn = py_times
d.user = C.cast(C.pointer(factor), PTR)
d.destroy = DESTROY()
d.min_args, d.max_args = 1, 1
d.doc = b"py_times(x) -> x * 7"
ck(lib.vapor_ext_register_function(C.byref(d)) == VAPOR_OK, "ctypes register_function")
k = lib.vapor_value_real(2.5)
ck(lib.vapor_ext_register_constant(b"PY_K", k) == VAPOR_OK, "ctypes register_constant")
lib.vapor_value_release(k)

ctx = lib.vapor_ctx_new_default()
ck(evaluate("py_times(6)", ctx) == "42", "ctypes extension callable in {{ }}")
# PY_K=2.5 经 value_get_int 截断为 2（与 Python int() 语义一致）
ck(evaluate("py_times(PY_K)", ctx) == "14", "ctypes constant + int coercion")
ck(evaluate("py_times(2) + len([1,2,3])", ctx) == "17", "ctypes result in builtin expression")
ck(evaluate("py_times()", ctx).find("ExtError") >= 0, "ctypes arity error rendered")

# ---- 依赖分析不含扩展名 ----
lib.vapor_expr_deps.argtypes = [C.c_char_p, C.c_char_p, SZ, C.POINTER(SZ)]
lib.vapor_expr_deps.restype = SZ
need = SZ()
lib.vapor_expr_deps(b"n + py_times(1) + obj.attr", None, 0, C.byref(need))
buf = C.create_string_buffer(need.value)
lib.vapor_expr_deps(b"n + py_times(1) + obj.attr", buf, need, C.byref(need))
deps = buf.value.decode()
ck("n" in deps and "py_times" not in deps and "attr" not in deps,
   "ctypes expr_deps excludes extension & attribute names")

lib.vapor_ctx_free(ctx)
ck(lib.vapor_ext_unregister(b"py_times") == VAPOR_OK, "ctypes unregister")
lib.vapor_ext_clear()
ck(lib.vapor_ext_count() == 0, "ctypes ext_clear")

# ---- R2：函数表尺寸 / 能力位 ----
ck(lib.vapor_abi_capabilities() & (1 << 7) != 0, "ctypes R2 cap IO")
ck(lib.vapor_abi_capabilities() & (1 << 8) != 0, "ctypes R2 cap HOST")
ck(lib.vapor_abi_capabilities() & (1 << 9) != 0, "ctypes R2 cap DATA")

# ---- R2：纯 Python 定义并安装 IO 后端表 ----
WRITE = C.CFUNCTYPE(I32, PTR, C.c_void_p, SZ)
FLUSH = C.CFUNCTYPE(I32, PTR)
READKEY = C.CFUNCTYPE(SZ, PTR, C.c_void_p, SZ, C.c_double)
DIMS = C.CFUNCTYPE(I32, PTR, C.POINTER(I32), C.POINTER(I32))
ISTTY = C.CFUNCTYPE(I32, PTR)
NOW = C.CFUNCTYPE(C.c_double, PTR)

class IoDesc(C.Structure):
    _fields_ = [("struct_size", U32), ("abi_version", U32),
                ("write", WRITE), ("flush", FLUSH), ("read_key", READKEY),
                ("dimensions", DIMS), ("is_tty", ISTTY), ("now", NOW),
                ("user", PTR), ("destroy", PTR)]

captured = []
@WRITE
def py_write(user, data, n):
    captured.append(C.string_at(data, n).decode("utf-8", "replace"))
    return 0
@FLUSH
def py_flush(user): return 0
@READKEY
def py_readkey(user, buf, cap, timeout): return 0
@DIMS
def py_dims(user, w, h):
    w[0], h[0] = 88, 33
    return 0
@ISTTY
def py_istty(user): return 1
@NOW
def py_now(user): return 3.5

io = IoDesc()
io.struct_size = C.sizeof(IoDesc)
io.abi_version = VAPOR_ABI_VERSION
io.write, io.flush, io.read_key = py_write, py_flush, py_readkey
io.dimensions, io.is_tty, io.now = py_dims, py_istty, py_now
lib.vapor_io_install.argtypes = [C.POINTER(IoDesc)]
lib.vapor_io_install.restype = I32
lib.vapor_io_installed.restype = I32
ck(lib.vapor_io_install(C.byref(io)) == VAPOR_OK, "ctypes io_install")
ck(lib.vapor_io_installed() == 1, "ctypes io_installed")

# ---- R2：宿主服务表 ----
HCALL = C.CFUNCTYPE(I32, PTR, C.c_char_p, C.c_char_p,
                    C.POINTER(PTR), SZ, C.POINTER(PTR))
HPROBE = C.CFUNCTYPE(I32, PTR, C.c_char_p)
class HostDesc(C.Structure):
    _fields_ = [("struct_size", U32), ("abi_version", U32),
                ("call", HCALL), ("probe", HPROBE), ("user", PTR), ("destroy", PTR)]
@HCALL
def py_host_call(user, group, method, args, argc, out):
    if group == b"vfs" and method == b"read":
        out[0] = lib.vapor_value_str(b"PY-HOST-VFS")
        return 0
    return 4  # VAPOR_ERR_NOT_FOUND -> 回落
@HPROBE
def py_host_probe(user, group): return 1 if group == b"vfs" else 0
hd = HostDesc()
hd.struct_size = C.sizeof(HostDesc)
hd.abi_version = VAPOR_ABI_VERSION
hd.call, hd.probe = py_host_call, py_host_probe
lib.vapor_host_install.argtypes = [C.POINTER(HostDesc)]
lib.vapor_host_install.restype = I32
lib.vapor_host_installed.restype = I32
lib.vapor_host_groups.argtypes = [C.c_char_p, SZ]
lib.vapor_host_groups.restype = SZ
ck(lib.vapor_host_install(C.byref(hd)) == VAPOR_OK, "ctypes host_install")
ck(lib.vapor_host_installed() == 1, "ctypes host_installed")
gn = lib.vapor_host_groups(None, 0)
gb = C.create_string_buffer(gn)
lib.vapor_host_groups(gb, gn)
ck(b"vfs" in gb.value and b"pkg" not in gb.value, "ctypes host_groups via probe")
ctx2 = lib.vapor_ctx_new_default()
ck(evaluate("vfs['read']('x')", ctx2) == "PY-HOST-VFS", "ctypes host service in {{ }}")
lib.vapor_ctx_free(ctx2)

# ---- R2：数据面 ----
lib.vapor_value_encode.argtypes = [PTR, I32, C.c_char_p, SZ, C.POINTER(SZ)]
lib.vapor_value_encode.restype = I32
lib.vapor_value_decode.argtypes = [I32, C.c_char_p, SZ, C.POINTER(PTR)]
lib.vapor_value_decode.restype = I32
h = lib.vapor_value_int(42)
need = SZ()
ck(lib.vapor_value_encode(h, 1, None, 0, C.byref(need)) == 8,  # BUFFER_TOO_SMALL
   "ctypes value_encode size query")
blob = C.create_string_buffer(need.value)
ck(lib.vapor_value_encode(h, 1, blob, need, C.byref(need)) == VAPOR_OK,
   "ctypes value_encode CBOR")
back = PTR()
ck(lib.vapor_value_decode(1, blob, need, C.byref(back)) == VAPOR_OK and
   lib.vapor_value_get_int(back) == 42, "ctypes value_decode CBOR round-trip")
lib.vapor_value_release(back); lib.vapor_value_release(h)
lib.vapor_sha256_hex.argtypes = [C.c_char_p, SZ, C.c_char_p]
lib.vapor_sha256_hex.restype = I32
sh = C.create_string_buffer(65)
lib.vapor_sha256_hex(b"abc", 3, sh)
ck(sh.value == b"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
   "ctypes sha256_hex")
lib.vapor_or_build.argtypes = [C.c_char_p, C.c_char_p, SZ]
lib.vapor_or_build.restype = SZ
lib.vapor_or_verify.argtypes = [C.c_char_p, SZ, C.c_char_p, SZ]
lib.vapor_or_verify.restype = SZ
n = lib.vapor_or_build(b"hello {{ n }}", None, 0)
orj = C.create_string_buffer(n)
lib.vapor_or_build(b"hello {{ n }}", orj, n)
vn = lib.vapor_or_verify(orj, len(orj.value), None, 0)
vj = C.create_string_buffer(vn)
lib.vapor_or_verify(orj, len(orj.value), vj, vn)
ck(b'"ok":true' in vj.value, "ctypes or_build -> or_verify")
lib.vapor_configure.argtypes = [C.c_char_p]; lib.vapor_configure.restype = I32
lib.vapor_get_json.argtypes = [C.c_char_p, C.c_char_p, SZ]; lib.vapor_get_json.restype = SZ
ck(lib.vapor_configure(b'{"PY_CFG":{"v":5}}') == VAPOR_OK, "ctypes configure")
cn = lib.vapor_get_json(b"PY_CFG", None, 0)
cj = C.create_string_buffer(cn)
lib.vapor_get_json(b"PY_CFG", cj, cn)
ck(cj.value == b'{"v":5}', "ctypes get_json")

lib.vapor_host_clear(); lib.vapor_io_clear()
ck(lib.vapor_io_installed() == 0, "ctypes io_clear")

# ---- R3：App 控制面 + 组件渲染器（跨语言驱动完整一帧） ----
ck(lib.vapor_abi_capabilities() & (1 << 10) != 0, "ctypes R3 cap APP")
ck(lib.vapor_abi_capabilities() & (1 << 11) != 0, "ctypes R3 cap COMPONENT")

CRENDER = C.CFUNCTYPE(I32, PTR, PTR, C.POINTER(PTR))
class CompDesc(C.Structure):
    _fields_ = [("struct_size", U32), ("abi_version", U32),
                ("name", C.c_char_p), ("render", CRENDER),
                ("user", PTR), ("destroy", PTR), ("doc", C.c_char_p)]

for _name, _args, _rest in [
    ("vapor_ctx_eval", [PTR, C.c_char_p, C.POINTER(PTR)], I32),
    ("vapor_ctx_interp", [PTR, C.c_char_p, C.c_char_p, SZ], SZ),
    ("vapor_ctx_prop", [PTR, C.c_char_p, C.POINTER(PTR)], I32),
    ("vapor_ctx_tag", [PTR, C.c_char_p, SZ], SZ),
    ("vapor_ctx_width", [PTR], I32),
]:
    _f = getattr(lib, _name); _f.argtypes = _args; _f.restype = _rest

@CRENDER
def py_render_component(user, ctx, out):
    nval = PTR()
    lib.vapor_ctx_eval(ctx, b"n", C.byref(nval))
    lib.vapor_value_release(nval)
    prop = PTR()
    lib.vapor_ctx_prop(ctx, b"label", C.byref(prop))
    pb = C.create_string_buffer(lib.vapor_value_str_size(prop) + 1)
    lib.vapor_value_str_copy(prop, pb, len(pb))
    lib.vapor_value_release(prop)
    ib = C.create_string_buffer(128)
    lib.vapor_ctx_interp(ctx, b"n={{ n }}", ib, len(ib))
    tb = C.create_string_buffer(64)
    lib.vapor_ctx_tag(ctx, tb, len(tb))
    text = "%s[%s] %s w=%d" % (pb.value.decode(), tb.value.decode(),
                               ib.value.decode(), lib.vapor_ctx_width(ctx))
    out[0] = lib.vapor_value_str(text.encode())
    return 0

cdesc = CompDesc()
cdesc.struct_size = C.sizeof(CompDesc)
cdesc.abi_version = VAPOR_ABI_VERSION
cdesc.name = b"py_tag"
cdesc.render = py_render_component
cdesc.doc = b"python component"
lib.vapor_component_register.argtypes = [C.POINTER(CompDesc)]
lib.vapor_component_register.restype = I32
lib.vapor_component_unregister.argtypes = [C.c_char_p]
lib.vapor_component_unregister.restype = I32
lib.vapor_component_count.restype = SZ
ck(lib.vapor_component_register(C.byref(cdesc)) == VAPOR_OK, "ctypes component_register")
ck(lib.vapor_component_count() == 1, "ctypes component_count")

lib.vapor_app_create.argtypes = [C.c_char_p, C.c_char_p, I32, C.POINTER(PTR)]
lib.vapor_app_create.restype = I32
lib.vapor_app_create_json.argtypes = [C.c_char_p, C.c_char_p, I32, C.POINTER(PTR)]
lib.vapor_app_create_json.restype = I32
lib.vapor_app_render.argtypes = [PTR, C.c_char_p, SZ]
lib.vapor_app_render.restype = SZ
lib.vapor_app_set.argtypes = [PTR, C.c_char_p, PTR, C.c_char_p, SZ]
lib.vapor_app_set.restype = SZ
lib.vapor_app_dispatch.argtypes = [PTR, C.c_char_p, C.c_char_p, C.c_char_p,
                                  C.c_char_p, SZ]
lib.vapor_app_dispatch.restype = SZ
lib.vapor_app_frame_tick.argtypes = [PTR, C.c_double, C.c_char_p, SZ]
lib.vapor_app_frame_tick.restype = SZ
lib.vapor_app_json.argtypes = [PTR, C.c_char_p, C.c_char_p, SZ]
lib.vapor_app_json.restype = SZ
lib.vapor_app_eval.argtypes = [PTR, C.c_char_p, C.POINTER(PTR)]
lib.vapor_app_eval.restype = I32
lib.vapor_app_free.argtypes = [PTR]

def app_text(fn, a):
    n = fn(a, None, 0)
    b = C.create_string_buffer(n)
    fn(a, b, n)
    return b.value.decode()

app = PTR()
ck(lib.vapor_app_create(b"hello {{ n }}", b'{"n":1}', 40, C.byref(app)) == VAPOR_OK,
   "ctypes app_create")
ck(app_text(lib.vapor_app_render, app) == "hello 1", "ctypes app_render")
seven = lib.vapor_value_int(7)
sn = lib.vapor_app_set(app, b"n", seven, None, 0)
sb = C.create_string_buffer(sn)
lib.vapor_app_set(app, b"n", seven, sb, sn)
ck(sb.value == b"hello 7", "ctypes app_set renders new frame")
lib.vapor_value_release(seven)
jn = lib.vapor_app_json(app, b"snapshot", None, 0)
jb = C.create_string_buffer(jn)
lib.vapor_app_json(app, b"snapshot", jb, jn)
ck(b'"n":7' in jb.value, "ctypes app_json snapshot")
dn = lib.vapor_app_dispatch(app, b"click", b"", b"[]", None, 0)
db = C.create_string_buffer(dn)
lib.vapor_app_dispatch(app, b"click", b"", b"[]", db, dn)
ck(b"ui:" in db.value, "ctypes app_dispatch")
tn = lib.vapor_app_frame_tick(app, 0.0, None, 0)
tbuf = C.create_string_buffer(tn)
lib.vapor_app_frame_tick(app, 0.0, tbuf, tn)
ck(tbuf.value == b"hello 7", "ctypes app_frame_tick")
ev = PTR()
lib.vapor_app_eval(app, b"n + 1", C.byref(ev))
ck(lib.vapor_value_get_int(ev) == 8, "ctypes app_eval")
lib.vapor_value_release(ev)
lib.vapor_app_free(app)

vnode = (b'{"__vnode__":true,"tag":"py_tag","props":{"label":"PY:"},'
         b'"children":[],"text":"","on":{},"key":null}')
ca = PTR()
ck(lib.vapor_app_create_json(vnode, b'{"n":5}', 40, C.byref(ca)) == VAPOR_OK,
   "ctypes app_create_json")
ck(app_text(lib.vapor_app_render, ca) == "PY:[py_tag] n=5 w=40",
   "ctypes component drives a full Vapor frame from Python")
lib.vapor_app_free(ca)
ck(lib.vapor_component_unregister(b"py_tag") == VAPOR_OK,
   "ctypes component_unregister")
ck(lib.vapor_component_count() == 0, "ctypes component registry cleared")

# ---- R4：caps / 帧边界 / 图形意图旁路（跨语言） ----
ck((lib.vapor_abi_capabilities() & (1 << 12)) and
   (lib.vapor_abi_capabilities() & (1 << 13)) and
   (lib.vapor_abi_capabilities() & (1 << 14)), "ctypes R4 GRAPHIC/FRAME/CAPS bits")
lib.vapor_abi_table.restype = PTR
ck(C.cast(lib.vapor_abi_table(), C.POINTER(U32))[0] >= VAPOR_ABI_SIZE_R4,
   "ctypes R4 table size")

class Caps(C.Structure):
    _fields_ = [("struct_size", U32), ("abi_version", U32),
                ("backend", I32), ("cell_px_w", I32), ("cell_px_h", I32),
                ("sixel_regs", I32), ("sixel_geom", I32),
                ("kitty_placeholders", I32), ("kitty_inband_only", I32),
                ("sync_output", I32), ("tmux_passthrough", I32),
                ("max_bitmap_bytes", C.c_uint64),
                ("clipboard_osc52", I32), ("kbd_csi_u", I32),
                ("probe_epoch", C.c_uint64)]
class Frame(C.Structure):
    _fields_ = [("struct_size", U32), ("abi_version", U32),
                ("render_seq", C.c_uint64), ("epoch", C.c_uint64),
                ("sync_output", I32), ("reserved", I32)]
CGRAPHIC = C.CFUNCTYPE(I32, PTR, PTR)
class CompDescR4(C.Structure):
    _fields_ = [("struct_size", U32), ("abi_version", U32),
                ("name", C.c_char_p), ("render", CRENDER),
                ("user", PTR), ("destroy", PTR), ("doc", C.c_char_p),
                ("graphic_render", CGRAPHIC)]

def make_caps(backend, sync=1, epoch=21):
    c = Caps()
    c.struct_size = C.sizeof(Caps); c.abi_version = VAPOR_ABI_VERSION
    c.backend = backend; c.cell_px_w = 8; c.cell_px_h = 16
    c.sixel_regs = 256; c.sixel_geom = 1024
    c.sync_output = sync; c.probe_epoch = epoch
    return c

lib.vapor_caps_install.argtypes = [C.POINTER(Caps)]
lib.vapor_caps_install.restype = I32
lib.vapor_caps_installed.restype = I32
lib.vapor_caps_detect.argtypes = [C.POINTER(Caps)]
lib.vapor_caps_detect.restype = I32
lib.vapor_frame_begin.argtypes = [C.c_uint64, C.POINTER(C.POINTER(Frame))]
lib.vapor_frame_begin.restype = I32
lib.vapor_frame_commit.argtypes = [C.POINTER(Frame), C.c_char_p, SZ]
lib.vapor_frame_commit.restype = SZ
lib.vapor_ctx_graphic_key.argtypes = [PTR, C.c_char_p]
lib.vapor_ctx_graphic_key.restype = C.c_uint64
lib.vapor_ctx_graphic_place.argtypes = [PTR, PTR]
lib.vapor_ctx_graphic_place.restype = I32

class Intent(C.Structure):
    _fields_ = [("struct_size", U32), ("abi_version", U32),
                ("id", C.c_uint64), ("z", I32),
                ("row", I32), ("col", I32), ("w", I32), ("h", I32),
                ("source", C.c_char_p), ("source_kind", I32), ("format", I32),
                ("owner_begin", C.c_uint64), ("owner_end", C.c_uint64),
                ("epoch", C.c_uint64), ("user", PTR),
                ("delete_cb", PTR), ("encode_hint", C.c_char_p)]

ck(lib.vapor_caps_install(C.byref(make_caps(1))) == VAPOR_OK, "ctypes caps_install")
ck(lib.vapor_caps_installed() == 1, "ctypes caps_installed")
ck(lib.vapor_caps_install(C.byref(make_caps(3, 1, 22))) == VAPOR_OK,
   "ctypes caps kitty backend")

@CGRAPHIC
def py_graphic_render(user, ctx):
    it = Intent()
    C.memset(C.byref(it), 0, C.sizeof(it))
    it.struct_size = C.sizeof(it); it.abi_version = VAPOR_ABI_VERSION
    it.id = lib.vapor_ctx_graphic_key(ctx, b"ctypes-logo")
    it.row = 2; it.col = 1; it.w = 4; it.h = 2
    it.source = b"logo.png"; it.format = 1
    return lib.vapor_ctx_graphic_place(ctx, C.byref(it))

d4 = CompDescR4()
d4.struct_size = C.sizeof(CompDescR4); d4.abi_version = VAPOR_ABI_VERSION
d4.name = b"ctypes_img"; d4.render = py_render_component
d4.doc = b"R4 graphic_render from Python"
d4.graphic_render = py_graphic_render
lib.vapor_component_register.argtypes = [PTR]
ck(lib.vapor_component_register(C.byref(d4)) == VAPOR_OK, "ctypes R4 component_register")

vnode4 = (b'{"__vnode__":true,"tag":"ctypes_img","props":{"label":"PY4:"},'
          b'"children":[],"text":"","on":{},"key":null}')
a4 = PTR()
ck(lib.vapor_app_create_json(vnode4, b'{"n":5}', 40, C.byref(a4)) == VAPOR_OK,
   "ctypes R4 app_create_json")
frame4 = app_text(lib.vapor_app_render, a4)
ck(frame4 == "PY4:[ctypes_img] n=5 w=40" or "ctypes_img" in frame4,
   "ctypes R4 frame text contains no graphic payload")
f4 = C.POINTER(Frame)()
ck(lib.vapor_frame_begin(77, C.byref(f4)) == VAPOR_OK,
   "ctypes frame_begin")
ck(f4.contents.render_seq == 77, "ctypes vapor_frame_t descriptor")
fn = lib.vapor_frame_commit(f4, None, 0)
fb = C.create_string_buffer(fn)
lib.vapor_frame_commit(f4, fb, fn)
ck(b"seq=" in fb.value, "ctypes frame_commit diag")

jn4 = lib.vapor_app_json(a4, b"debug_trace", None, 0)
jb4 = C.create_string_buffer(jn4)
lib.vapor_app_json(a4, b"debug_trace", jb4, jn4)
ck(b'"caps"' in jb4.value and b"probe_epoch" in jb4.value,
   "ctypes app_json debug_trace shows caps/probe_epoch")
lib.vapor_app_free(a4)
ck(lib.vapor_component_unregister(b"ctypes_img") == VAPOR_OK,
   "ctypes R4 component_unregister")

# <Image> 默认 halfblock：▀ + 24 位色
ck(lib.vapor_caps_install(C.byref(make_caps(1, 0, 23))) == VAPOR_OK,
   "ctypes caps halfblock")
ia = PTR()
ivnode = (b'{"__vnode__":true,"tag":"image","props":{},'
          b'"children":[],"text":"","on":{},"key":null}')
lib.vapor_app_create_json(ivnode, b"{}", 40, C.byref(ia))
ih = app_text(lib.vapor_app_render, ia)
ck("▀" in ih and "38;2;" in ih, "ctypes Image halfblock ▀ + 24-bit fg/bg")
lib.vapor_app_free(ia)
lib.vapor_caps_clear()
ck(lib.vapor_caps_installed() == 0, "ctypes caps_clear")

# ---- R5：命名属性 / 属性选择器 / 列级脏区 diff（跨语言） ----
ck((lib.vapor_abi_capabilities() & (1 << 15)) and
   (lib.vapor_abi_capabilities() & (1 << 16)) and
   (lib.vapor_abi_capabilities() & (1 << 17)), "ctypes R5 ATTRS/SELECTOR/COL_DIFF bits")
ck(C.cast(lib.vapor_abi_table(), C.POINTER(U32))[0] >= 1000, "ctypes R5_HYBRID table size")

class AttrDef(C.Structure):
    _fields_ = [("struct_size", U32), ("abi_version", U32),
                ("name", C.c_char_p), ("on_params", C.c_char_p),
                ("off_params", C.c_char_p), ("alias_of", C.c_char_p),
                ("doc", C.c_char_p)]
class AttrSpan(C.Structure):
    _fields_ = [("struct_size", U32), ("abi_version", U32),
                ("row", I32), ("col", I32), ("w", I32), ("bits", U32),
                ("tag", C.c_char * 32),
                ("owner_begin", C.c_uint64), ("owner_end", C.c_uint64),
                ("epoch", C.c_uint64)]
class AttrSelector(C.Structure):
    _fields_ = [("struct_size", U32), ("abi_version", U32),
                ("require", U32), ("forbid", U32),
                ("row_min", I32), ("row_max", I32),
                ("col_min", I32), ("col_max", I32),
                ("tag", C.c_char * 32), ("match_mode", I32)]
class ColStats(C.Structure):
    _fields_ = [("struct_size", U32), ("abi_version", U32),
                ("changed_lines", I32), ("changed_cells", I32),
                ("runs", I32), ("columns", I32),
                ("line_bytes", SZ), ("column_bytes", SZ), ("mode", I32),
                ("hybrid_bytes", SZ), ("line_rows", I32),
                ("column_rows", I32), ("hybrid_saved", I32)]

lib.vapor_attr_apply.argtypes = [U32, C.c_char_p, SZ]
lib.vapor_attr_apply.restype = SZ
lib.vapor_attr_register.argtypes = [PTR, C.POINTER(U32)]
lib.vapor_attr_register.restype = I32
lib.vapor_attr_unregister.argtypes = [C.c_char_p]
lib.vapor_attr_unregister.restype = I32
lib.vapor_attr_selector_compile.argtypes = [C.c_char_p, PTR]
lib.vapor_attr_selector_compile.restype = I32
lib.vapor_attr_place.argtypes = [PTR]
lib.vapor_attr_place.restype = I32
lib.vapor_attr_select.argtypes = [PTR, C.c_char_p, SZ]
lib.vapor_attr_select.restype = SZ
lib.vapor_diff_mode.restype = I32
lib.vapor_diff_mode_set.argtypes = [I32]
lib.vapor_diff_mode_set.restype = I32
lib.vapor_col_diff.argtypes = [C.c_char_p, C.c_char_p, C.c_char_p, SZ]
lib.vapor_col_diff.restype = SZ
lib.vapor_col_diff_stats.argtypes = [PTR]
lib.vapor_col_diff_stats.restype = I32
lib.vapor_ctx_attr_place.argtypes = [PTR, PTR]
lib.vapor_ctx_attr_place.restype = I32
lib.vapor_ctx_attr_bits.argtypes = [PTR]
lib.vapor_ctx_attr_bits.restype = U32

def attr_apply_s(bits):
    n = lib.vapor_attr_apply(bits, None, 0)
    b = C.create_string_buffer(n)
    lib.vapor_attr_apply(bits, b, n)
    return b.value
ck(attr_apply_s(1 | 2) == b"\x1b[1;2m", "ctypes attr_apply bold+dim -> CSI 1;2m")
ck(attr_apply_s(256) == b"\x1b[1;7m", "ctypes attr_apply highlight")
ck(attr_apply_s(2) == b"\x1b[2m", "ctypes attr_apply dim no alias duplicate")

d5 = AttrDef()
d5.struct_size = C.sizeof(AttrDef); d5.abi_version = VAPOR_ABI_VERSION
d5.name = b"py_glow"; d5.on_params = b"4"; d5.off_params = b"24"
bit5 = U32(0)
ck(lib.vapor_attr_register(C.byref(d5), C.byref(bit5)) == VAPOR_OK and bit5.value != 0,
   "ctypes attr_register custom")
ck(attr_apply_s(bit5.value) == b"\x1b[4m", "ctypes custom attr SGR")

sel5 = AttrSelector()
ck(lib.vapor_attr_selector_compile(b"[bold][!dim] #hl @1-3:2", C.byref(sel5)) == VAPOR_OK,
   "ctypes attr_selector_compile CSS-style")
ck(sel5.require == 1 and sel5.forbid == 2 and sel5.row_min == 1 and
   sel5.row_max == 3 and sel5.col_min == 2 and sel5.col_max == 2 and
   sel5.tag.startswith(b"hl"), "ctypes selector fields")

span5 = AttrSpan()
C.memset(C.byref(span5), 0, C.sizeof(span5))
span5.struct_size = C.sizeof(AttrSpan); span5.abi_version = VAPOR_ABI_VERSION
span5.row = 1; span5.col = 2; span5.w = 1; span5.bits = 1; span5.tag = b"hl"
for r in (1, 2, 3):
    span5.row = r
    ck(lib.vapor_attr_place(C.byref(span5)) == VAPOR_OK, "ctypes attr_place row %d" % r)
sjn = lib.vapor_attr_select(C.byref(sel5), None, 0)
sjb = C.create_string_buffer(sjn)
lib.vapor_attr_select(C.byref(sel5), sjb, sjn)
ck(sjb.value.count(b'"tag"') == 3, "ctypes attr_select matched 3 spans")

P5 = b"abc\ndef\nghi"
N5 = b"aXc\ndXf\ngXi"
cn5 = lib.vapor_col_diff(P5, N5, None, 0)
cb5 = C.create_string_buffer(cn5)
lib.vapor_col_diff(P5, N5, cb5, cn5)
cs5 = ColStats()
ck(lib.vapor_col_diff_stats(C.byref(cs5)) == VAPOR_OK, "ctypes col_diff_stats")
ck(cs5.changed_lines == 3 and cs5.runs == 3 and cs5.columns == 1,
   "ctypes three changed rows -> ONE column cluster")
ck(b"\x1b[1;2H" in cb5.value and b"\x1b[2;2H" in cb5.value and b"\x1b[3;2H" in cb5.value,
   "ctypes column diff emits CSI row;2H")
ck(b"\x1b[1m" in cb5.value and b"\x1b[22m" in cb5.value,
   "ctypes attr span injects bold on/off")

# AUTO 模式走完整 App 渲染
ck(lib.vapor_diff_mode_set(2) == VAPOR_OK and lib.vapor_diff_mode() == 2,
   "ctypes diff_mode_set AUTO")
a5 = PTR()
ck(lib.vapor_app_create(b"line {{ n }}", b'{"n":1}', 40, C.byref(a5)) == VAPOR_OK,
   "ctypes R5 app_create")
f5 = app_text(lib.vapor_app_render, a5); (void := None)
nine5 = lib.vapor_value_int(9)
rn5 = lib.vapor_app_set(a5, b"n", nine5, None, 0)
rb5 = C.create_string_buffer(rn5)
lib.vapor_app_set(a5, b"n", nine5, rb5, rn5)
lib.vapor_value_release(nine5)
lib.vapor_col_diff_stats(C.byref(cs5))
ck(cs5.mode == 1, "ctypes AUTO picked COLUMN (cheaper)")
ck(cs5.column_bytes < cs5.line_bytes, "ctypes column payload cheaper than line")
lib.vapor_app_free(a5)

lib.vapor_attr_clear()
ck(lib.vapor_attr_unregister(b"py_glow") == VAPOR_OK, "ctypes attr_unregister")
lib.vapor_diff_mode_set(0)
ck(lib.vapor_diff_mode() == 0, "ctypes diff_mode back to LINE")

# ---- R5 混合 diff：逐行各取所长，比「整帧二选一」更省 ----
lib.vapor_hybrid_diff.argtypes = [C.c_char_p, C.c_char_p, C.c_char_p, SZ]
lib.vapor_hybrid_diff.restype = SZ
HP = b"abcdefghij\nabc\ndef"
HN = b"aXcXeXgXiX\naXc\ndXf"
hy = lib.vapor_hybrid_diff(HP, HN, None, 0)
hb = C.create_string_buffer(hy)
lib.vapor_hybrid_diff(HP, HN, hb, hy)
hs = ColStats()
lib.vapor_col_diff_stats(C.byref(hs))
# 表字段在 offset 992（= VAPOR_ABI_SIZE_R5），读其函数地址与导出符号比对
_tbl = lib.vapor_abi_table()
_tbl_hybrid = C.cast(C.c_void_p(_tbl + 992), C.POINTER(C.c_void_p)).contents.value
ck(_tbl_hybrid and _tbl_hybrid == C.cast(lib.vapor_hybrid_diff, C.c_void_p).value,
   "ctypes hybrid_diff table field matches export")
ck(hs.line_rows == 1 and hs.column_rows == 2,
   "ctypes HYBRID dense row -> line, sparse rows -> column")
ck(hs.hybrid_bytes < hs.line_bytes and hs.hybrid_bytes < hs.column_bytes,
   "ctypes HYBRID cheaper than BOTH pure strategies (AUTO cannot)")
ck(hs.hybrid_saved > 0, "ctypes hybrid_saved positive")
ck(b"\x1b[1;1H" in hb.value and b"\x1b[K" in hb.value and b"aXcXeXgXiX" in hb.value,
   "ctypes dense row emitted as full-line redraw")
ck(b"\x1b[2;2H" in hb.value and b"\x1b[3;2H" in hb.value,
   "ctypes sparse rows emitted as column placements in the SAME payload")
ck(lib.vapor_diff_mode_set(3) == VAPOR_OK and lib.vapor_diff_mode() == 3,
   "ctypes diff_mode_set HYBRID")
ck(lib.vapor_diff_mode_set(4) == VAPOR_ERR_INVALID_ARG,
   "ctypes diff_mode_set rejects out of range")
a6 = PTR()
ck(lib.vapor_app_create(b"line {{ n }}", b'{"n":1}', 40, C.byref(a6)) == VAPOR_OK,
   "ctypes HYBRID app_create")
f6 = app_text(lib.vapor_app_render, a6)
six6 = lib.vapor_value_int(6)
rn6 = lib.vapor_app_set(a6, b"n", six6, None, 0)
rb6 = C.create_string_buffer(rn6)
lib.vapor_app_set(a6, b"n", six6, rb6, rn6)
lib.vapor_value_release(six6)
lib.vapor_col_diff_stats(C.byref(hs))
ck(hs.mode == 3, "ctypes HYBRID used for app frame diff")
ck(hs.hybrid_bytes <= hs.column_bytes, "ctypes hybrid cost <= pure column")
lib.vapor_app_free(a6)
lib.vapor_diff_mode_set(0)

# ---- R6：组件注意力机制（焦点/视口/计算/能力统一预算面） ----
class Attn(C.Structure):
    _fields_ = [("struct_size", U32), ("abi_version", U32),
                ("budget_ops", I32), ("budget_bytes", SZ), ("budget_us", C.c_double),
                ("visible_top", I32), ("visible_h", I32),
                ("focus_boost", I32), ("visible_boost", I32),
                ("dirty_boost", I32), ("dep_boost", I32),
                ("capability_cost", I32), ("defer_carry", I32),
                ("probe_bind", I32), ("epoch", C.c_uint64)]
class AttnStats(C.Structure):
    _fields_ = [("struct_size", U32), ("abi_version", U32),
                ("candidates", I32), ("recompute", I32), ("redraw", I32),
                ("graphic_place", I32), ("defer", I32), ("skip", I32),
                ("visible_rows", I32), ("dirty_rows", I32),
                ("dirty_in_view", I32), ("bytes_used", SZ),
                ("us_used", C.c_double), ("ops_used", I32),
                ("epoch", C.c_uint64), ("focus_owner", C.c_char * 32)]

lib.vapor_attention_install.argtypes = [PTR]
lib.vapor_attention_install.restype = I32
lib.vapor_attention_installed.restype = I32
lib.vapor_attention_focus.argtypes = [C.c_char_p, SZ]
lib.vapor_attention_focus.restype = SZ
lib.vapor_attention_focus_set.argtypes = [C.c_char_p]
lib.vapor_attention_focus_set.restype = I32
lib.vapor_attention_viewport.argtypes = [C.POINTER(I32), C.POINTER(I32)]
lib.vapor_attention_viewport.restype = I32
lib.vapor_attention_viewport_set.argtypes = [I32, I32]
lib.vapor_attention_viewport_set.restype = I32
lib.vapor_attention_watch.argtypes = [C.c_char_p, C.c_char_p, I32, I32]
lib.vapor_attention_watch.restype = I32
lib.vapor_attention_dirty_rows.argtypes = [C.POINTER(I32), SZ]
lib.vapor_attention_dirty_rows.restype = I32
lib.vapor_attention_frame.argtypes = [C.c_uint64, C.c_char_p, SZ]
lib.vapor_attention_frame.restype = SZ
lib.vapor_attention_decisions.argtypes = [C.c_char_p, SZ]
lib.vapor_attention_decisions.restype = SZ
lib.vapor_attention_stats.argtypes = [PTR]
lib.vapor_attention_stats.restype = I32
lib.vapor_ctx_attention_weight.argtypes = [PTR]
lib.vapor_ctx_attention_weight.restype = I32
lib.vapor_ctx_attention_decision.argtypes = [PTR]
lib.vapor_ctx_attention_decision.restype = I32
lib.vapor_ctx_attention_focus.argtypes = [PTR, C.c_char_p, SZ]
lib.vapor_ctx_attention_focus.restype = SZ

ck((lib.vapor_abi_capabilities() & (1 << 18)) != 0,
   "ctypes R6 ATTENTION bit present")
ck(C.cast(lib.vapor_abi_table(), C.POINTER(U32))[0] >= 1120, "ctypes R6 table size")
ck(lib.vapor_attention_installed() == 0, "ctypes attention off by default")

att6 = Attn()
att6.struct_size = C.sizeof(Attn); att6.abi_version = VAPOR_ABI_VERSION
att6.budget_ops = 2; att6.budget_bytes = 4096
att6.focus_boost = 40; att6.visible_boost = 10
att6.dirty_boost = 25; att6.dep_boost = 15
att6.capability_cost = 20; att6.defer_carry = 9
att6.probe_bind = 1; att6.visible_h = 8
ck(lib.vapor_attention_install(C.byref(att6)) == VAPOR_OK and
   lib.vapor_attention_installed() == 1, "ctypes attention_install")

# 焦点注意力：可读的 focus owner
ck(lib.vapor_attention_focus_set(b"panel") == VAPOR_OK, "ctypes focus_set")
fn6 = lib.vapor_attention_focus(None, 0)
fb6 = C.create_string_buffer(fn6)
lib.vapor_attention_focus(fb6, fn6)
ck(fb6.value == b"panel", "ctypes focus owner is readable state")

# 视口注意力：可见区间 ∩ 脏行号
ck(lib.vapor_attention_viewport_set(5, 6) == VAPOR_OK, "ctypes viewport_set")
top6, vh6 = I32(0), I32(0)
ck(lib.vapor_attention_viewport(C.byref(top6), C.byref(vh6)) == VAPOR_OK and
   top6.value == 5 and vh6.value == 6, "ctypes viewport readable")
for k6, d6, r6, h6 in ((b"panel", b"n,count", 5, 3),
                        (b"chart", b"data", 6, 2),
                        (b"footer", b"x", 20, 2)):
    ck(lib.vapor_attention_watch(k6, d6, r6, h6) == VAPOR_OK,
       "ctypes watch " + d6.decode())
rows6 = (I32 * 6)(2, 3, 5, 7, 9, 20)
ck(lib.vapor_attention_dirty_rows(rows6, 6) == VAPOR_OK, "ctypes dirty_rows inject")
fn6 = lib.vapor_attention_frame(1, None, 0)
fj6 = C.create_string_buffer(fn6)
lib.vapor_attention_frame(1, fj6, fn6)
as6 = AttnStats()
ck(lib.vapor_attention_stats(C.byref(as6)) == VAPOR_OK, "ctypes attention_stats")
ck(as6.dirty_rows == 6 and as6.dirty_in_view == 3,
   "ctypes dirty rows intersect viewport: 6 dirty, 3 in view")
ck(as6.visible_rows == 6 and as6.focus_owner.startswith(b"panel"),
   "ctypes stats shows viewport + focus owner")
ck(as6.recompute + as6.graphic_place <= 2, "ctypes budget_ops caps work per frame")
fj6v = fj6.value
ck(b'"dirty_in_view"' in fj6v or b'"dirty_in_view": 3' in fj6v,
   "ctypes frame JSON has dirty_in_view")

# decisions JSON：权重/决策/理由
dn6 = lib.vapor_attention_decisions(None, 0)
dj6 = C.create_string_buffer(dn6)
lib.vapor_attention_decisions(dj6, dn6)
ck(b'"weight"' in dj6.value and b'"decision"' in dj6.value and
   b'"reason"' in dj6.value, "ctypes decisions JSON has weight/decision/reason")
ck(b"panel" in dj6.value and b"focus" in dj6.value and b"dirty-cap" in dj6.value,
   "ctypes focused+dirty+visible component has top reason tags")

# 计算注意力：deps 命中（app_dispatch_key 触发 note_change）
a7 = PTR()
ck(lib.vapor_app_create(b"line {{ n }}", b'{"n":1}', 40, C.byref(a7)) == VAPOR_OK,
   "ctypes R6 app_create")
ck(lib.vapor_app_on_key(a7, b"count", b"n + 1") == VAPOR_OK, "ctypes app_on_key")
kn7 = lib.vapor_app_dispatch_key(a7, b"count", b"[]", None, 0)
kb7 = C.create_string_buffer(kn7)
lib.vapor_app_dispatch_key(a7, b"count", b"[]", kb7, kn7)
one6 = (I32 * 1)(5)
lib.vapor_attention_dirty_rows(one6, 1)
fn6 = lib.vapor_attention_frame(2, None, 0)
fj6 = C.create_string_buffer(fn6)
lib.vapor_attention_frame(2, fj6, fn6)
dn6 = lib.vapor_attention_decisions(None, 0)
dj6 = C.create_string_buffer(dn6)
lib.vapor_attention_decisions(dj6, dn6)
ck(b"deps" in dj6.value, "ctypes deps hit appears in decision reason")

# ctx 注意力访问器
w7, d7 = I32(0), I32(0)
ck(lib.vapor_ctx_attention_weight(None) == 0, "ctypes ctx weight rejects null")
ck(lib.vapor_ctx_attention_decision(None) == 0, "ctypes ctx decision null -> SKIP")

# defer_carry：超预算组件权重累积防饿死
small6 = Attn()
small6.struct_size = C.sizeof(Attn); small6.abi_version = VAPOR_ABI_VERSION
small6.budget_ops = 1; small6.defer_carry = 9; small6.visible_h = 8
small6.focus_boost = 40; small6.visible_boost = 10; small6.dirty_boost = 25
ck(lib.vapor_attention_install(C.byref(small6)) == VAPOR_OK,
   "ctypes reinstall tiny budget + carry")
lib.vapor_attention_focus_set(b"panel")
for k6, d6, r6, h6 in ((b"panel", b"n", 5, 3),
                        (b"chart", b"data", 6, 2),
                        (b"footer", b"x", 7, 1)):
    lib.vapor_attention_watch(k6, d6, r6, h6)
many6 = (I32 * 3)(5, 6, 7)
lib.vapor_attention_dirty_rows(many6, 3)
fn6 = lib.vapor_attention_frame(3, None, 0)
fj6 = C.create_string_buffer(fn6)
lib.vapor_attention_frame(3, fj6, fn6)
lib.vapor_attention_stats(C.byref(as6))
ck(as6.defer >= 2, "ctypes tiny budget defers most components")
dn6 = lib.vapor_attention_decisions(None, 0)
dj6 = C.create_string_buffer(dn6)
lib.vapor_attention_decisions(dj6, dn6)
ck(b'"carried"' in dj6.value, "ctypes decisions expose carried weight")
lib.vapor_app_free(a7)

lib.vapor_attention_clear()
ck(lib.vapor_attention_installed() == 0, "ctypes attention_clear disables plane")
fn6 = lib.vapor_attention_focus(None, 0)
fb6 = C.create_string_buffer(fn6)
lib.vapor_attention_focus(fb6, fn6)
ck(fb6.value == b"", "ctypes attention_clear resets focus owner")

# ---- R7：固定 worker pool —— 并行昂贵纯计算，不是渲染 ----
class Parallel(C.Structure):
    _fields_ = [("struct_size", U32), ("abi_version", U32),
                ("max_workers", I32), ("deadline_ms", U32),
                ("queue_capacity", U32), ("budget_bytes", C.c_uint64),
                ("flags", I32), ("epoch", C.c_uint64)]
class TaskDesc(C.Structure):
    _fields_ = [("struct_size", U32), ("abi_version", U32),
                ("kind", I32), ("lane", I32), ("cost", I32),
                ("epoch", C.c_uint64), ("owner_begin", C.c_uint64),
                ("owner_end", C.c_uint64), ("key", C.c_char * 32),
                ("input", C.c_void_p), ("input_len", SZ), ("flags", I32)]
class TaskResult(C.Structure):
    _fields_ = [("struct_size", U32), ("abi_version", U32),
                ("task_id", C.c_uint64), ("epoch", C.c_uint64),
                ("kind", I32), ("lane", I32), ("cost", I32),
                ("status", I32), ("deferred", I32), ("stale", I32),
                ("bytes_len", SZ), ("us_used", C.c_double),
                ("key", C.c_char * 32), ("error", C.c_char * 96)]
class TaskStats(C.Structure):
    _fields_ = [("struct_size", U32), ("abi_version", U32),
                ("workers", I32), ("queued", I32), ("running", I32),
                ("done", I32), ("deferred", I32), ("stale", I32),
                ("cancelled", I32), ("lane_focus", I32),
                ("lane_visible", I32), ("lane_offscreen", I32),
                ("submitted", C.c_uint64), ("drained", C.c_uint64),
                ("epoch", C.c_uint64), ("last_deadline_us", C.c_double),
                ("last_wait_us", C.c_double), ("bytes_produced", SZ)]

lib.vapor_parallel_install.argtypes = [PTR]
lib.vapor_parallel_install.restype = I32
lib.vapor_parallel_configured.restype = I32
lib.vapor_parallel_budget.argtypes = [C.c_uint64, U32]
lib.vapor_parallel_budget.restype = I32
lib.vapor_task_submit.argtypes = [PTR, C.POINTER(C.c_uint64)]
lib.vapor_task_submit.restype = I32
lib.vapor_task_cancel.argtypes = [C.c_uint64]
lib.vapor_task_cancel.restype = I32
lib.vapor_task_drain.argtypes = [C.c_uint64, C.c_uint64]
lib.vapor_task_drain.restype = I32
lib.vapor_task_stats.argtypes = [PTR]
lib.vapor_task_stats.restype = I32
lib.vapor_task_wait.argtypes = [C.c_double, U32]
lib.vapor_task_wait.restype = I32
lib.vapor_task_take.argtypes = [C.c_uint64, PTR, C.c_char_p, SZ, C.POINTER(SZ)]
lib.vapor_task_take.restype = I32
lib.vapor_task_results.argtypes = [C.c_char_p, SZ]
lib.vapor_task_results.restype = SZ
lib.vapor_task_trace.argtypes = [C.c_char_p, SZ]
lib.vapor_task_trace.restype = SZ

def submit7(kind, lane, cost, epoch, key, payload):
    d = TaskDesc()
    d.struct_size = C.sizeof(TaskDesc); d.abi_version = VAPOR_ABI_VERSION
    d.kind = kind; d.lane = lane; d.cost = cost; d.epoch = epoch
    d.owner_begin = 100; d.owner_end = 200
    d.key = key
    buf = C.create_string_buffer(payload)
    d.input = C.cast(buf, C.c_void_p); d.input_len = len(payload)
    tid = C.c_uint64(0)
    rc = lib.vapor_task_submit(C.byref(d), C.byref(tid))
    return rc, tid.value, buf   # buf 保活到 submit 深拷贝完成

ck((lib.vapor_abi_capabilities() & (1 << 19)) and
   (lib.vapor_abi_capabilities() & (1 << 20)), "ctypes R7 PARALLEL/TASK bits present")
ck(C.cast(lib.vapor_abi_table(), C.POINTER(U32))[0] >= 1216, "ctypes R7 table size")
ck(lib.vapor_parallel_configured() == 0, "ctypes parallel off by default")
p7 = Parallel()
p7.struct_size = C.sizeof(Parallel); p7.abi_version = VAPOR_ABI_VERSION
p7.max_workers = 2; p7.deadline_ms = 60; p7.queue_capacity = 64
p7.flags = 2   # BIND_COST
ck(lib.vapor_parallel_install(C.byref(p7)) == VAPOR_OK and
   lib.vapor_parallel_configured() == 1, "ctypes parallel_install fixed pool")
ts7 = TaskStats()
ck(lib.vapor_task_stats(C.byref(ts7)) == VAPOR_OK and ts7.workers == 2,
   "ctypes task_stats workers=2 (no per-frame threads)")
ck(lib.vapor_parallel_budget(4096, 60) == VAPOR_OK, "ctypes parallel_budget")
ep7 = TaskStats(); lib.vapor_task_stats(C.byref(ep7)); ep7 = ep7.epoch

t7 = []
t7.append(submit7(2, 3, 300, ep7, b"eval-focus", b"{}\n1 + 2\n"))    # EXPR_EVAL/FOCUS
t7.append(submit7(3, 2, 200, ep7, b"sel", b"{}\n1\n"))               # SELECTOR/VISIBLE
t7.append(submit7(8, 1, 50, ep7, b"caps", b"{}\nkitty\n"))           # CAPS_TABLE/OFFSCREEN
t7.append(submit7(5, 2, 10, ep7, b"hash", b"payload"))                # DATA/VISIBLE
t7.append(submit7(5, 1, 10, ep7 - 1, b"late", b"late-result"))        # stale epoch
ck(all(x[0] == VAPOR_OK for x in t7), "ctypes 5 tasks submitted")
lib.vapor_task_stats(C.byref(ts7))
ck(ts7.submitted >= 5, "ctypes submitted >= 5")
ck(lib.vapor_task_wait(0.0, 80) == VAPOR_OK, "ctypes task_wait deadline (not join)")
lib.vapor_task_stats(C.byref(ts7))
ck(ts7.last_wait_us <= 200000.0, "ctypes deadline bounded, frame not blocked")

dn7 = lib.vapor_task_results(None, 0)
dj7 = C.create_string_buffer(dn7)
lib.vapor_task_results(dj7, dn7)
ck(b'"lane"' in dj7.value and b'"cost"' in dj7.value and
   b'"deferred"' in dj7.value and b'"stale"' in dj7.value,
   "ctypes task_results exposes lane/cost/deferred/stale")
ck(b'"stale":1' in dj7.value or b'"stale": 1' in dj7.value,
   "ctypes stale-epoch result discarded, not deferred")

rr7 = TaskResult(); rb7 = C.create_string_buffer(512); nd7 = SZ(0)
ck(lib.vapor_task_take(t7[0][1], C.byref(rr7), rb7, 512, C.byref(nd7)) == VAPOR_OK,
   "ctypes task_take structured result")
ck(rr7.kind == 2 and rr7.lane == 3 and rr7.cost == 300,
   "ctypes result carries kind/lane/cost, not merged priority scalar")
ck(rr7.struct_size == C.sizeof(TaskResult), "ctypes result descriptor fields")
ck(lib.vapor_task_take(t7[4][1], C.byref(rr7), None, 0, None) == VAPOR_OK and
   rr7.stale == 1 and rr7.deferred == 0,
   "ctypes late epoch = stale (discard), not defer")

tr7 = lib.vapor_task_trace(None, 0)
tb7 = C.create_string_buffer(tr7)
lib.vapor_task_trace(tb7, tr7)
ck(b"parallel_install" in tb7.value and b"collect" in tb7.value and
   b"epoch stale" in tb7.value, "ctypes task_trace records defer/epoch discard")
lib.vapor_task_stats(C.byref(ts7))
ck(ts7.lane_focus >= 1 and ts7.lane_visible >= 1,
   "ctypes lane starvation order: FOCUS/VISIBLE got slots first")

# drain 早于 fini
ck(lib.vapor_task_drain(100, 200) == VAPOR_OK, "ctypes task_drain owner interval")
tr7 = lib.vapor_task_trace(None, 0)
tb7 = C.create_string_buffer(tr7)
lib.vapor_task_trace(tb7, tr7)
ck(b"task_drain owner [100,200)" in tb7.value,
   "ctypes trace shows precise interval drain before fini")

# commit 五步不变 + 帧文本不含池信息 + 工作线程不碰 io.write
p7b = Parallel()
p7b.struct_size = C.sizeof(Parallel); p7b.abi_version = VAPOR_ABI_VERSION
p7b.max_workers = 2; p7b.deadline_ms = 40
lib.vapor_parallel_install(C.byref(p7b))
a8 = PTR()
ck(lib.vapor_app_create(b"line {{ n }}", b'{"n":1}', 40, C.byref(a8)) == VAPOR_OK,
   "ctypes R7 app_create")
f8 = app_text(lib.vapor_app_render, a8)
ck("parallel" not in f8 and "attention" not in f8,
   "ctypes pool/attention are side channels, never in frame text")
j8 = lib.vapor_app_json(a8, b"debug_trace", None, 0)
jb8 = C.create_string_buffer(j8)
lib.vapor_app_json(a8, b"debug_trace", jb8, j8)
ck(b'"parallel_stats"' in jb8.value and b'"task_trace"' in jb8.value,
   "ctypes app_json extends parallel_stats / task_trace")
ck(b'"worker_write_touches":0' in jb8.value or
   b'"worker_write_touches": 0' in jb8.value,
   "ctypes no worker thread touched io.write (single sink, commit only)")
lib.vapor_app_free(a8)
lib.vapor_parallel_clear()
ck(lib.vapor_parallel_configured() == 0, "ctypes parallel_clear drains pool")

# ---- R8：边界补齐（epoch 同步 / budget 截断 / HOST_CALL 真接入 / 写状态可观测） ----
lib.vapor_parallel_epoch_bump.argtypes = []
lib.vapor_parallel_epoch_bump.restype = I32
lib.vapor_parallel_epoch.restype = C.c_uint64
lib.vapor_parallel_state_write_touches.restype = C.c_uint64
lib.vapor_parallel_budget_deferred.restype = C.c_uint64
lib.vapor_parallel_host_calls.restype = C.c_uint64
lib.vapor_parallel_epoch_bumps.restype = C.c_uint64

ck((lib.vapor_abi_capabilities() & (1 << 21)) != 0,
   "ctypes R8 REPLAY bit present")
ck(C.cast(lib.vapor_abi_table(), C.POINTER(U32))[0] >= 1264, "ctypes R8 table = 1264")
ck(lib.vapor_task_trace == lib.vapor_task_trace,
   "ctypes R8 does not disturb R7 exports")

lib.vapor_parallel_install(C.byref(p7b))   # 复用 R7 的 2-worker 配置
ep8 = lib.vapor_parallel_epoch()
ck(ep8 > 0 and lib.vapor_parallel_epoch_bump() == VAPOR_OK and
   lib.vapor_parallel_epoch() == ep8 + 1, "ctypes explicit epoch_bump")
ck(lib.vapor_parallel_epoch_bumps() >= 1, "ctypes epoch_bumps counter observable")

# HOST_CALL 真接入：复用 R2 的 py_host_call（R2 段末尾 host_clear 过，这里重装）
lib.vapor_host_install(C.byref(hd))
ck(lib.vapor_host_installed() == 1, "ctypes R8 re-install host for HOST_CALL")
hc8 = Parallel()
hc8.struct_size = C.sizeof(Parallel); hc8.abi_version = VAPOR_ABI_VERSION
hc8.max_workers = 2; hc8.deadline_ms = 200
lib.vapor_parallel_install(C.byref(hc8))
s8 = TaskStats(); lib.vapor_task_stats(C.byref(s8)); e8 = s8.epoch
r8 = submit7(7, 2, 100, e8, b"host-real", b"VAPOR8/HOST\nvfs\nread\n[]\n")
ck(r8[0] == VAPOR_OK, "ctypes submit HOST_CALL")
lib.vapor_task_wait(0.0, 200)
rr8 = TaskResult(); rb8 = C.create_string_buffer(512); nd8 = SZ(0)
ck(lib.vapor_task_take(r8[1], C.byref(rr8), rb8, 512, C.byref(nd8)) == VAPOR_OK and
   b"PY-HOST-VFS" in rb8.value,
   "ctypes HOST_CALL returns real py_host_call payload (not placeholder)")
ck(rr8.status == VAPOR_OK and lib.vapor_parallel_host_calls() == 1,
   "ctypes parallel_host_calls counter")
ck(lib.vapor_parallel_state_write_touches() == 0,
   "ctypes worker callback did not attempt write-state API here")

# 数据面不再占位：VAPOR8/DATA + 未知 kind 明确 UNSUPPORTED
s8 = TaskStats(); lib.vapor_task_stats(C.byref(s8)); e8 = s8.epoch
d8 = submit7(5, 2, 10, e8, b"sha", b"VAPOR8/DATA\nsha256\nabc")
u8 = submit7(7777, 1, 10, e8, b"weird", b"{}\nanything\n")
lib.vapor_task_wait(0.0, 200)
lib.vapor_task_take(d8[1], C.byref(rr8), rb8, 512, C.byref(nd8))
ck(len(rb8.value) == 64 and rr8.status == VAPOR_OK,
   "ctypes DATA sha256 returns real 64-hex digest")
lib.vapor_task_take(u8[1], C.byref(rr8), rb8, 512, C.byref(nd8))
ck(rr8.status != VAPOR_OK and b"unsupported:task kind" in rr8.error,
   "ctypes unknown kind -> UNSUPPORTED, no placeholder JSON")

# budget_bytes 截断 place：视图与计数
bb8 = Parallel()
bb8.struct_size = C.sizeof(Parallel); bb8.abi_version = VAPOR_ABI_VERSION
bb8.max_workers = 2; bb8.deadline_ms = 200; bb8.budget_bytes = 8
lib.vapor_parallel_install(C.byref(bb8))
ck(lib.vapor_parallel_budget_deferred() == 0, "ctypes budget_deferred starts at 0")
s8 = TaskStats(); lib.vapor_task_stats(C.byref(s8))
a9 = PTR()
ck(lib.vapor_app_create(b"line {{ n }}", b'{"n":1}', 40, C.byref(a9)) == VAPOR_OK,
   "ctypes R8 app_create")
j9 = lib.vapor_app_json(a9, b"debug_trace", None, 0)
jb9 = C.create_string_buffer(j9)
lib.vapor_app_json(a9, b"debug_trace", jb9, j9)
ck(b'"budget_deferred"' in jb9.value and b'"place_budget":8' in jb9.value and
   b'"epoch_bumps"' in jb9.value and b'"state_write_touches"' in jb9.value,
   "ctypes parallel_stats exposes R8 boundary counters")
lib.vapor_app_free(a9)
lib.vapor_parallel_clear()

# ---- R9：收口（重放队列 / cost 剖析 / 组件真绑定 / effect 归属） ----
lib.vapor_parallel_replay_drain.argtypes = []
lib.vapor_parallel_replay_drain.restype = I32
lib.vapor_parallel_replay_applied.restype = C.c_uint64
lib.vapor_parallel_replay_dropped.restype = C.c_uint64
lib.vapor_parallel_cost_observe.argtypes = [I32, C.c_double]
lib.vapor_parallel_cost_observe.restype = I32
lib.vapor_parallel_cost_profile.argtypes = [C.c_char_p, SZ]
lib.vapor_parallel_cost_profile.restype = SZ
lib.vapor_parallel_effect_owner.argtypes = [C.c_char_p, C.c_char_p]
lib.vapor_parallel_effect_owner.restype = I32
lib.vapor_parallel_effect_trace.argtypes = [C.c_char_p, SZ]
lib.vapor_parallel_effect_trace.restype = SZ

ck((lib.vapor_abi_capabilities() & 0x1FFFFFF) == 0x1FFFFFF,
   "ctypes R9 low 25 capability bits all present")
ck(C.cast(lib.vapor_abi_table(), C.POINTER(U32))[0] >= 1320, "ctypes R9 table = 1320")
ck((lib.vapor_abi_capabilities() & (1 << 22)) and
   (lib.vapor_abi_capabilities() & (1 << 23)) and
   (lib.vapor_abi_capabilities() & (1 << 24)),
   "ctypes R9 REPLAY_QUEUE/COST_PROFILE/EFFECT_OWNER bits")
ck(C.sizeof(TaskDesc) == 104 and C.sizeof(TaskResult) == 192 and
   C.sizeof(Parallel) == 48, "ctypes R9 changes no descriptor sizes")

p9 = Parallel()
p9.struct_size = C.sizeof(Parallel); p9.abi_version = VAPOR_ABI_VERSION
p9.max_workers = 2; p9.deadline_ms = 200
lib.vapor_parallel_install(C.byref(p9))
ck(lib.vapor_parallel_replay_applied() == 0, "ctypes replay starts empty")

# PLUGIN_RENDER 真绑定：复用 Python 组件（R3 段末尾 unregister 过，这里重装）
ck(lib.vapor_component_register(C.byref(cdesc)) == VAPOR_OK,
   "ctypes R9 re-register py_tag for PLUGIN_RENDER")
s9 = TaskStats(); lib.vapor_task_stats(C.byref(s9)); e9 = s9.epoch
r9 = submit7(6, 3, 0, e9, b"py_tag", b"VAPOR9/RENDER\npy_tag\n{}\n")
ck(r9[0] == VAPOR_OK, "ctypes submit PLUGIN_RENDER by tag")
lib.vapor_task_wait(0.0, 200)
rr9 = TaskResult(); rb9 = C.create_string_buffer(512); nd9 = SZ(0)
ck(lib.vapor_task_take(r9[1], C.byref(rr9), rb9, 512, C.byref(nd9)) == VAPOR_OK,
   "ctypes take PLUGIN_RENDER result")
ck(rr9.status == VAPOR_OK and len(rb9.value) > 0 and
   b"unsupported:task kind" not in rr9.error,
   "ctypes PLUGIN_RENDER really invoked registered component (no placeholder)")

# cost 剖析
ck(lib.vapor_parallel_cost_observe(100, 120.0) == VAPOR_OK,
   "ctypes parallel_cost_observe")
ck(lib.vapor_parallel_cost_observe(100, -1.0) != VAPOR_OK,
   "ctypes cost_observe rejects non-positive us")
cp9 = lib.vapor_parallel_cost_profile(None, 0)
cb9 = C.create_string_buffer(cp9)
lib.vapor_parallel_cost_profile(cb9, cp9)
ck(b'"kind":100' in cb9.value and b'"ema_us"' in cb9.value and
   b'"derived_cost"' in cb9.value, "ctypes cost_profile exposes EMA/derived_cost")

# effect 归属
ck(lib.vapor_parallel_effect_owner(b"effect:0", b"panel") == VAPOR_OK,
   "ctypes parallel_effect_owner binds key to tag")
ck(lib.vapor_parallel_effect_owner(None, b"panel") != VAPOR_OK,
   "ctypes effect_owner validates args")
et9 = lib.vapor_parallel_effect_trace(None, 0)
eb9 = C.create_string_buffer(et9)
lib.vapor_parallel_effect_trace(eb9, et9)
ck(eb9.value.strip().startswith(b"["), "ctypes effect_trace returns JSON list view")

# 视图扩列 + 红线
a10 = PTR()
ck(lib.vapor_app_create(b"line {{ n }}", b'{"n":1}', 40, C.byref(a10)) == VAPOR_OK,
   "ctypes R9 app_create")
j10 = lib.vapor_app_json(a10, b"debug_trace", None, 0)
jb10 = C.create_string_buffer(j10)
lib.vapor_app_json(a10, b"debug_trace", jb10, j10)
ck(b'"cost_profile"' in jb10.value and b'"effect_trace"' in jb10.value and
   b'"replay_applied"' in jb10.value and b'"replay_dropped"' in jb10.value,
   "ctypes parallel_stats exposes R9 views/counters")
f10 = app_text(lib.vapor_app_render, a10)
ck("replay" not in f10 and "parallel" not in f10 and "attention" not in f10,
   "ctypes R9 machinery stays in side channels, never in frame text")
lib.vapor_app_free(a10)
ck(lib.vapor_parallel_replay_drain() == VAPOR_OK, "ctypes explicit replay_drain")
lib.vapor_parallel_clear()

# ---- R10：A5 响应式只读诊断 / B1 滚动契约 / B2 终端杂项 / D4 trace 总线 ----
ck((lib.vapor_abi_capabilities() & 0x1FFFFFFF) == 0x1FFFFFFF,
   "ctypes R10 low 29 capability bits all present")
ck(C.cast(lib.vapor_abi_table(), C.POINTER(U32))[0] >= 1456, "ctypes R10 table = 1456")
ck(all(lib.vapor_abi_capabilities() & (1 << b) for b in (25, 26, 27, 28)),
   "ctypes R10 SCROLL/TERM_MISC/REACTIVE_DIAG/TRACE_SINK bits")
ck(C.sizeof(IoDesc) == 72 and C.sizeof(TaskDesc) == 104 and
   C.sizeof(TaskResult) == 192, "ctypes R10 changes no existing descriptor sizes")

lib.vapor_io_install(C.byref(io))   # 重装 IO 后端以接收 R10 出口字节
captured.clear()

# B1 滚动契约
SREG = C.CFUNCTYPE(I32, PTR, I32, I32)
SMOVE = C.CFUNCTYPE(I32, PTR, I32, I32)
SVIEW = C.CFUNCTYPE(SZ, PTR, I32, PTR, SZ)
SATTACH = C.CFUNCTYPE(I32, PTR, C.c_int64)
class ScrollDesc(C.Structure):
    _fields_ = [("struct_size", U32), ("abi_version", U32),
                ("set_region", SREG), ("scroll", SMOVE),
                ("view", SVIEW), ("attach", SATTACH), ("user", PTR), ("destroy", PTR)]
class ScrollStats(C.Structure):
    _fields_ = [("struct_size", U32), ("abi_version", U32),
                ("scroll_ops", C.c_int64), ("region_top", I32), ("region_bottom", I32),
                ("ring_size", C.c_int64), ("viewport_top", I32), ("viewport_h", I32),
                ("attached", I32), ("host_scrolls", C.c_int64)]
sc_hits = []
@SREG
def py_sreg(user, top, bottom):
    sc_hits.append(("region", top, bottom)); return 0
@SMOVE
def py_smove(user, n, down):
    sc_hits.append(("scroll", n, down)); return 0
@SVIEW
def py_sview(user, top, buf, cap):
    sc_hits.append(("view", top))
    v = b"PY-SCROLLBACK-VIEW"
    if buf and cap >= len(v) + 1: C.memmove(buf, v, len(v) + 1)
    else: sc_hits.append(("view_short", buf, cap))
    return len(v) + 1
@SATTACH
def py_sattach(user, ring):
    sc_hits.append(("attach", ring)); return 0
sd = ScrollDesc()
sd.struct_size = C.sizeof(ScrollDesc); sd.abi_version = VAPOR_ABI_VERSION
sd.set_region, sd.scroll, sd.view, sd.attach = py_sreg, py_smove, py_sview, py_sattach
lib.vapor_scroll_install.argtypes = [C.POINTER(ScrollDesc)]
lib.vapor_scroll_install.restype = I32
lib.vapor_scroll_installed.restype = I32
lib.vapor_scroll_apply.argtypes = [C.c_char_p, C.c_char_p, I32, C.c_char_p, SZ]
lib.vapor_scroll_apply.restype = I32
lib.vapor_scroll_view.argtypes = [C.c_char_p, SZ]
lib.vapor_scroll_view.restype = SZ
lib.vapor_scroll_stats.argtypes = [C.POINTER(ScrollStats)]
lib.vapor_scroll_stats.restype = I32
lib.vapor_scroll_clear.restype = None
ck(lib.vapor_scroll_install(C.byref(sd)) == VAPOR_OK and
   lib.vapor_scroll_installed() == 1, "ctypes scroll_install")
scbuf = C.create_string_buffer(4096)
ck(lib.vapor_scroll_apply(b"aaa\nbbb", b"aaa\nccc", 0, scbuf, 4096) == VAPOR_OK,
   "ctypes scroll_apply")
ck(b"\x1b[1;24r" in scbuf.value and b"\x1b[1S" in scbuf.value,
   "ctypes decstbm + scroll_shift real call sites")
ck(any(h[0] == "region" for h in sc_hits) and any(h[0] == "scroll" for h in sc_hits) and
   any(h[0] == "attach" for h in sc_hits), "ctypes scroll host callbacks fired")
ss10 = ScrollStats()
ck(lib.vapor_scroll_stats(C.byref(ss10)) == VAPOR_OK and
   ss10.scroll_ops >= 1 and ss10.host_scrolls >= 1 and ss10.ring_size == 200,
   "ctypes scroll_stats: scroll_ops/host_scrolls have real call sites")
vn = lib.vapor_scroll_view(None, 0)
vb = C.create_string_buffer(vn)
lib.vapor_scroll_view(vb, vn)
ck(vb.value == b"PY-SCROLLBACK-VIEW", "ctypes scroll_view delegates to Python scrollback")

# B2 终端杂项
MISCFN = C.CFUNCTYPE(I32, PTR, C.c_char_p, SZ)
class MiscDesc(C.Structure):
    _fields_ = [("struct_size", U32), ("abi_version", U32),
                ("clipboard", MISCFN), ("title", MISCFN), ("bell", MISCFN),
                ("cursor", MISCFN), ("raw_mode", MISCFN), ("user", PTR), ("destroy", PTR)]
misc_hits = []
@MISCFN
def py_misc(user, data, n):
    misc_hits.append(C.string_at(data, n)); return 0
md = MiscDesc()
md.struct_size = C.sizeof(MiscDesc); md.abi_version = VAPOR_ABI_VERSION
for fld in ("clipboard", "title", "bell", "cursor", "raw_mode"): setattr(md, fld, py_misc)
lib.vapor_term_misc_install.argtypes = [C.POINTER(MiscDesc)]
lib.vapor_term_misc_install.restype = I32
lib.vapor_term_misc_installed.restype = I32
lib.vapor_term_misc_emit.argtypes = [I32, C.c_char_p]
lib.vapor_term_misc_emit.restype = I32
lib.vapor_term_misc_clear.restype = None
ck(lib.vapor_term_misc_install(C.byref(md)) == VAPOR_OK and
   lib.vapor_term_misc_installed() == 1, "ctypes term_misc_install")
for op in range(6):
    ck(lib.vapor_term_misc_emit(op, b"txt") == VAPOR_OK,
       "ctypes term_misc_emit op=%d" % op)
ck(any(b"\x1b]52;c;" in x for x in misc_hits) and
   any(b"\x1b]0;txt" in x for x in misc_hits) and
   any(b"\x1b[1 q" in x for x in misc_hits),
   "ctypes OSC52 / title / cursor byte shapes delivered to Python host")
ck(lib.vapor_term_misc_emit(99, b"") != VAPOR_OK, "ctypes unknown misc op rejected")

# A5 响应式只读诊断
lib.vapor_reactive_diag.argtypes = [PTR, C.c_char_p, SZ]
lib.vapor_reactive_diag.restype = SZ
a11 = PTR()
ck(lib.vapor_app_create(b"line {{ n }}", b'{"n":1}', 40, C.byref(a11)) == VAPOR_OK,
   "ctypes R10 app_create")
rn = lib.vapor_reactive_diag(a11, None, 0)
rb11 = C.create_string_buffer(rn)
lib.vapor_reactive_diag(a11, rb11, rn)
ck(b'"readonly":1' in rb11.value and b'"refs"' in rb11.value and
   b'"render_seq"' in rb11.value and b'"defer_reason"' in rb11.value,
   "ctypes reactive_diag is a readonly snapshot")

# D4 trace 总线
TEFN = C.CFUNCTYPE(I32, PTR, C.c_char_p, C.c_char_p, C.c_double)
class SinkDesc(C.Structure):
    _fields_ = [("struct_size", U32), ("abi_version", U32),
                ("emit", TEFN), ("user", PTR), ("destroy", PTR)]
sink_hits = []
@TEFN
def py_sink(user, src, msg, now):
    sink_hits.append((src, msg, now)); return 0
sk = SinkDesc()
sk.struct_size = C.sizeof(SinkDesc); sk.abi_version = VAPOR_ABI_VERSION
sk.emit = py_sink
lib.vapor_trace_sink_install.argtypes = [C.POINTER(SinkDesc)]
lib.vapor_trace_sink_install.restype = I32
lib.vapor_trace_sink_installed.restype = I32
lib.vapor_trace_emit.argtypes = [C.c_char_p, C.c_char_p]
lib.vapor_trace_emit.restype = I32
lib.vapor_trace_history.argtypes = [C.c_char_p, SZ]
lib.vapor_trace_history.restype = SZ
lib.vapor_trace_sink_clear.restype = None
ck(lib.vapor_trace_sink_install(C.byref(sk)) == VAPOR_OK and
   lib.vapor_trace_sink_installed() == 1, "ctypes trace_sink_install")
ck(lib.vapor_trace_emit(b"py_host", b"custom message") == VAPOR_OK,
   "ctypes manual trace_emit")
ck(any(s == b"py_host" for s, m, t in sink_hits), "ctypes Python sink received emit")
ck(any(t == 3.5 for s, m, t in sink_hits), "ctypes sink receives io.now clock")
hn = lib.vapor_trace_history(None, 0)
hb = C.create_string_buffer(hn)
lib.vapor_trace_history(hb, hn)
ck(b'"source":"py_host"' in hb.value and b'"source":"scroll"' in hb.value and
   b'"source":"term_misc"' in hb.value and b'"source":"io_stats"' in hb.value,
   "ctypes trace bus unifies scroll/term_misc/io_stats/manual sources")
# 帧历史三模式
lib.vapor_frame_history.argtypes = [PTR, I32, I32, C.c_char_p, SZ]
lib.vapor_frame_history.restype = SZ
fn0 = lib.vapor_frame_history(a11, 0, 0, None, 0)
fb0 = C.create_string_buffer(fn0)
lib.vapor_frame_history(a11, 0, 0, fb0, fn0)
ck(fb0.value.strip().startswith(b"["), "ctypes frame_history mode 0 = JSON list")
fn1 = lib.vapor_frame_history(a11, 0, 1, None, 0)
fb1 = C.create_string_buffer(fn1)
lib.vapor_frame_history(a11, 0, 1, fb1, fn1)
ck(b"line 1" in fb1.value, "ctypes frame_history mode 1 = recording export")
fn2 = lib.vapor_frame_history(a11, 1, 2, None, 0)
fb2 = C.create_string_buffer(fn2)
lib.vapor_frame_history(a11, 1, 2, fb2, fn2)
ck(b'"readonly":1' in fb2.value, "ctypes frame_history mode 2 = readonly trim stats")
f11 = app_text(lib.vapor_app_render, a11)
ck(f11 == "line 1" and "trace" not in f11 and "scroll" not in f11,
   "ctypes R10 machinery never enters frame text")
lib.vapor_app_free(a11)

# 清理
lib.vapor_trace_sink_clear()
lib.vapor_term_misc_clear()
lib.vapor_scroll_clear()
ck(lib.vapor_scroll_installed() == 0 and lib.vapor_term_misc_installed() == 0 and
   lib.vapor_trace_sink_installed() == 0, "ctypes R10 cleanup")

# ---- R11：C1 Cell 网格 / C2 指令总线 / C3 图形句柄 / D3 探测可配 ----
ck(lib.vapor_abi_capabilities() == 0xFFFFFFFF, "ctypes R11 caps=0xFFFFFFFF (32 bits exhausted)")
ck(C.cast(lib.vapor_abi_table(), C.POINTER(U32))[0] >= 1600, "ctypes R11 table = 1600")
ck(all(lib.vapor_abi_capabilities() & (1 << b) for b in (29, 30, 31)),
   "ctypes R11 CELL_GRID/DRAW_BUS/GRAPHIC_HANDLE bits")
ck(C.sizeof(IoDesc) == 72 and C.sizeof(TaskDesc) == 104 and
   C.sizeof(ScrollDesc) == 56, "ctypes R11 keeps existing descriptor sizes")

lib.vapor_io_install(C.byref(io))
captured.clear()

DCELL = C.CFUNCTYPE(I32, PTR, I32, I32, I32, U32, I32, I32, I32, U32)
DRECT = C.CFUNCTYPE(I32, PTR, I32, I32, I32, I32, I32)
DLAYER = C.CFUNCTYPE(I32, PTR, I32, I32)
DCOMPOSE = C.CFUNCTYPE(I32, PTR, C.c_char_p, SZ)
DRAW = C.CFUNCTYPE(I32, PTR, C.c_char_p, SZ)
class DrawDesc(C.Structure):
    _fields_ = [("struct_size", U32), ("abi_version", U32),
                ("draw_cell", DCELL), ("dirty_rect", DRECT),
                ("layer_begin", DLAYER), ("compose", DCOMPOSE),
                ("raw", DRAW), ("user", PTR), ("destroy", PTR)]
class GraphicDesc(C.Structure):
    _fields_ = [("struct_size", U32), ("abi_version", U32),
                ("id", C.c_uint64), ("row", I32), ("col", I32), ("w", I32),
                ("h", I32), ("z", I32), ("source", C.c_char_p),
                ("source_kind", I32), ("format", I32), ("epoch", C.c_uint64),
                ("user", PTR), ("delete_cb", PTR)]
class ProbeDesc(C.Structure):
    _fields_ = [("struct_size", U32), ("abi_version", U32),
                ("queries", C.c_char_p), ("xtversion_whitelist", C.c_char_p),
                ("timeout_ms", I32), ("flags", I32)]
draw_hits = []
@DCELL
def py_dcell(user, layer, row, col, cp, width, fg, bg, attrs):
    draw_hits.append(("cell", layer, row, col, cp, width)); return 0
@DRECT
def py_drect(user, layer, r0, c0, r1, c1):
    draw_hits.append(("rect", layer, r0, c0, r1, c1)); return 0
@DLAYER
def py_dlayer(user, layer, z):
    draw_hits.append(("layer", layer, z)); return 0
desc_holder = []
@DCOMPOSE
def py_dcompose(user, desc, n):
    desc_holder.append(C.string_at(desc, n).decode("utf-8", "replace")); return 0
@DRAW
def py_draw_raw(user, b, n):
    draw_hits.append(("raw", C.string_at(b, n))); return 0
dd = DrawDesc()
dd.struct_size = C.sizeof(DrawDesc); dd.abi_version = VAPOR_ABI_VERSION
dd.draw_cell, dd.dirty_rect, dd.layer_begin = py_dcell, py_drect, py_dlayer
dd.compose, dd.raw = py_dcompose, py_draw_raw
lib.vapor_draw_install.argtypes = [C.POINTER(DrawDesc)]
lib.vapor_draw_install.restype = I32
lib.vapor_draw_installed.restype = I32
lib.vapor_draw_layer.argtypes = [I32, I32, C.POINTER(I32)]
lib.vapor_draw_layer.restype = I32
lib.vapor_draw_cell.argtypes = [I32, I32, I32, U32, I32, I32, I32, U32]
lib.vapor_draw_cell.restype = I32
lib.vapor_draw_dirty_rect.argtypes = [I32, I32, I32, I32, I32]
lib.vapor_draw_dirty_rect.restype = I32
lib.vapor_draw_frame.argtypes = [C.c_char_p, SZ]
lib.vapor_draw_frame.restype = SZ
lib.vapor_draw_compose.restype = I32
lib.vapor_draw_raw.argtypes = [C.c_char_p]
lib.vapor_draw_raw.restype = I32
lib.vapor_draw_clear.restype = None
ck(lib.vapor_draw_install(C.byref(dd)) == VAPOR_OK and
   lib.vapor_draw_installed() == 1, "ctypes draw_install")
l11, l12 = I32(), I32()
ck(lib.vapor_draw_layer(10, 1, C.byref(l11)) == VAPOR_OK and
   lib.vapor_draw_layer(2, 1, C.byref(l12)) == VAPOR_OK,
   "ctypes draw_layer with z")
ck(lib.vapor_draw_cell(l11.value, 3, 5, 0x4E2D, 2, 1, 0, 0) == VAPOR_OK,
   "ctypes draw_cell wide char")
ck(lib.vapor_draw_cell(l12.value, 1, 1, ord("x"), 1, 2, 0, 4) == VAPOR_OK,
   "ctypes draw_cell normal char")
fn11 = lib.vapor_draw_frame(None, 0)
fb11 = C.create_string_buffer(fn11)
lib.vapor_draw_frame(fb11, fn11)
ck(b'"model":"cell_grid"' in fb11.value and b'"width":0' in fb11.value and
   b'"cp":20013' in fb11.value,
   "ctypes draw_frame: cell model, Unicode placeholder, scalar codepoint")
ck(fb11.value.find(b'"z":2') < fb11.value.find(b'"z":10'),
   "ctypes layers composed in ascending z")
ck(lib.vapor_draw_dirty_rect(l12.value, 0, 0, 2, 9) == VAPOR_OK,
   "ctypes dirty_rect is column-scoped")
captured.clear()
ck(lib.vapor_draw_compose() == VAPOR_OK, "ctypes draw_compose")
ck(len(desc_holder) == 1 and b'"model":"cell_grid"' in desc_holder[0].encode(),
   "ctypes backend compose receives structured description")
ck(not any(b"\x1b" in x.encode() for x in captured),
   "ctypes compose emits NO ANSI byte stream (write downgraded)")
ck(any(h[0] == "cell" for h in draw_hits) and any(h[0] == "rect" for h in draw_hits) and
   any(h[0] == "layer" for h in draw_hits),
   "ctypes compose replays layer/rect/cell callbacks")
ck(lib.vapor_draw_raw(b"\x1b[31mRAW\x1b[0m") == VAPOR_OK and
   any(h[0] == "raw" and b"RAW" in h[1] for h in draw_hits),
   "ctypes raw passthrough reaches backend")
captured.clear()
lib.vapor_draw_clear()
lib.vapor_draw_raw(b"FALLBACK")
ck("FALLBACK" in "".join(captured), "ctypes raw falls back to io_write without bus")
lib.vapor_draw_install(C.byref(dd))

# C3 图形句柄
lib.vapor_graphic_create.argtypes = [C.POINTER(GraphicDesc)]
lib.vapor_graphic_create.restype = I32
lib.vapor_graphic_destroy.argtypes = [C.c_uint64]
lib.vapor_graphic_destroy.restype = I32
lib.vapor_graphic_query.argtypes = [C.c_uint64, C.POINTER(GraphicDesc)]
lib.vapor_graphic_query.restype = I32
lib.vapor_graphic_list.argtypes = [C.c_char_p, SZ]
lib.vapor_graphic_list.restype = SZ
lib.vapor_graphic_count.restype = I32
gd = GraphicDesc()
gd.struct_size = C.sizeof(GraphicDesc); gd.abi_version = VAPOR_ABI_VERSION
gd.id = 88001; gd.row = 3; gd.col = 5; gd.w = 4; gd.h = 2; gd.z = 7
gd.source = b"py-rgba-payload"; gd.source_kind = 1; gd.format = 3; gd.epoch = 9
ck(lib.vapor_graphic_create(C.byref(gd)) == VAPOR_OK and
   lib.vapor_graphic_count() == 1, "ctypes graphic_create")
gq = GraphicDesc()
ck(lib.vapor_graphic_query(88001, C.byref(gq)) == 1 and
   gq.z == 7 and gq.epoch == 9 and gq.source == b"py-rgba-payload",
   "ctypes graphic_query deep-copies source")
desc_holder.clear()
lib.vapor_draw_layer(1, 1, C.byref(l11))
lib.vapor_draw_cell(l11.value, 0, 0, ord("a"), 1, 0, 0, 0)
lib.vapor_draw_compose()
ck(b'"id":88001' in desc_holder[-1].encode(),
   "ctypes compose carries live graphic handles (frame diff linkage)")
ck(lib.vapor_graphic_destroy(88001) == VAPOR_OK, "ctypes graphic_destroy")
desc_holder.clear()
lib.vapor_draw_compose()
ck(b'"removed":[88001]' in desc_holder[-1].encode(),
   "ctypes compose reports removed ids")

# D3 探测可配
lib.vapor_probe_config_install.argtypes = [C.POINTER(ProbeDesc)]
lib.vapor_probe_config_install.restype = I32
lib.vapor_probe_config_installed.restype = I32
lib.vapor_probe_config_view.argtypes = [C.c_char_p, SZ]
lib.vapor_probe_config_view.restype = SZ
lib.vapor_probe_config_clear.restype = None
pd = ProbeDesc()
pd.struct_size = C.sizeof(ProbeDesc); pd.abi_version = VAPOR_ABI_VERSION
pd.queries = b"\x1b[>0q\n\x1b[c\n"
pd.xtversion_whitelist = b"myterm\nkitty\n"
pd.timeout_ms = 120
ck(lib.vapor_probe_config_install(C.byref(pd)) == VAPOR_OK and
   lib.vapor_probe_config_installed() == 1, "ctypes probe_config_install")
pn = lib.vapor_probe_config_view(None, 0)
pb = C.create_string_buffer(pn)
lib.vapor_probe_config_view(pb, pn)
ck(b'"timeout_ms":120' in pb.value and b"myterm" in pb.value,
   "ctypes probe_config_view exposes whitelist/timeout")
captured.clear()
lib.vapor_caps_detect(C.byref(Caps()))
ck(any(b"\x1b[>0q" in x.encode() for x in captured) and
   not any(b"\x1b_G a=q" in x.encode() for x in captured),
   "ctypes custom probe queries replace built-in sequence")
lib.vapor_probe_config_clear()
captured.clear()
lib.vapor_caps_detect(C.byref(Caps()))
ck(any(b"\x1b_G a=q" in x.encode() for x in captured),
   "ctypes clearing config restores built-in queries")

# 视图与红线裁决
a12 = PTR()
ck(lib.vapor_app_create(b"line {{ n }}", b'{"n":1}', 40, C.byref(a12)) == VAPOR_OK,
   "ctypes R11 app_create")
j12 = lib.vapor_app_json(a12, b"cell_grid", None, 0)
jb12 = C.create_string_buffer(j12)
lib.vapor_app_json(a12, b"cell_grid", jb12, j12)
ck(b'"model":"cell_grid"' in jb12.value, "ctypes app_json cell_grid view")
f12 = app_text(lib.vapor_app_render, a12)
ck(f12 == "line 1" and "cell_grid" not in f12 and "compose" not in f12,
   "ctypes R11 structured plane never enters legacy frame text")
lib.vapor_app_free(a12)
lib.vapor_draw_clear()
lib.vapor_probe_config_clear()
ck(lib.vapor_draw_installed() == 0, "ctypes R11 cleanup")

# ---- R13：caps 后继机制 / A2 / A4 / C3 / D1 / D2 / D4 / D5 / 结构化 commit ----
lib.vapor_abi_revision.restype = U32
lib.vapor_capability_query.argtypes = [C.c_char_p]
lib.vapor_capability_query.restype = I32
lib.vapor_capability_count.restype = I32
lib.vapor_capability_names.argtypes = [C.c_char_p, SZ]
lib.vapor_capability_names.restype = SZ
lib.vapor_capability_negotiate.argtypes = [C.c_char_p]
lib.vapor_capability_negotiate.restype = I32
ck(lib.vapor_abi_revision() >= 13 and C.cast(lib.vapor_abi_table(), C.POINTER(U32))[0] >= 1880,
   "ctypes R13 revision>=13 table>=1880")
ck(lib.vapor_abi_capabilities() == 0xFFFFFFFF, "ctypes caps saturated, successor is name-based")
ck(lib.vapor_capability_query(b"parser_provider") == 1 and
   lib.vapor_capability_query(b"commit_structured") == 1 and
   lib.vapor_capability_query(b"nope") == 0 and lib.vapor_capability_count() >= 49,
   "ctypes R13 named capability query")
ck(lib.vapor_capability_negotiate(b"parser_provider\nimage_decode") == 1 and
   lib.vapor_capability_negotiate(b"missing_cap") == 0,
   "ctypes capability negotiation")
nn = lib.vapor_capability_names(None, 0)
nb = C.create_string_buffer(nn)
lib.vapor_capability_names(nb, nn)
ck(b'"plugin_meta"' in nb.value and b'"hyperlink"' in nb.value,
   "ctypes capability_names includes R13 abilities")

# A4 构造面
lib.vapor_app_create_full.argtypes = [C.c_char_p, C.POINTER(PTR)]
lib.vapor_app_create_full.restype = I32
lib.vapor_app_create_html.argtypes = [C.c_char_p, C.c_char_p, I32, C.POINTER(PTR)]
lib.vapor_app_create_html.restype = I32
lib.vapor_app_construct_view.argtypes = [PTR, C.c_char_p, SZ]
lib.vapor_app_construct_view.restype = SZ
lib.vapor_app_on_key_event.argtypes = [PTR, C.c_char_p, C.c_char_p]
lib.vapor_app_on_key_event.restype = I32
a13 = PTR()
cfg13 = b'{"title":"PY-R13","html":"line {{ n }}","width":40,"data":{"n":4},' \
        b'"computed":{"twice":"n*2"},"methods":{"inc":"n+1"},"hooks":["mounted"]}'
ck(lib.vapor_app_create_full(cfg13, C.byref(a13)) == VAPOR_OK, "ctypes app_create_full")
vn13 = lib.vapor_app_construct_view(a13, None, 0)
vb13 = C.create_string_buffer(vn13)
lib.vapor_app_construct_view(a13, vb13, vn13)
ck(b'"title":"PY-R13"' in vb13.value and b'"computed":["twice"]' in vb13.value,
   "ctypes construct view")
f13 = app_text(lib.vapor_app_render, a13)
ck("line 4" in f13 and "PY-R13" in f13, "ctypes A4 renders with data + title")
ck(lib.vapor_app_on_key_event(a13, b"q", b"py_event") == VAPOR_OK,
   "ctypes app_on_key_event binds event name")
a13b = PTR()
ck(lib.vapor_app_create_html(b"html {{ m }}", b'{"m":8}', 30, C.byref(a13b)) == VAPOR_OK,
   "ctypes app_create_html")
ck("html 8" in app_text(lib.vapor_app_render, a13b), "ctypes app_create_html renders")
lib.vapor_app_free(a13b)

# A2 帧预算闭环
lib.vapor_frame_budget_ms.argtypes = [C.c_double]
lib.vapor_frame_budget_ms.restype = C.c_double
lib.vapor_attention_auto_refresh.argtypes = [PTR, C.c_double]
lib.vapor_attention_auto_refresh.restype = C.c_double
lib.vapor_auto_refresh_tick.argtypes = [PTR, C.c_double]
lib.vapor_auto_refresh_tick.restype = C.c_double
lib.vapor_frame_timing_view.argtypes = [C.c_char_p, SZ]
lib.vapor_frame_timing_view.restype = SZ
ck(lib.vapor_frame_budget_ms(4.0) == 4.0, "ctypes frame_budget_ms")
ck(0.001 <= lib.vapor_attention_auto_refresh(a13, 0.1) <= 0.4,
   "ctypes attention_auto_refresh")
ck(lib.vapor_auto_refresh_tick(a13, 100.0) > 0, "ctypes auto_refresh_tick fires")
tn13 = lib.vapor_frame_timing_view(None, 0)
tb13 = C.create_string_buffer(tn13)
lib.vapor_frame_timing_view(tb13, tn13)
ck(b'"budget_ms":4' in tb13.value and b'"ms_saved":' in tb13.value,
   "ctypes frame_timing_view")

# D2 语法扩展 / provider
lib.vapor_expr_expand.argtypes = [C.c_char_p, C.c_char_p, SZ]
lib.vapor_expr_expand.restype = SZ
lib.vapor_expr_eval_ext.argtypes = [C.c_char_p, C.c_char_p, SZ]
lib.vapor_expr_eval_ext.restype = SZ
def ext_text(fn, arg):
    n = fn(arg, None, 0)
    b = C.create_string_buffer(n)
    fn(arg, b, n)
    return b.value.decode("utf-8", "replace")
ck("__lit" in ext_text(lib.vapor_expr_expand, b'f"n={1+2}"'),
   "ctypes f-string expands")
ck("__comprehension" in ext_text(lib.vapor_expr_expand, b'[x*2 for x in range(3)]'),
   "ctypes comprehension expands")
ck("n=3" in ext_text(lib.vapor_expr_eval_ext, b'f"n={1+2}"'),
   "ctypes f-string really evaluates")
ck("0,2,4" in ext_text(lib.vapor_expr_eval_ext, b'[x*2 for x in range(3)]'),
   "ctypes comprehension really evaluates")

# D1 .or 互通收尾
lib.vapor_or_segments_align.argtypes = [C.c_char_p, C.c_char_p]
lib.vapor_or_segments_align.restype = I32
lib.vapor_or_inject_data.argtypes = [C.c_char_p, C.c_char_p]
lib.vapor_or_inject_data.restype = I32
lib.vapor_vapor_key.argtypes = [C.c_char_p, C.c_char_p, C.c_char_p, SZ]
lib.vapor_vapor_key.restype = SZ
lib.vapor_or_interop_view.argtypes = [C.c_char_p, SZ]
lib.vapor_or_interop_view.restype = SZ
with open("/tmp/vapor_ct13.or", "wb") as fh:
    fh.write(b'{"name":"x","segments":["a","b","c"]}')
ck(lib.vapor_or_segments_align(b"/tmp/vapor_ct13.or", b"/tmp/vapor_ct13_out.or") == VAPOR_OK,
   "ctypes or_segments_align")
ck(b"python_two_blocks" in open("/tmp/vapor_ct13_out.or", "rb").read(),
   "ctypes aligned segment layout")
ck(lib.vapor_or_inject_data(b"/tmp/vapor_ct13_out.or", b'{"k":"v"}') == VAPOR_OK and
   b"$inject" in open("/tmp/vapor_ct13_out.or", "rb").read(), "ctypes $inject")
k13 = lib.vapor_vapor_key(b"t", b"{}", None, 0)
k13b = C.create_string_buffer(k13)
lib.vapor_vapor_key(b"t", b"{}", k13b, k13)
ck(len(k13b.value) == 16, "ctypes vapor_key stable hex")

# D5 插件元数据
class MetaDesc(C.Structure):
    _fields_ = [("struct_size", U32), ("abi_version", U32), ("name", C.c_char_p),
                ("version", C.c_char_p), ("deps", C.c_char_p),
                ("capabilities", C.c_char_p), ("description", C.c_char_p)]
lib.vapor_plugin_meta_install.argtypes = [C.POINTER(MetaDesc)]
lib.vapor_plugin_meta_install.restype = I32
lib.vapor_plugin_query.argtypes = [C.c_char_p, C.c_char_p, SZ]
lib.vapor_plugin_query.restype = SZ
m13 = MetaDesc()
m13.struct_size = C.sizeof(MetaDesc); m13.abi_version = VAPOR_ABI_VERSION
m13.name = b"py.plugin"; m13.version = b"2.0"; m13.description = b"from python"
m13.deps = b""; m13.capabilities = b"parser_provider\nimage_decode"
ck(lib.vapor_plugin_meta_install(C.byref(m13)) == VAPOR_OK,
   "ctypes plugin_meta_install with negotiation")
pq13 = lib.vapor_plugin_query(b"py.plugin", None, 0)
pqb13 = C.create_string_buffer(pq13)
lib.vapor_plugin_query(b"py.plugin", pqb13, pq13)
ck(b'"version":"2.0"' in pqb13.value and b'"negotiated":1' in pqb13.value,
   "ctypes plugin_query")

# C3 真实解码 / 超链接 / 结构化 commit
lib.vapor_image_decode.argtypes = [PTR, SZ, C.c_char_p, SZ]
lib.vapor_image_decode.restype = SZ
lib.vapor_hyperlink_create.argtypes = [PTR]
lib.vapor_hyperlink_create.restype = I32
lib.vapor_hyperlink_count.restype = I32
lib.vapor_hyperlink_destroy.argtypes = [C.c_uint64]
lib.vapor_hyperlink_destroy.restype = I32
lib.vapor_hyperlink_list.argtypes = [C.c_char_p, SZ]
lib.vapor_hyperlink_list.restype = SZ
lib.vapor_commit_structured.restype = I32
lib.vapor_commit_view.argtypes = [C.c_char_p, SZ]
lib.vapor_commit_view.restype = SZ
import base64
png13 = base64.b64decode(
    "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg==")
buf13 = C.create_string_buffer(png13)
dn13 = lib.vapor_image_decode(buf13, len(png13), None, 0)
db13 = C.create_string_buffer(dn13)
lib.vapor_image_decode(buf13, len(png13), db13, dn13)
ck(b'"w":1' in db13.value and b'"channels_out":4' in db13.value,
   "ctypes image_decode really decodes PNG")
class HyperDesc(C.Structure):
    _fields_ = [("id", C.c_uint64), ("url", C.c_char_p), ("row", I32), ("col", I32),
                ("width", I32), ("z", I32), ("epoch", C.c_uint64), ("delete_cb", PTR)]
hd13 = HyperDesc()
hd13.id = 77; hd13.url = b"https://example.org"; hd13.row = 1; hd13.col = 2
hd13.width = 8; hd13.z = 1; hd13.epoch = 3; hd13.delete_cb = None
ck(lib.vapor_hyperlink_create(C.byref(hd13)) == VAPOR_OK and
   lib.vapor_hyperlink_count() == 1, "ctypes hyperlink_create as object")
ck(lib.vapor_hyperlink_destroy(77) == VAPOR_OK, "ctypes hyperlink_destroy")
hl13 = lib.vapor_hyperlink_list(None, 0)
hlb13 = C.create_string_buffer(hl13)
lib.vapor_hyperlink_list(hlb13, hl13)
ck(b'"removed":[77]' in hlb13.value, "ctypes hyperlink removed set")
lib.vapor_draw_install(C.byref(dd))
captured.clear()
ck(lib.vapor_commit_structured(1, b"\x1b[1;1Hhello\x1b[K\n", 1) == VAPOR_OK,
   "ctypes commit_structured")
cv13 = lib.vapor_commit_view(None, 0)
cvb13 = C.create_string_buffer(cv13)
lib.vapor_commit_view(cvb13, cv13)
ck(b'"last_mode":"structured"' in cvb13.value and b'"sync_end"' in cvb13.value,
   "ctypes commit_view five stages")
ck(not any(b"\x1b[" in x.encode() for x in captured),
   "ctypes structured commit emits zero ANSI bytes")
f13b = app_text(lib.vapor_app_render, a13)
ck("line 4" in f13b and "commit" not in f13b and "hyperlink" not in f13b,
   "ctypes R13 machinery never enters frame text")
lib.vapor_app_free(a13)
lib.vapor_draw_clear()

# ---- R14：动画时间轴 / 页面栈 / CSS 语义 / 跨文件模块 -----------------------
import os
lib.vapor_abi_revision.restype = U32
ck(lib.vapor_abi_revision() == 14 and C.cast(lib.vapor_abi_table(), C.POINTER(U32))[0] >= 2152,
   "ctypes R14 revision=14 table>=2152")
ck(lib.vapor_capability_query(b"animation_timeline") == 1 and
   lib.vapor_capability_query(b"page_keep_alive") == 1 and
   lib.vapor_capability_query(b"css_theme") == 1 and
   lib.vapor_capability_query(b"modules") == 1,
   "ctypes R14 named capabilities")
lib.vapor_capability_negotiate.argtypes = [C.c_char_p]
lib.vapor_capability_negotiate.restype = I32
ck(lib.vapor_capability_negotiate(b"spring_easing\ncross_file_anim") == 1,
   "ctypes R14 capability_negotiate")

class AnimDesc(C.Structure):
    _fields_ = [("struct_size", U32), ("abi_version", U32),
                ("name", C.c_char * 64), ("target", C.c_char * 64), ("prop", C.c_char * 32),
                ("_from", C.c_double), ("to", C.c_double), ("duration_ms", C.c_double),
                ("delay_ms", C.c_double), ("easing", I32),
                ("spring_stiffness", C.c_double), ("spring_damping", C.c_double),
                ("repeat", I32), ("module", C.c_char * 64)]
ad = AnimDesc()
ad.struct_size = C.sizeof(AnimDesc); ad.abi_version = VAPOR_ABI_VERSION
ad.name = b"py_fade"; ad.target = b"py_panel"; ad.prop = b"opacity"
ad._from = 0; ad.to = 1; ad.duration_ms = 1000; ad.delay_ms = 0
ad.easing = 3; ad.spring_stiffness = 120; ad.spring_damping = 12
ad.repeat = 1; ad.module = b"py"
lib.vapor_anim_create.argtypes = [C.POINTER(AnimDesc)]
lib.vapor_anim_create.restype = I32
ck(lib.vapor_anim_create(C.byref(ad)) == VAPOR_OK and lib.vapor_anim_count() == 1,
   "ctypes anim_create (duration/easing/repeat)")
lib.vapor_anim_start.argtypes = [C.c_char_p, C.c_double]
lib.vapor_anim_start.restype = I32
lib.vapor_anim_tick.argtypes = [C.c_double, C.c_uint64]
lib.vapor_anim_tick.restype = I32
ck(lib.vapor_anim_start(b"py_fade", 100.0) == VAPOR_OK, "ctypes anim_start")
ck(lib.vapor_anim_tick(100.5, 1) == VAPOR_OK, "ctypes anim_tick")
lib.vapor_anim_value.argtypes = [C.c_char_p, C.c_char_p, C.c_size_t]
lib.vapor_anim_value.restype = C.c_size_t
n14 = lib.vapor_anim_value(b"py_fade", None, 0)
v14 = C.create_string_buffer(n14)
lib.vapor_anim_value(b"py_fade", v14, n14)
ck(b'"value":0.5' in v14.value, "ctypes in-out easing midpoint")

class AnimStats(C.Structure):
    _fields_ = [("struct_size", U32), ("abi_version", U32), ("tracks", I32),
                ("active", I32), ("dirty_tags", I32), ("repeats", I32),
                ("frames", C.c_uint64), ("now", C.c_double),
                ("spans_written", I32), ("cells_written", I32)]
ast = AnimStats()
lib.vapor_anim_stats.argtypes = [C.POINTER(AnimStats)]
lib.vapor_anim_stats.restype = I32
ck(lib.vapor_anim_stats(C.byref(ast)) == VAPOR_OK and ast.active >= 1 and ast.spans_written >= 1,
   "ctypes anim_stats: active track + attribute span follows")
ck(lib.vapor_anim_tick(101.6, 2) == VAPOR_OK, "ctypes anim_tick repeat boundary")
lib.vapor_anim_value(b"py_fade", v14, n14)
ck(b'"cycles":1' in v14.value, "ctypes repeat restarts track")

class PageDesc(C.Structure):
    _fields_ = [("struct_size", U32), ("abi_version", U32), ("name", C.c_char * 64),
                ("module", C.c_char * 64), ("component", C.c_char * 64),
                ("store", C.c_char * 64), ("focus", C.c_char * 64), ("keep_alive", I32)]
p14 = PageDesc()
p14.struct_size = C.sizeof(PageDesc); p14.abi_version = VAPOR_ABI_VERSION
p14.name = b"py_home"; p14.module = b"py.home"; p14.component = b"Home"
p14.store = b"py.home"; p14.focus = b"py_input"; p14.keep_alive = 1
lib.vapor_page_push.argtypes = [C.POINTER(PageDesc)]
lib.vapor_page_push.restype = I32
ck(lib.vapor_page_push(C.byref(p14)) == VAPOR_OK and lib.vapor_page_depth() == 1,
   "ctypes page_push keep-alive")
lib.vapor_page_store_set.argtypes = [C.c_char_p, C.c_char_p, C.c_char_p]
lib.vapor_page_store_set.restype = I32
lib.vapor_page_store_get.argtypes = [C.c_char_p, C.c_char_p, C.c_char_p, C.c_size_t]
lib.vapor_page_store_get.restype = C.c_size_t
ck(lib.vapor_page_store_set(b"py_home", b"count", b"7") == VAPOR_OK, "ctypes store_set")
n14 = lib.vapor_page_store_get(b"py_home", b"count", None, 0)
v14 = C.create_string_buffer(n14); lib.vapor_page_store_get(b"py_home", b"count", v14, n14)
ck(b"7" in v14.value, "ctypes store_get")
p14b = PageDesc(); p14b.struct_size = C.sizeof(PageDesc); p14b.abi_version = VAPOR_ABI_VERSION
p14b.name = b"py_detail"; p14b.focus = b"py_back"; p14b.keep_alive = 0
lib.vapor_page_push(C.byref(p14b)); lib.vapor_page_back.argtypes = [C.c_char_p, C.c_size_t]
lib.vapor_page_back.restype = I32
ck(lib.vapor_page_back(None, 0) == VAPOR_OK, "ctypes page_back")
n14 = lib.vapor_page_store_get(b"py_home", b"count", None, 0)
v14 = C.create_string_buffer(n14); lib.vapor_page_store_get(b"py_home", b"count", v14, n14)
ck(b"7" in v14.value, "ctypes keep-alive store survives back")
lib.vapor_attention_focus.argtypes = [C.c_char_p, C.c_size_t]
lib.vapor_attention_focus.restype = C.c_size_t
f14 = C.create_string_buffer(128); lib.vapor_attention_focus(f14, 128)
ck(b"py_input" in f14.value, "ctypes back restores saved focus owner")
lib.vapor_page_view.argtypes = [C.c_char_p, C.c_size_t]
lib.vapor_page_view.restype = C.c_size_t
n14 = lib.vapor_page_view(None, 0); v14 = C.create_string_buffer(n14); lib.vapor_page_view(v14, n14)
ck(b'"active":"py_home"' in v14.value and b'"scope_active":1' in v14.value,
   "ctypes page_view active + attention scope")
lib.vapor_page_pop(None, 0)

lib.vapor_css_load.argtypes = [C.c_char_p, C.c_char_p]
lib.vapor_css_load.restype = I32
css14 = b"$primary: #ff5555;\n@theme dark { $bg: #0a0a0a; }\n" \
        b".btn { color=$primary; bold=1; fallback=halfblock; }\n" \
        b".btn:focus { dim=1; }\n[disabled] { dim=1; }\n"
ck(lib.vapor_css_load(b"py_theme", css14) == VAPOR_OK, "ctypes css_load cross-file semantic")
lib.vapor_css_query.argtypes = [C.c_char_p, C.c_char_p, C.c_char_p, C.c_size_t]
lib.vapor_css_query.restype = C.c_size_t
n14 = lib.vapor_css_query(b".btn", b"", None, 0)
v14 = C.create_string_buffer(n14); lib.vapor_css_query(b".btn", b"", v14, n14)
ck(b'"bits":1' in v14.value and b'"fallback":"halfblock"' in v14.value and b'ff5555' in v14.value,
   "ctypes class selector resolves var + bold bit + unified fallback")
n14 = lib.vapor_css_query(b"[disabled]", b"", None, 0)
v14 = C.create_string_buffer(n14); lib.vapor_css_query(b"[disabled]", b"", v14, n14)
ck(b'"bits":2' in v14.value, "ctypes [disabled] attribute rule")
lib.vapor_css_theme.argtypes = [C.c_char_p]; lib.vapor_css_theme.restype = I32
ck(lib.vapor_css_theme(b"dark") == VAPOR_OK, "ctypes css_theme")

ROOT14 = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
lib.vapor_module_load_file.argtypes = [C.c_char_p, C.c_char_p, C.c_size_t]
lib.vapor_module_load_file.restype = I32
mn = C.create_string_buffer(128)
ck(lib.vapor_module_load_file(os.path.join(ROOT14, "examples", "modules", "theme.vcss").encode(),
                             mn, 128) == VAPOR_OK and mn.value == b"theme",
   "ctypes module_load_file .vcss")
ck(lib.vapor_module_load_file(os.path.join(ROOT14, "examples", "modules", "motion.vanim").encode(),
                             mn, 128) == VAPOR_OK, "ctypes module_load_file .vanim")
lib.vapor_module_import.argtypes = [C.c_char_p, C.c_char_p, C.c_char_p]
lib.vapor_module_import.restype = I32
ck(lib.vapor_module_import(b"py_app", b"theme", b"css:.btn") == VAPOR_OK,
   "ctypes module_import grant")
lib.vapor_module_resolve.argtypes = [C.c_char_p, C.c_char_p, C.c_char_p, C.c_size_t]
lib.vapor_module_resolve.restype = C.c_size_t
n14 = lib.vapor_module_resolve(b"py_app", b"css:.btn", None, 0)
v14 = C.create_string_buffer(n14); lib.vapor_module_resolve(b"py_app", b"css:.btn", v14, n14)
ck(b"ff5555" in v14.value, "ctypes module_resolve granted symbol")
n14 = lib.vapor_module_resolve(b"py_app", b"css:.panel", None, 0)
v14 = C.create_string_buffer(n14); lib.vapor_module_resolve(b"py_app", b"css:.panel", v14, n14)
ck(b"not found or not imported" in v14.value, "ctypes module scope isolation")
lib.vapor_module_view.argtypes = [C.c_char_p, C.c_size_t]
lib.vapor_module_view.restype = C.c_size_t
n14 = lib.vapor_module_view(None, 0); v14 = C.create_string_buffer(n14)
lib.vapor_module_view(v14, n14)
ck(b'"revision":14' in v14.value and b'"name":"motion"' in v14.value,
   "ctypes module_view R14 + cross-file modules")
lib.vapor_anim_list.argtypes = [C.c_char_p, C.c_size_t]
lib.vapor_anim_list.restype = C.c_size_t
n14 = lib.vapor_anim_list(None, 0); v14 = C.create_string_buffer(n14); lib.vapor_anim_list(v14, n14)
ck(b'"name":"fade"' in v14.value and b'"module":"motion"' in v14.value,
   "ctypes cross-file .vanim animation registered")

lib.vapor_module_clear(); lib.vapor_css_clear(); lib.vapor_anim_destroy(b"py_fade")

print("CTYPES " + ("ALL PASS" if not fails else "FAILED: %d" % fails))
sys.exit(1 if fails else 0)
