#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""鼠标协议「原样穿透」回归测试：真实 pty + ctypes 调 C ABI。

背景：应用发出 \\033[?1000h\\033[?1002h\\033[?1006h 开启 SGR 1006 鼠标追踪后，
若 stdin 仍处 ICANON|ECHO 状态，终端内核会把到达的 \\033[<65;47;39M 序列
回显到 stdout，于是协议字节作为可见文本画进帧（Termux 截图里的 ^[[<65;...）。
read_key 原本「读前临时关 ECHO、读完立即恢复」的窗口式切换堵不住这个窗口。

本测试用 os.forkpty 起一对主从，子进程通过 ctypes 调 vapor_tty_raw(1) 保持
持久 non-ECHO；父进程从主端注入 SGR 序列并检查是否被回显。
基线（不调）必须复现穿透，修复路径必须零穿透。

运行：make test_mouse_echo   （或 python3 tests/test_mouse_echo.py）
"""
import ctypes as C
import os
import select
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LIB = os.environ.get("VAPOR_LIB") or os.path.join(ROOT, "build", "libvapor.so")
lib = C.CDLL(LIB)
lib.vapor_tty_raw.argtypes = [C.c_int32]
lib.vapor_tty_raw.restype = C.c_int32

MOUSE_ENABLE = b'\x1b[?1000h\x1b[?1002h\x1b[?1006h'
MOUSE_EVT = b'\x1b[<65;47;39M\x1b[<65;47;39M'
NEEDLE = b'<65;47;39M'

N = 0
FAILED = 0


def check(cond, name):
    global N, FAILED
    N += 1
    if cond:
        print("ok: " + name)
    else:
        FAILED += 1
        print("FAIL: " + name)


def drain(m, seconds):
    out = b''
    end = time.time() + seconds
    os.set_blocking(m, False)
    while time.time() < end:
        r, _, _ = select.select([m], [], [], 0.02)
        if r:
            try:
                out += os.read(m, 4096)
            except OSError:
                break
    return out


def scenario(mode):
    """mode 0=裸追踪（旧行为） 1=vapor_tty_raw 持久 raw"""
    pid, m = os.forkpty()
    if pid == 0:
        try:
            if mode == 1:
                lib.vapor_tty_raw(1)
            os.write(1, MOUSE_ENABLE)
            time.sleep(0.55)
            if mode == 1:
                lib.vapor_tty_raw(0)
        finally:
            os._exit(0)
    time.sleep(0.12)
    enable = drain(m, 0.10)
    os.write(m, MOUSE_EVT)
    echo = drain(m, 0.25)
    _, status = os.waitpid(pid, 0)
    os.close(m)
    return enable, echo, status


def main():
    check(os.path.exists(LIB), "libvapor.so 存在")
    # 查询态：enable<0 只查询不改状态；非 tty 的父进程返回 0
    check(lib.vapor_tty_raw(-1) == 0, "vapor_tty_raw(-1) 查询返回当前状态")

    e0, r0, s0 = scenario(0)
    check(MOUSE_ENABLE in e0, "基线：追踪启用序列已发出")
    check(NEEDLE in r0, "基线复现穿透：ECHO 回显了 SGR 鼠标序列")
    check(os.waitstatus_to_exitcode(s0) == 0, "基线子进程正常退出")

    e1, r1, s1 = scenario(1)
    check(MOUSE_ENABLE in e1, "修复：追踪启用序列已发出")
    check(NEEDLE not in r1, "修复后零穿透：鼠标序列不再被回显到屏幕")
    check(os.waitstatus_to_exitcode(s1) == 0, "修复子进程正常退出")

    print("ALL PASS (%d)" % FAILED if not FAILED else "FAILED (%d)" % FAILED)
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
