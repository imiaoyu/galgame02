#!/usr/bin/env python3
"""抓取指定进程主窗口的画面并保存为 PNG。

纯 ctypes 调用 Win32 GDI，不依赖 PIL / PowerShell Add-Type。
用法: python tools/screenshot.py <pid> <output.png> [窗口标题关键字]
"""
import ctypes
import struct
import sys
import zlib
from ctypes import wintypes

user32 = ctypes.windll.user32
gdi32 = ctypes.windll.gdi32
user32.SetProcessDPIAware()

SRCCOPY = 0x00CC0020
DIB_RGB_COLORS = 0
BI_RGB = 0


class BITMAPINFOHEADER(ctypes.Structure):
    _fields_ = [
        ("biSize", wintypes.DWORD),
        ("biWidth", wintypes.LONG),
        ("biHeight", wintypes.LONG),
        ("biPlanes", wintypes.WORD),
        ("biBitCount", wintypes.WORD),
        ("biCompression", wintypes.DWORD),
        ("biSizeImage", wintypes.DWORD),
        ("biXPelsPerMeter", wintypes.LONG),
        ("biYPelsPerMeter", wintypes.LONG),
        ("biClrUsed", wintypes.DWORD),
        ("biClrImportant", wintypes.DWORD),
    ]


class BITMAPINFO(ctypes.Structure):
    _fields_ = [("bmiHeader", BITMAPINFOHEADER), ("bmiColors", wintypes.DWORD * 3)]


def find_window(pid, keyword=None):
    found = []

    @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    def cb(hwnd, _):
        owner = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        if owner.value == pid and user32.IsWindowVisible(hwnd):
            n = user32.GetWindowTextLengthW(hwnd)
            buf = ctypes.create_unicode_buffer(n + 1)
            user32.GetWindowTextW(hwnd, buf, n + 1)
            found.append((hwnd, buf.value))
        return True

    user32.EnumWindows(cb, 0)
    if keyword:
        for hwnd, title in found:
            if keyword.lower() in title.lower():
                return hwnd, title
    if found:
        return found[0]
    return None, None


def write_png(path, width, height, rgb_rows):
    raw = b"".join(b"\x00" + row for row in rgb_rows)

    def chunk(tag, data):
        c = struct.pack(">I", len(data)) + tag + data
        return c + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    header = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    png = (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", header)
        + chunk(b"IDAT", zlib.compress(raw, 6))
        + chunk(b"IEND", b"")
    )
    with open(path, "wb") as f:
        f.write(png)


def capture(hwnd, path):
    rect = wintypes.RECT()
    user32.GetWindowRect(hwnd, ctypes.byref(rect))
    w = rect.right - rect.left
    h = rect.bottom - rect.top
    if w <= 0 or h <= 0:
        raise SystemExit(f"窗口尺寸非法: {w}x{h}")

    win_dc = user32.GetWindowDC(hwnd)
    mem_dc = gdi32.CreateCompatibleDC(win_dc)
    bmp = gdi32.CreateCompatibleBitmap(win_dc, w, h)
    gdi32.SelectObject(mem_dc, bmp)
    # PrintWindow(PW_RENDERFULLCONTENT=2) 对 GPU 合成/OpenGL 窗口比 BitBlt 可靠；
    # BitBlt 常抓到未绘制的后台缓冲导致全黑。
    printed = user32.PrintWindow(hwnd, mem_dc, 2)
    if not printed:
        gdi32.BitBlt(mem_dc, 0, 0, w, h, win_dc, 0, 0, SRCCOPY)

    info = BITMAPINFO()
    info.bmiHeader.biSize = ctypes.sizeof(BITMAPINFOHEADER)
    info.bmiHeader.biWidth = w
    info.bmiHeader.biHeight = -h  # 负值 = 自上而下
    info.bmiHeader.biPlanes = 1
    info.bmiHeader.biBitCount = 32
    info.bmiHeader.biCompression = BI_RGB

    buf = ctypes.create_string_buffer(w * h * 4)
    got = gdi32.GetDIBits(mem_dc, bmp, 0, h, buf, ctypes.byref(info), DIB_RGB_COLORS)
    if got == 0:
        raise SystemExit("GetDIBits 失败")

    rows = []
    stride = w * 4
    for y in range(h):
        line = buf.raw[y * stride:(y + 1) * stride]
        rows.append(b"".join(bytes((line[x + 2], line[x + 1], line[x])) for x in range(0, stride, 4)))
    write_png(path, w, h, rows)

    gdi32.DeleteObject(bmp)
    gdi32.DeleteDC(mem_dc)
    user32.ReleaseDC(hwnd, win_dc)
    return w, h


if __name__ == "__main__":
    pid = int(sys.argv[1])
    out = sys.argv[2]
    kw = sys.argv[3] if len(sys.argv) > 3 else None
    hwnd, title = find_window(pid, kw)
    if not hwnd:
        raise SystemExit(f"未找到 pid={pid} 的可见窗口")
    w, h = capture(hwnd, out)
    print(f"title={title!r} size={w}x{h} -> {out}")
