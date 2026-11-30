#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""诊断：枚举 gal_player 进程的可见顶层窗口（类名 + 标题 + 尺寸），挑 SDL 渲染窗口。"""
import ctypes
import os
import subprocess
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import screenshot as shot  # noqa: E402

WORKDIR = os.path.join(ROOT, "build-app")
EXE = os.path.join(WORKDIR, "gal_player.exe")

u = ctypes.windll.user32
u.SetProcessDPIAware()


def main():
    exe = EXE
    env = os.environ.copy()
    env["GAL_AUTOSTART"] = "1"
    env["GAL_SNOW"] = "1"

    proc = subprocess.Popen([exe], cwd=WORKDIR, env=env)
    time.sleep(8.0)  # 等进游戏 + 演出稳定（雪在舞台画）

    # 枚举 pid 的所有可见顶层窗口，打印类名/标题/尺寸
    hwnds = []
    EnumWindowsProc = ctypes.WINFUNCTYPE(
        ctypes.c_bool, ctypes.c_void_p, ctypes.c_void_p)

    def cb(h, _lparam):
        pid = ctypes.c_ulong()
        u.GetWindowThreadProcessId(h, ctypes.byref(pid))
        if pid.value == proc.pid and u.IsWindowVisible(h):
            hwnds.append(h)
        return True

    CMPFUNC = EnumWindowsProc(cb)
    u.EnumWindows(CMPFUNC, 0)

    print(f"pid={proc.pid}  visible_windows={len(hwnds)}")
    for h in hwnds:
        buf = ctypes.create_unicode_buffer(256)
        u.GetClassNameW(h, buf, 256)
        cls = buf.value
        title = ctypes.create_unicode_buffer(256)
        u.GetWindowTextW(h, title, 256)
        rect = ctypes.wintypes.RECT()
        u.GetWindowRect(h, ctypes.byref(rect))
        w = rect.right - rect.left
        h_ = rect.bottom - rect.top
        print(f"  hwnd={h} class={cls!r} title={title.value!r} size={w}x{h_}")

    # 抓第一个可见窗口（SDL 渲染窗口应是唯一的非控制台窗口）
    if hwnds:
        out = os.path.join(ROOT, "poc", "player_snow_improved_diag.png")
        shot.capture(hwnds[0], out)
        print(f"captured: {out}")
    proc.kill()


if __name__ == "__main__":
    main()