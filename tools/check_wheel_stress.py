#!/usr/bin/env python3
"""Stress rapid mouse-wheel zoom and verify the GUI does not crash."""
from __future__ import annotations

import ctypes
import os
import subprocess
import sys
import time
from ctypes import wintypes

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "release", "GrafeqReborn.exe")
INPUT = sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, "examples", "reliable-demo.gqjson")
u = ctypes.windll.user32
CB = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)


def main() -> int:
    p = subprocess.Popen([EXE, "--open", INPUT])
    hwnd = 0
    for _ in range(100):
        hwnd = u.FindWindowW("GrafEqRebornMain", None)
        if hwnd:
            break
        time.sleep(0.05)
    canvas = []
    for _ in range(100):
        canvas.clear()

        def cb(ch, _lp):
            cls = ctypes.create_unicode_buffer(64)
            u.GetClassNameW(ch, cls, 64)
            if cls.value == "GrafEqRebornCanvas":
                canvas.append(ch)
            return True

        u.EnumChildWindows(hwnd, CB(cb), 0)
        if canvas:
            break
        time.sleep(0.05)
    if not canvas:
        p.terminate()
        print("FAIL no canvas")
        return 1
    rc = wintypes.RECT()
    u.GetWindowRect(canvas[0], ctypes.byref(rc))
    x = (rc.left + rc.right) // 2
    y = (rc.top + rc.bottom) // 2
    lp = ((y & 0xffff) << 16) | (x & 0xffff)
    crashed = False
    for i in range(300):
        if p.poll() is not None:
            crashed = True
            break
        delta = 120 if i % 3 else -120
        u.PostMessageW(canvas[0], 0x020A, (delta << 16), lp)
        time.sleep(0.01)
    time.sleep(1.5)
    if p.poll() is not None:
        crashed = True
    if not crashed:
        u.PostMessageW(hwnd, 0x10, 0, 0)
        time.sleep(0.5)
        mb = u.FindWindowW("#32770", "GrafeqReborn")
        if mb:
            u.SendMessageW(u.GetDlgItem(mb, 7), 0xF5, 0, 0)
            time.sleep(0.3)
        try:
            p.wait(timeout=2)
        except subprocess.TimeoutExpired:
            p.terminate()
            crashed = True
    print("FAIL wheel stress crashed" if crashed else "ok   300 rapid wheel events, process alive and clean exit")
    return 1 if crashed else 0


if __name__ == "__main__":
    raise SystemExit(main())
