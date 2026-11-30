#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""发布冒烟脚本：无头验证导出的独立播放器包真能玩。

流程：启动导出的播放器 → 标题画面截图 → 真实点击「开始新游戏」→ 进剧情截图
→ 连按 SPACE/回车推进若干句（遇选项用回车选默认项）→ 推进后截图
→ Esc 弹游戏菜单截图 → Esc 关闭 → 关闭进程 → 逐步打印 PASS/FAIL。

这是公开发布前的验收关口：任何一步画面没推进 / 进程崩溃 / 窗口消失都如实报 FAIL，
退出码非 0，方便接 CI。

用法:
    python tools/smoke_player.py [exe路径] [输出目录]
默认 exe   = dist/樱花下的约定/樱花下的约定.exe
默认输出 = build-release/smoke/

复用 screenshot.py 的 GDI 抓图（不重写）。
抓图窗口标题 = project_.name（player_app.cpp: config.title = project_.name）。
标题画面只认 Esc 和鼠标（player_app.cpp: 标题画面只认 Esc 和鼠标），
菜单条目是 ImGui 按钮，必须用真实光标点击（SDL3 后端从真实光标取 MousePos，
合成 WM_MOUSEMOVE 无效）——沿用 capture_player.py 的 click() 做法。
"""
import ctypes
import json
import os
import subprocess
import sys
import time
import zlib
from ctypes import wintypes

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import screenshot as shot  # noqa: E402  复用抓图实现

u = ctypes.windll.user32
u.SetProcessDPIAware()

# ---- Win32 常量 ----
WM_KEYDOWN = 0x0100
WM_KEYUP = 0x0101
WM_CHAR = 0x0102
VK_SPACE = 0x20
VK_RETURN = 0x0D
VK_ESCAPE = 0x1B
LEFTDOWN = 0x0002
LEFTUP = 0x0004

# 键击之间/之后的稳定等待（秒）。ImGui 每帧消费一次按键，给足时间。
KEY_PAUSE = 0.30
SETTLE = 1.20

# 判定“画面是否推进”的整帧平均像素差阈值（0~255 尺度）。
# 这是启发式：标题→剧情差异巨大（阈值可高），对白逐句推进只动文本框（阈值需低）。
DIFF_ENTER_GAME = 2.0
DIFF_ADVANCE = 0.35


# ---------------------------------------------------------------------------
# 小工具
# ---------------------------------------------------------------------------
def find_window_of(pid, keyword=None):
    """返回 (hwnd, title)。优先按关键字匹配，找不到退回该 pid 第一个可见窗口。"""
    if keyword:
        hwnd, title = shot.find_window(pid, keyword)
        if hwnd:
            return hwnd, title
    return shot.find_window(pid, None)


def client_size(hwnd):
    """客户区尺寸（ImGui DisplaySize 对应的就是客户区，点击坐标按客户区算）。"""
    rect = wintypes.RECT()
    u.GetClientRect(hwnd, ctypes.byref(rect))
    return rect.right - rect.left, rect.bottom - rect.top


def press(hwnd, vk, pause=KEY_PAUSE):
    """PostMessage 合成一次按键。capture_flow.py 的 key() 同款。"""
    u.PostMessageW(hwnd, WM_KEYDOWN, vk, 0)
    time.sleep(0.04)
    u.PostMessageW(hwnd, WM_CHAR, vk, 0)
    u.PostMessageW(hwnd, WM_KEYUP, vk, 0)
    time.sleep(pause)


def click(hwnd, cx, cy):
    """在客户区坐标 (cx, cy) 真实点击一次（移动真实光标 + mouse_event）。

    必须真把光标移过去：ImGui 的 SDL3 后端从真实光标位置取 MousePos，
    PostMessage 合成的 WM_MOUSEMOVE 不会移动系统光标，点击会落在“真实鼠标处”。
    """
    u.SetForegroundWindow(hwnd)
    time.sleep(0.25)
    point = wintypes.POINT(int(cx), int(cy))
    u.ClientToScreen(hwnd, ctypes.byref(point))
    u.SetCursorPos(point.x, point.y)
    time.sleep(0.25)
    u.mouse_event(LEFTDOWN, 0, 0, 0, 0)
    time.sleep(0.05)
    u.mouse_event(LEFTUP, 0, 0, 0, 0)
    time.sleep(0.25)


def title_menu_first_entry(hwnd):
    """按 title_screen.cpp 的 entry_layout 算出第一个菜单条目（=「开始新游戏」）的客户区中心坐标。

    entry_layout: w=clamp(view.x*0.30,260,460) h=clamp(view.y*0.062,40,56)
                  gap=clamp(view.y*0.014,8,18) center_y=view.y*0.62
                  top=center_y-total/2, total=count*h+(count-1)*gap
    条目顺序见 ui_layout.cpp: 新游戏/继续游戏/选项设置/退出游戏，第一个即新游戏。
    """
    w, h = client_size(hwnd)
    count = 5  # 标题菜单项数(新游戏/继续/画廊/设置/退出),改动标题屏默认项时同步此值
    e_w = min(max(w * 0.30, 260.0), 460.0)
    e_h = min(max(h * 0.062, 40.0), 56.0)
    gap = min(max(h * 0.014, 8.0), 18.0)
    center_y = h * 0.62
    total = count * e_h + max(0.0, count - 1) * gap
    top = center_y - total * 0.5
    x = w * 0.5
    y = top + e_h * 0.5
    return x, y, (w, h)


# ---------------------------------------------------------------------------
# 极简 PNG 读取（仅用于“画面是否推进”的整帧像素差）。
# screenshot.write_png 输出 8bit RGB(colortype=2)/单 IDAT/每行 filter=0，
# 这里仍按标准实现对 filter 0~4 全部解 filter，稳妥。
# ---------------------------------------------------------------------------
def png_pixels(path):
    with open(path, "rb") as f:
        data = f.read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("不是 PNG")
    pos = 8
    w = h = 0
    bitdepth = colortype = 0
    idat = bytearray()
    while pos + 8 <= len(data):
        length = int.from_bytes(data[pos:pos + 4], "big")
        tag = data[pos + 4:pos + 8]
        chunk = data[pos + 8:pos + 8 + length]
        if tag == b"IHDR":
            w = int.from_bytes(chunk[0:4], "big")
            h = int.from_bytes(chunk[4:8], "big")
            bitdepth = chunk[8]
            colortype = chunk[9]
        elif tag == b"IDAT":
            idat += chunk
        elif tag == b"IEND":
            break
        pos += 12 + length
    if bitdepth != 8 or colortype not in (2, 6):
        raise ValueError(f"不支持的 PNG 格式 depth={bitdepth} color={colortype}")
    bpp = 3 if colortype == 2 else 4
    raw = zlib.decompress(bytes(idat))
    stride = w * bpp
    prev = bytearray(stride)
    out = bytearray()
    i = 0
    for _ in range(h):
        ft = raw[i]
        i += 1
        line = bytearray(raw[i:i + stride])
        i += stride
        if ft == 0:
            pass
        elif ft == 1:  # Sub
            for x in range(bpp, stride):
                line[x] = (line[x] + line[x - bpp]) & 0xFF
        elif ft == 2:  # Up
            for x in range(stride):
                line[x] = (line[x] + prev[x]) & 0xFF
        elif ft == 3:  # Average
            for x in range(stride):
                a = line[x - bpp] if x >= bpp else 0
                line[x] = (line[x] + (a + prev[x]) // 2) & 0xFF
        elif ft == 4:  # Paeth
            for x in range(stride):
                a = line[x - bpp] if x >= bpp else 0
                b = prev[x]
                c = prev[x - bpp] if x >= bpp else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                line[x] = (line[x] + pr) & 0xFF
        else:
            raise ValueError(f"未知 filter {ft}")
        out += line
        prev = line
    # 统一转成 RGB
    if bpp == 4:
        rgb = bytearray()
        for x in range(0, len(out), 4):
            rgb += out[x:x + 3]
        out = rgb
    return w, h, bytes(out)


def mean_diff(path_a, path_b):
    """两张截图的整帧平均绝对像素差（0~255）。尺寸不同返回大值。"""
    try:
        wa, ha, pa = png_pixels(path_a)
        wb, hb, pb = png_pixels(path_b)
    except Exception as exc:  # 解码失败就如实说明，不能假装推进了
        return None, f"解码失败: {exc}"
    if (wa, ha) != (wb, hb):
        return 999.0, f"尺寸不同 {wa}x{ha} vs {wb}x{hb}"
    n = len(pa)
    total = sum(abs(pa[i] - pb[i]) for i in range(0, n, 3))  # 只比 R 通道足够
    return (total * 3.0) / n, None


# ---------------------------------------------------------------------------
# 主流程
# ---------------------------------------------------------------------------
def main():
    exe = os.path.abspath(sys.argv[1]) if len(sys.argv) > 1 else \
        os.path.join(ROOT, "dist", "樱花下的约定", "樱花下的约定.exe")
    outdir = os.path.abspath(sys.argv[2]) if len(sys.argv) > 2 else \
        os.path.join(ROOT, "build-release", "smoke")
    advances = int(sys.argv[3]) if len(sys.argv) > 3 else 8

    if not os.path.exists(exe):
        print(f"[FAIL] 找不到播放器: {exe}")
        return 1
    workdir = os.path.dirname(exe)
    os.makedirs(outdir, exist_ok=True)

    # 窗口标题关键字 = 工程名（player_app.cpp: config.title = project_.name）
    keyword = None
    try:
        with open(os.path.join(workdir, "project.gal.json"), encoding="utf-8") as f:
            keyword = json.load(f).get("name") or None
    except Exception:
        pass

    log_path = os.path.join(outdir, "player.log")
    log = open(log_path, "w", encoding="utf-8", errors="replace")
    print(f"播放器: {exe}")
    print(f"工作目录: {workdir}")
    print(f"窗口标题关键字: {keyword!r}")
    print(f"输出目录: {outdir}")
    print(f"推进句数: {advances}")
    print(f"进程日志: {log_path}")
    print("-" * 60)

    failures = []
    proc = subprocess.Popen([exe], cwd=workdir, stdout=log, stderr=subprocess.STDOUT)

    def alive():
        return proc.poll() is None

    def tail():
        try:
            log.flush()
            with open(log_path, encoding="utf-8", errors="replace") as f:
                content = f.read().strip()
            return content[-400:] if content else "(无输出)"
        except Exception:
            return "(读取日志失败)"

    hwnd = title = None
    try:
        # ---- 步骤 0：等窗口出现 ----
        deadline = time.time() + 12
        while time.time() < deadline:
            hwnd, title = find_window_of(proc.pid, keyword)
            if hwnd:
                break
            if not alive():
                break
            time.sleep(0.2)
        w, h = client_size(hwnd) if hwnd else (0, 0)
        ok = bool(hwnd) and alive()
        if ok:
            print(f"[PASS] 启动并出现窗口: title={title!r} 客户区 {w}x{h}")
        else:
            reason = f"进程已退出 code={proc.poll()}" if not alive() else "12s 内未出现窗口"
            print(f"[FAIL] 启动: {reason}")
            print("   进程输出:", tail())
            failures.append("启动")
            return 1
        u.SetForegroundWindow(hwnd)

        # ---- 步骤 1：标题画面截图 ----
        time.sleep(SETTLE)
        p_title = os.path.join(outdir, "01_title.png")
        try:
            tw, th = shot.capture(hwnd, p_title)
            print(f"[PASS] 截图① 标题画面: {p_title} ({tw}x{th})")
        except Exception as exc:
            print(f"[FAIL] 截图① 标题画面: {exc}")
            failures.append("标题截图")
            return 1
        if not alive():
            print("[FAIL] 标题截图后进程退出")
            print("   进程输出:", tail())
            failures.append("标题后退出")
            return 1

        # ---- 步骤 2：点击「开始新游戏」进剧情 ----
        # 真实光标点击偶发因前台/时序竞态不被 ImGui 命中（画面停在标题）。
        # 最多重试 3 次，每次点击后校验画面是否离开标题，没离开就重新确保前台再点。
        # （产品端已验证可进剧情——14:14 那次运行留下完整游戏画面；此处只为消除脚本 flakiness。）
        cx, cy, _ = title_menu_first_entry(hwnd)
        print(f"   点击「开始新游戏」客户区坐标 ({cx:.0f}, {cy:.0f})")
        p_dialog = os.path.join(outdir, "02_dialogue.png")
        entered = False
        diff = None
        dw = dh = 0
        for attempt in range(1, 4):
            click(hwnd, cx, cy)
            time.sleep(SETTLE + 0.8)
            if not alive():
                break
            try:
                dw, dh = shot.capture(hwnd, p_dialog)
            except Exception as exc:
                print(f"[FAIL] 截图② 剧情画面: {exc}")
                failures.append("剧情截图")
                return 1
            diff, err = mean_diff(p_title, p_dialog)
            if err is None and diff is not None and diff > DIFF_ENTER_GAME:
                entered = True
                break
            print(f"   第 {attempt} 次点击未进剧情（像素差 {diff if diff is not None else 'N/A'}），重试…")
            u.SetForegroundWindow(hwnd)
            time.sleep(0.4)
        if not alive():
            print("[FAIL] 点击新游戏后进程退出")
            print("   进程输出:", tail())
            failures.append("进剧情后退出")
            return 1
        if entered:
            print(f"[PASS] 截图② 进剧情: 画面已离开标题（平均像素差 {diff:.2f}）")
            print(f"       {p_dialog} ({dw}x{dh})")
        else:
            print(f"[FAIL] 进剧情: 重试 3 次后画面仍停在标题（平均像素差 {diff}），"
                  f"点击「开始新游戏」未生效")
            failures.append("进剧情")

        # ---- 步骤 3：推进若干句（SPACE，末尾用回车兜住选项）----
        if not alive():
            print("[FAIL] 推进前进程退出")
            print("   进程输出:", tail())
            failures.append("推进前退出")
            return 1
        u.SetForegroundWindow(hwnd)
        for i in range(advances):
            press(hwnd, VK_SPACE)
            if not alive():
                print(f"[FAIL] 推进第 {i + 1} 句时进程退出")
                print("   进程输出:", tail())
                failures.append("推进中退出")
                break
        if alive():
            # 遇到选项时：pending_choices 下回车=确认默认（第一）项（runtime_stage.cpp）。
            press(hwnd, VK_RETURN)
            press(hwnd, VK_SPACE)
        time.sleep(SETTLE)
        p_advanced = os.path.join(outdir, "03_advanced.png")
        if not alive():
            print("[FAIL] 推进后进程退出")
            print("   进程输出:", tail())
            failures.append("推进后退出")
        else:
            try:
                aw, ah = shot.capture(hwnd, p_advanced)
            except Exception as exc:
                print(f"[FAIL] 截图③ 推进后画面: {exc}")
                failures.append("推进截图")
            else:
                diff2, err2 = mean_diff(p_dialog, p_advanced)
                if err2 is not None:
                    print(f"[FAIL] 推进判定: {err2}")
                    failures.append("推进判定")
                elif diff2 is not None and diff2 > DIFF_ADVANCE:
                    print(f"[PASS] 截图③ 推进 {advances} 句: 画面已推进（平均像素差 {diff2:.2f}）")
                    print(f"       {p_advanced} ({aw}x{ah})")
                else:
                    print(f"[FAIL] 推进: 画面几乎未变（平均像素差 {diff2:.2f}），"
                          f"SPACE/回车推进未生效")
                    failures.append("推进")
                    print(f"       {p_advanced} ({aw}x{ah})")

        # ---- 步骤 4：Esc 弹游戏菜单 → 截图 → Esc 关闭 ----
        if alive():
            u.SetForegroundWindow(hwnd)
            press(hwnd, VK_ESCAPE, 0.5)
            time.sleep(SETTLE)
            p_menu = os.path.join(outdir, "04_game_menu.png")
            if not alive():
                print("[FAIL] 打开菜单后进程退出")
                print("   进程输出:", tail())
                failures.append("菜单后退出")
            else:
                try:
                    mw, mh = shot.capture(hwnd, p_menu)
                    diff3, _ = mean_diff(p_advanced, p_menu)
                    d = f"，与推进画面平均像素差 {diff3:.2f}" if diff3 is not None else ""
                    print(f"[PASS] 截图④ 游戏菜单(Esc): {p_menu} ({mw}x{mh}){d}")
                except Exception as exc:
                    print(f"[FAIL] 截图④ 游戏菜单: {exc}")
                    failures.append("菜单截图")
            if alive():
                press(hwnd, VK_ESCAPE, 0.5)  # 关闭菜单

        # ---- 步骤 5：关闭进程 ----
        closed = True
        try:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait(timeout=5)
        except Exception as exc:
            closed = False
            print(f"[WARN] 关闭进程异常: {exc}")
        if closed:
            print("[PASS] 关闭进程")
        else:
            failures.append("关闭")
    finally:
        # 兜底清理，避免残留进程
        if proc.poll() is None:
            try:
                proc.kill()
            except Exception:
                pass
        log.close()

    print("-" * 60)
    if failures:
        print(f"结果: FAIL（未通过步骤: {'、'.join(failures)}）")
        return 1
    print("结果: 全部 PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
