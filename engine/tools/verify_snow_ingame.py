#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""一次性真机验证：GAL_AUTOSTART=1 跳标题 + GAL_SNOW=1 开雪 -> 抓游戏舞台（有雪）。"""
import ctypes
import os
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import screenshot as shot  # noqa: E402

WORKDIR = os.path.join(ROOT, "build-app")
EXE = os.path.join(WORKDIR, "gal_player.exe")

u = ctypes.windll.user32


def find_hwnd(pid):
    found = []

    @ctypes.WINFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.c_void_p)
    def cb(h, _):
        owner = ctypes.c_ulong()
        u.GetWindowThreadProcessId(h, ctypes.byref(owner))
        if owner.value != pid or not u.IsWindowVisible(h):
            return True
        found.append(h)
        return True

    u.EnumWindows(cb, 0)
    return found[0] if found else 0


def main():
    exe = os.path.join(ROOT, "build-app", "gal_player.exe")
    if not os.path.exists(exe):
        raise SystemExit(f"找不到 {exe}")
    env = os.environ.copy()
    env["GAL_AUTOSTART"] = "1"
    env["GAL_SNOW"] = "1"

    proc = subprocess.Popen([exe], cwd=WORKDIR, env=env)
    time.sleep(8.0)

    hwnd = 0
    for _ in range(50):
        time.sleep(0.2)
        hwnd = find_hwnd(proc.pid)
        if hwnd:
            break
    if not hwnd:
        proc.kill()
        raise SystemExit("10 秒内未出现 gal_player 窗口")

    time.sleep(1.0)
    out = os.path.join(ROOT, "poc", "player_snow_improved.png")
    shot.capture(hwnd, out)
    print("captured: " + out)
    proc.kill()


if __name__ == "__main__":
    main()
