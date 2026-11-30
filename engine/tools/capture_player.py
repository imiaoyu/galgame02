#!/usr/bin/env python3
"""一次性完成：启动播放器（可指向导出包）-> 按键 -> 截图 -> 关闭。

为什么需要这个脚本：GUI 进程从 bash 里直接起，会因为长时间没有 stdout 输出
被环境当成卡死而 SIGTERM 掉，多次工具调用之间也保不住。整段流程放在一个进程里
才能稳定抓到画面。

用法:
    python tools/capture_player.py 输出.png
    python tools/capture_player.py 输出.png --advances 6
    python tools/capture_player.py 输出.png --keys tab --advances 3
    python tools/capture_player.py 输出.png --exe "dist/樱花下的约定/樱花下的约定.exe"

--exe 默认 build-app/gal_player.exe；工作目录自动切到 exe 所在目录
（资源与工程文件都是相对路径）。
--keys 是逗号分隔的按键序列，在推进之后依次按下，支持的键见 KEYS。
"""
import argparse
import ctypes
import os
import subprocess
import sys
import time
from ctypes import wintypes

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

KEYS = {
    "space": 0x20,
    "return": 0x0D,
    "esc": 0x1B,
    "tab": 0x09,
    "f1": 0x70,
    "f5": 0x74,
    "f9": 0x78,
    "h": 0x48,
    "up": 0x26,
    "down": 0x28,
}

u = ctypes.windll.user32
u.SetProcessDPIAware()

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import screenshot as shot  # noqa: E402

WM_KEYDOWN = 0x0100
WM_KEYUP = 0x0101
WM_CHAR = 0x0102
WM_MOUSEMOVE = 0x0200
WM_LBUTTONDOWN = 0x0201
WM_LBUTTONUP = 0x0202


def find_hwnd(pid):
    found = []

    @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    def cb(h, _):
        owner = wintypes.DWORD()
        u.GetWindowThreadProcessId(h, ctypes.byref(owner))
        if owner.value != pid or not u.IsWindowVisible(h):
            return True
        # 进程里还有 Default IME / MSCTFIME UI 这类 0x0 的不可点辅助窗口，
        # 拿到它们后续 GetWindowRect/ClientToScreen 全是空坐标。
        rect = wintypes.RECT()
        if not u.GetWindowRect(h, ctypes.byref(rect)):
            return True
        if rect.right - rect.left <= 0 or rect.bottom - rect.top <= 0:
            return True
        found.append(h)
        return True

    u.EnumWindows(cb, 0)
    return found[0] if found else 0


def press(hwnd, vk):
    u.PostMessageW(hwnd, WM_KEYDOWN, vk, 0)
    u.PostMessageW(hwnd, WM_CHAR, vk, 0)
    u.PostMessageW(hwnd, WM_KEYUP, vk, 0)


def click(hwnd, x, y):
    """在客户区坐标 (x, y) 点一下。

    不能用 PostMessage 合成：ImGui 的 SDL3 后端从真实光标位置取 MousePos，
    合成 WM_MOUSEMOVE 不会移动系统光标，于是点击落在"真实的鼠标处"而非目标控件。
    必须真的把光标移过去（SetCursorPos + mouse_event），并把窗口切到前台。
    """
    u.SetForegroundWindow(hwnd)
    time.sleep(0.2)
    point = wintypes.POINT(x, y)
    u.ClientToScreen(hwnd, ctypes.byref(point))
    u.SetCursorPos(point.x, point.y)
    time.sleep(0.2)
    u.mouse_event(0x0002, 0, 0, 0, 0)  # LEFTDOWN
    time.sleep(0.05)
    u.mouse_event(0x0004, 0, 0, 0, 0)  # LEFTUP


def main():
    parser = argparse.ArgumentParser(description="启动播放器、按键并截图")
    parser.add_argument("output")
    parser.add_argument("--advances", type=int, default=0, help="先按几次空格推进对白")
    parser.add_argument("--keys", default="", help="之后再依次按下的键，逗号分隔（tab/f1/h/esc…）")
    parser.add_argument("--click", default="", help="之后再点一下客户区坐标，格式 x,y")
    parser.add_argument("--click2", default="", help="最后再点一下客户区坐标（点功能栏按钮用），格式 x,y")
    parser.add_argument("--keys2", default="", help="点击之后再依次按下的键（用于 先点标题进游戏 再按 Esc 弹菜单 这类两段流程）")
    parser.add_argument("--exe", default=os.path.join(ROOT, "build-app", "gal_player.exe"))
    args = parser.parse_args()

    exe = os.path.abspath(args.exe)
    if not os.path.exists(exe):
        raise SystemExit("找不到 " + exe)
    workdir = os.path.dirname(exe)

    proc = subprocess.Popen([exe], cwd=workdir)

    hwnd = 0
    for _ in range(50):
        time.sleep(0.2)
        hwnd = find_hwnd(proc.pid)
        if hwnd:
            break
    if not hwnd:
        proc.kill()
        raise SystemExit(f"启动后 10 秒内未出现窗口: {exe}")

    time.sleep(1.0)  # 等首帧与字体栅格化稳定
    for _ in range(args.advances):
        press(hwnd, KEYS["space"])
        time.sleep(0.45)

    for name in [part.strip() for part in args.keys.split(",") if part.strip()]:
        vk = KEYS.get(name.lower())
        if vk is None:
            proc.kill()
            raise SystemExit(f"未知按键: {name}（支持: {', '.join(sorted(KEYS))}）")
        press(hwnd, vk)
        time.sleep(0.5)

    if args.click:
        try:
            cx, cy = (int(part) for part in args.click.split(","))
        except ValueError:
            proc.kill()
            raise SystemExit("--click 需要 x,y 形式，例如 --click 890,122")
        click(hwnd, cx, cy)
        time.sleep(0.6)

    for name in [part.strip() for part in args.keys2.split(",") if part.strip()]:
        vk = KEYS.get(name.lower())
        if vk is None:
            proc.kill()
            raise SystemExit(f"未知按键: {name}（支持: {', '.join(sorted(KEYS))}）")
        press(hwnd, vk)
        time.sleep(0.5)

    if args.click2:
        try:
            cx, cy = (int(part) for part in args.click2.split(","))
        except ValueError:
            proc.kill()
            raise SystemExit("--click2 需要 x,y 形式，例如 --click2 890,122")
        click(hwnd, cx, cy)
        time.sleep(0.8)

    time.sleep(0.8)
    shot.capture(hwnd, os.path.abspath(args.output))
    size = os.path.getsize(args.output) if os.path.exists(args.output) else 0
    print(f"[完成] {args.output} ({size / 1024:.0f} KB) · 工作目录 {workdir}")

    proc.kill()
    proc.wait(timeout=5)


if __name__ == "__main__":
    main()
