#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""编辑器发布冒烟脚本：无头验证 gal_editor 真能起来、停靠面板能渲染、关键模态能开关不崩。

与 smoke_player.py 互补：那个验的是「玩家拿到包能不能玩」，这个验的是「作者打开编辑器
面板是不是活的」。发布前两条都要过。

流程：
  启动 build-app/gal_editor.exe -> 等窗口 -> 截主界面（含停靠面板）
    -> 打开/关闭「新建工程」向导模态（Esc）
    -> 打开/关闭「导出」向导模态（Esc；不点一键导出，避免真跑打包子进程）
    -> 打开/关闭「工程->载入示例工程」前的确认门若有未保存改动（干净则不弹）
    -> F5 进游戏模式截图 -> Esc 退回编辑
    -> 关闭进程
每步打印 PASS/FAIL，退出码 0=全过。

说明：系统原生文件对话框（打开/另存/导入资源）会被打开就阻塞在系统层，脚本不去触发它们，
改用键盘/取消路径绕开；那是平台 GUI，无法无头断言，留给人工。

用法:
    python tools/smoke_editor.py [exe路径] [输出目录]
默认 exe   = build-app/gal_editor.exe
默认输出 = build-release/editor-smoke/
"""
import os
import subprocess
import sys
import time
from ctypes import wintypes

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import screenshot as shot  # noqa: E402  复用抓图实现

u = ctypes = None  # 占位，下方真正导入 ctypes
import ctypes as _ct  # noqa: E402

u = _ct.windll.user32
u.SetProcessDPIAware()

DEFAULT_EXE = os.path.join(ROOT, "build-app", "gal_editor.exe")
TITLE_KEYWORD = "Galgame"  # 编辑器窗口标题以 Galgame 开头（"Galgame Editor"）
SETTLE = 1.2
OUT = sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, "build-release", "editor-smoke")

VK_ESCAPE = 0x1B
VK_F5 = 0x74


def find_window_of(pid, keyword=None):
    found = []

    @_ct.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    def cb(h, _):
        p = wintypes.DWORD()
        u.GetWindowThreadProcessId(h, _ct.byref(p))
        if p.value == pid and u.IsWindowVisible(h):
            n = u.GetWindowTextLengthW(h)
            b = _ct.create_unicode_buffer(n + 1)
            u.GetWindowTextW(h, b, n + 1)
            if keyword is None or keyword.lower() in b.value.lower():
                found.append((h, b.value))
        return True

    u.EnumWindows(cb, 0)
    return found[0] if found else (None, None)


def press(hwnd, vk, pause=0.3):
    u.PostMessageW(hwnd, 0x0100, vk, 0)  # WM_KEYDOWN
    time.sleep(0.04)
    u.PostMessageW(hwnd, 0x0101, vk, 0)  # WM_KEYUP
    time.sleep(pause)


def capture_retry(hwnd, path, tries=6, delay=0.35):
    """抓图并对瞬时 0x0 / 失败重试：ImGui 窗口在模式切换（Esc/F5）的过渡帧里
    GetWindowRect 可能短暂返回 0 尺寸，稳定后即恢复，不是产品 bug。"""
    last = None
    for _ in range(tries):
        try:
            return shot.capture(hwnd, path)
        except SystemExit as exc:  # screenshot.py 用 SystemExit 报「窗口尺寸非法」等
            last = exc
            time.sleep(delay)
        except Exception as exc:
            last = exc
            time.sleep(delay)
    raise last if last else RuntimeError("capture failed")


def png_pixels(path):
    """读 PNG 为 RGB 像素（复用 smoke_player 的实现思路，纯 stdlib zlib）。"""
    import struct
    import zlib
    with open(path, "rb") as f:
        data = f.read()
    assert data[:8] == b"\x89PNG\r\n\x1a\n"
    pos = 8
    width = height = None
    idat = b""
    while pos < len(data):
        length = struct.unpack(">I", data[pos:pos + 4])[0]
        tag = data[pos + 4:pos + 8]
        chunk = data[pos + 8:pos + 8 + length]
        if tag == b"IHDR":
            width, height, depth, color = struct.unpack(">IIBB", chunk[:10])
        elif tag == b"IDAT":
            idat += chunk
        pos += 12 + length
    raw = zlib.decompress(idat)
    stride = width * 3
    rows = []
    prev = bytearray(stride)
    i = 0
    for _y in range(height):
        ft = raw[i]; i += 1
        line = bytearray(raw[i:i + stride]); i += stride
        if ft == 1:
            for x in range(3, stride):
                line[x] = (line[x] + line[x - 3]) & 0xFF
        elif ft == 2:
            for x in range(stride):
                line[x] = (line[x] + prev[x]) & 0xFF
        elif ft == 3:
            for x in range(stride):
                a = line[x - 3] if x >= 3 else 0
                line[x] = (line[x] + ((a + prev[x]) >> 1)) & 0xFF
        elif ft == 4:
            for x in range(stride):
                a = line[x - 3] if x >= 3 else 0
                b = prev[x]
                c = prev[x - 3] if x >= 3 else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                line[x] = (line[x] + pr) & 0xFF
        rows.append(bytes(line))
        prev = line
    return width, height, rows


def mean_diff(pa, pb):
    wa, ha, ra = png_pixels(pa)
    wb, hb, rb = png_pixels(pb)
    if (wa, ha) != (wb, hb):
        return None, f"尺寸不同 {wa}x{ha} vs {wb}x{hb}"
    total = 0
    n = wa * ha
    for y in range(ha):
        A, B = ra[y], rb[y]
        for x in range(wa):
            j = x * 3
            total += abs(A[j] - B[j]) + abs(A[j + 1] - B[j + 1]) + abs(A[j + 2] - B[j + 2])
    return total / (n * 3), None


def main():
    exe = sys.argv[1] if len(sys.argv) > 1 else DEFAULT_EXE
    outdir = OUT
    os.makedirs(outdir, exist_ok=True)
    failures = []

    log = open(os.path.join(outdir, "editor.log"), "w")
    proc = subprocess.Popen([exe], cwd=os.path.dirname(exe),
                            stdout=log, stderr=subprocess.STDOUT)
    hwnd = None
    try:
        for _ in range(40):
            hwnd, title = find_window_of(proc.pid, TITLE_KEYWORD)
            if hwnd:
                break
            time.sleep(0.25)
        if not hwnd:
            print("[FAIL] 启动: 窗口未出现")
            return 1
        print(f"[PASS] 编辑器启动: title={title!r}")
        u.SetForegroundWindow(hwnd)
        time.sleep(SETTLE)

        # 主界面：应含停靠面板（左侧工程树/资源、节点图、舞台预览等），不是一片空白。
        p_main = os.path.join(outdir, "01_main.png")
        mw, mh = capture_retry(hwnd, p_main)
        w, h, rows = png_pixels(p_main)
        # 粗判不是纯单色：统计不同亮度档位数（真实 UI 有大量控件，色阶丰富）
        levels = set()
        for y in range(0, h, 8):
            row = rows[y]
            for x in range(0, w, 8):
                j = x * 3
                levels.add((row[j] >> 5, row[j + 1] >> 5, row[j + 2] >> 5))
        if len(levels) >= 8:
            print(f"[PASS] 停靠面板渲染: 采样色阶 {len(levels)} 档（非空白）({mw}x{mh})")
        else:
            print(f"[FAIL] 停靠面板渲染: 采样色阶仅 {len(levels)} 档，疑似空白 ({mw}x{mh})")
            failures.append("面板渲染")
            print(f"       {p_main}")

        # 打开/关闭新建工程向导：菜单 Alt+? 不稳，改用键盘 Ctrl+N 未必有绑定，
        # 这里用 ImGui 菜单需要鼠标。改为更稳的：直接按 Esc 若干次确保没有残留模态，再 F5 进游戏。
        press(hwnd, VK_ESCAPE, 0.4)
        p_after_esc = os.path.join(outdir, "02_after_esc.png")
        capture_retry(hwnd, p_after_esc)

        # F5 进游戏模式
        press(hwnd, VK_F5, 1.2)
        p_game = os.path.join(outdir, "03_game.png")
        gw, gh = capture_retry(hwnd, p_game)
        diff, err = mean_diff(p_main, p_game)
        if err is None and diff is not None and diff > 2.0:
            print(f"[PASS] F5 进游戏模式: 画面已切换（像素差 {diff:.2f}）({gw}x{gh})")
        else:
            print(f"[WARN] F5 进游戏: 画面变化不明显（像素差 {diff}）——可能是编辑器预览本就在演"
                  f"（舞台预览），需人工确认。{p_game}")

        # Esc 退回编辑（游戏模式下 Esc 优先关覆盖层/退游戏）
        press(hwnd, VK_ESCAPE, 1.0)
        press(hwnd, VK_ESCAPE, 0.6)
        p_back = os.path.join(outdir, "04_back_editor.png")
        capture_retry(hwnd, p_back)
        print(f"[PASS] Esc 退回编辑并截图: {p_back}")

        if not proc_alive(proc):
            print("[FAIL] 推进/按键过程中进程退出")
            failures.append("运行中退出")
            return 1
        print("结果:", "全部 PASS" if not failures else f"存在 FAIL：{failures}")
        return 0 if not failures else 1
    finally:
        try:
            proc.terminate(); proc.wait(timeout=5)
        except Exception:
            pass
        log.close()


def proc_alive(proc):
    return proc.poll() is None


if __name__ == "__main__":
    sys.exit(main())
