#!/usr/bin/env python3
"""启动编辑器 -> 等布局稳定 -> （可选按键）-> 截图 -> 关闭。

用于验证编辑模式的面板布局（工程树 / 节点图 / 舞台预览 / 资源 / 校验 / 控制台），
也可发送按键序列验证游戏模式（如 "0x74,0x09" = F5 进游戏 + Tab 打开存档）。
用法: python tools/capture_editor.py <输出png> [等待秒数=2.5] [按键序列=空] [exe名=gal_editor.exe]

同一个脚本也用于播放器（gal_player.exe），这样两端共用一套抓图/按键逻辑。
"""
import ctypes
import os
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
APP = os.path.join(ROOT, "build-app")
EXE_NAME = sys.argv[4] if len(sys.argv) > 4 else "gal_editor.exe"
EXE = os.path.join(APP, EXE_NAME)
OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.join(APP, "editor.png")
WAIT = float(sys.argv[2]) if len(sys.argv) > 2 else 2.5
KEYS = [int(k, 0) for k in sys.argv[3].split(",")] if len(sys.argv) > 3 and sys.argv[3] else []

u = ctypes.windll.user32
u.SetProcessDPIAware()

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import screenshot as shot  # 复用 PrintWindow 抓图实现


def send_key(hwnd, vk, pause=0.3):
    u.PostMessageW(hwnd, 0x0100, vk, 0)  # WM_KEYDOWN
    time.sleep(0.05)
    u.PostMessageW(hwnd, 0x0101, vk, 0)  # WM_KEYUP
    time.sleep(pause)


def main():
    log_name = "player.log" if "player" in EXE_NAME else "editor.log"
    log = open(os.path.join(APP, log_name), "w")
    proc = subprocess.Popen([EXE], cwd=APP, stdout=log, stderr=subprocess.STDOUT)
    try:
        hwnd = None
        for _ in range(40):
            hwnd, _title = shot.find_window(proc.pid)
            if hwnd:
                break
            time.sleep(0.2)
        if not hwnd:
            print("窗口未出现（截图工具缺少 find_window，退回固定等待）")
            time.sleep(WAIT)
            return 1
        time.sleep(WAIT)
        if KEYS:
            u.SetForegroundWindow(hwnd)
            for vk in KEYS:
                send_key(hwnd, vk)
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
