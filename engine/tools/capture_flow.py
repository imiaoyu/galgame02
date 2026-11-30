#!/usr/bin/env python3
"""一次性完成：启动编辑器 -> F5 进入游戏 -> 推进 N 句 -> 截图 -> 关闭。

避免后台进程在多次工具调用之间被环境回收。
用法: python tools/capture_flow.py <输出png> [推进次数=6] [模式=space|click]
模式 click 用鼠标点击对话框推进（验证点击推进修复）。
"""
import ctypes
import os
import subprocess
import sys
import time
from ctypes import wintypes

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
APP = os.path.join(ROOT, "build-app")
EXE = os.path.join(APP, "gal_editor.exe")
OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.join(APP, "flow.png")
SPACES = int(sys.argv[2]) if len(sys.argv) > 2 else 6
MODE = sys.argv[3] if len(sys.argv) > 3 else "space"

u = ctypes.windll.user32
u.SetProcessDPIAware()

# 复用 screenshot.py 的抓图实现
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import screenshot as shot


def find_hwnd(pid):
    found = []

    @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    def cb(h, _):
        p = wintypes.DWORD()
        u.GetWindowThreadProcessId(h, ctypes.byref(p))
        if p.value == pid and u.IsWindowVisible(h):
            n = u.GetWindowTextLengthW(h)
            b = ctypes.create_unicode_buffer(n + 1)
            u.GetWindowTextW(h, b, n + 1)
            if b.value.startswith("Galgame"):
                found.append((h, b.value))
        return True

    u.EnumWindows(cb, 0)
    return found[0] if found else (None, None)


def key(hwnd, vk, pause=0.25):
    u.PostMessageW(hwnd, 0x0100, vk, 0)  # WM_KEYDOWN
    time.sleep(0.04)
    u.PostMessageW(hwnd, 0x0101, vk, 0)  # WM_KEYUP
    time.sleep(pause)


def main():
    log = open(os.path.join(APP, "flow.log"), "w")
    proc = subprocess.Popen([EXE], cwd=APP, stdout=log, stderr=subprocess.STDOUT)
    hwnd = None
    try:
        for _ in range(30):
            hwnd, title = find_hwnd(proc.pid)
            if hwnd:
                break
            time.sleep(0.2)
        if not hwnd:
            print("窗口未出现")
            return 1
        print(f"窗口: {title}")

        u.SetForegroundWindow(hwnd)
        time.sleep(0.4)
        key(hwnd, 0x74, 0.8)  # F5 进入游戏

        if MODE == "click":
            # 点击对话框中心（屏幕坐标，窗口铺满时对话框在 y≈510）
            u.SetCursorPos(800, 510)
            for _ in range(SPACES):
                u.mouse_event(0x0002, 0, 0, 0, 0)  # LEFTDOWN
                u.mouse_event(0x0004, 0, 0, 0, 0)  # LEFTUP
                time.sleep(0.22)
        else:
            for _ in range(SPACES):
                key(hwnd, 0x20, 0.22)  # SPACE 推进

        time.sleep(0.8)
        w, h = shot.capture(hwnd, OUT)
        print(f"截图: {OUT} ({w}x{h})")
        return 0
    finally:
        try:
            proc.terminate()
            proc.wait(timeout=5)
        except Exception:
            pass
        log.close()


if __name__ == "__main__":
    sys.exit(main())
