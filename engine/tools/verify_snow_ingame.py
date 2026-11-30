#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""一次性真机截图：GAL_AUTOSTART=1 跳标题 + GAL_SNOW=1 开雪 -> 抓游戏舞台（有雪）。"""
import ctypes
import os
import subprocess
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WORKDIR = os.path.join(ROOT, "build-app")
EXE = os.path.join(WORKDIR, "gal_player.exe")
OUT = os.path.join(ROOT, "poc", "player_snow_improved.png")

u = ctypes.windll.user32
u.SetProcessDPIAware()


def find_sdl_hwnd(pid):
    """枚举 pid 的可见顶层窗口，挑类名 SDL_app 的那个（排除控制台/IME 辅助）。"""
    hwnds = []
    EnumWindowsProc = ctypes.WINFUNCTYPE(
        ctypes.c_bool, ctypes.c_void_p, ctypes.c_void_p)

    def cb(hwnd, _lparam):
        pid = ctypes.c_ulong()
        u.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
        if pid.value == pid and u.IsWindowVisible(hwnd):
            hwnds.append(hwnd)
        return True

    CMPFUNC = EnumWindowsProc(cb)
    u.EnumWindows(CMPFUNC, 0)
    return hwnds[0] if hwnds else 0


def main():
    if not os.path.exists(EXE):
        raise SystemExit(f"找不到 {EXE}")
    env = os.environ.copy()
    env["GAL_AUTOSTART"] = "1"
    env["GAL_SNOW"] = "1"

    # 隐藏控制台：进程里唯一可见窗口就是 SDL 窗口（否则 screenshot.py 会抓到控制台）
    proc = subprocess.Popen([EXE], cwd=WORKDIR, env=env,
                            creationflags=subprocess.CREATE_NO_WINDOW)
    time.sleep(8.0)  # 等进游戏 + 演出稳定（雪在舞台画）

    hwnd = find_sdl_hwnd(proc.pid)
    if not hwnd:
        proc.kill()
        raise SystemExit("未见可见 SDL 窗口")

    sys.path.insert(0, HERE)
    import screenshot as shot  # noqa: E402
    out = os.path.join(ROOT, "poc", "player_snow_improved.png")
    shot.capture(hwnd, out)
    print(f"captured: {out}")
    proc.kill()


if __name__ == "__main__":
    main()