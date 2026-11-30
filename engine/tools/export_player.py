"""导出玩家版可执行包。

产出结构：
    dist/<工程名>/
        <工程名>.exe        独立播放器（不含编辑器）
        assets/             资源目录（图片 / 音频）
        project.gal.json    工程数据
        玩法说明.txt

用法:
    python tools/export_player.py
    python tools/export_player.py --out dist/demo
    python tools/export_player.py --project my.gal.json --no-assets

注意：本脚本只做打包，不负责编译。请先 `cmake --build <build-dir> --target gal_player` 生成 gal_player.exe。
正式分发必须用 `--build-dir build-release`（Release + /MT 静态运行库），Debug 包在别人机器上打不开。
"""

import argparse
import glob
import json
import os
import re
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, "build-app")
PLAYER_EXE = os.path.join(BUILD, "gal_player.exe")


def fail(message):
    print("[错误] " + message)
    sys.exit(1)


def project_name_of(project_path):
    try:
        with open(project_path, "r", encoding="utf-8") as handle:
            data = json.load(handle)
        name = data.get("name") or ""
    except (OSError, json.JSONDecodeError):
        name = ""
    return name.strip() or "galgame"


def safe_dir_name(name):
    # 只保留字母/数字/中文/下划线/连字符，避免工程名里的路径分隔符逃出 dist。
    cleaned = re.sub(r"[^\w\u4e00-\u9fff-]+", "_", name).strip("_")
    return cleaned or "galgame"


# MSVC 调试版运行库：vcruntime140d / vcruntime140_1d / msvcp140d / concrt140d / ucrtbased。
# 用模式而不是固定名单——清单永远漏（140_1d 就是漏掉的那个）。
DEBUG_CRT_PATTERN = re.compile(r"(vcruntime|msvcp|concrt|ucrtbase)[^/\\]*d\.dll$", re.IGNORECASE)


def is_debug_crt(dll_name):
    return DEBUG_CRT_PATTERN.search(dll_name) is not None


def dll_dependencies(exe_path):
    """返回 (依赖的 DLL 列表, 是否成功检查)。

    注意不能用 text=True：dumpbin 在中文 Windows 下输出 GBK 字节，
    按 UTF-8 解码会抛 UnicodeDecodeError，stdout 变 None 后正则直接炸。
    """
    try:
        result = subprocess.run(["dumpbin", "/DEPENDENTS", exe_path], capture_output=True)
    except OSError:
        return [], False
    if result.returncode != 0:
        return [], False
    text = result.stdout.decode("utf-8", "replace")
    # 不要用正则配 $：字节流里是 \r\n，$ 只匹配 \n 之前，\r 会把行尾卡掉。
    names = []
    for line in text.splitlines():
        candidate = line.strip()
        if candidate.lower().endswith(".dll") and " " not in candidate:
            names.append(candidate)
    return names, True


# Windows 自带，不需要随包分发（大小写不敏感比较）。
SYSTEM_DLLS = {
    "kernel32.dll", "user32.dll", "gdi32.dll", "shell32.dll", "ole32.dll",
    "oleaut32.dll", "advapi32.dll", "imm32.dll", "version.dll", "winmm.dll",
    "setupapi.dll", "hid.dll", "ws2_32.dll", "opengl32.dll", "dwmapi.dll",
    "comdlg32.dll", "comctl32.dll", "uxtheme.dll", "shlwapi.dll", "bcrypt.dll",
    "ntdll.dll", "msvcrt.dll", "rpcrt4.dll", "secur32.dll", "iphlpapi.dll",
    "dbghelp.dll", "powrprof.dll", "userenv.dll", "cfgmgr32.dll", "d3d11.dll",
    "dxgi.dll", "d3dcompiler_47.dll", "uiautomationcore.dll", "propsys.dll",
}


def copy_runtime_dlls(out_dir, exe_path):
    """把 exe 需要的随包 DLL 拷进 out_dir，返回 (已拷贝列表, 调试运行库列表)。

    不能只从构建目录 glob：`SDL3.lib` 是导入库，把 DLL 拷进构建目录这一步历史上是
    手工做的，新开的 build-release 里并没有 SDL3.dll。所以以 dumpbin 报出的真实依赖
    为准，逐个在搜索路径里找——找不到就失败，而不是产出一个双击才报错的包。
    """
    search_dirs = [
        BUILD,
        os.path.join(ROOT, "third_party", "sdl3", "lib", "x64"),
    ]

    deps, checked = dll_dependencies(exe_path)
    copied = []
    debug_crt = []
    if checked:
        missing = []
        for dep in deps:
            lowered = dep.lower()
            if is_debug_crt(dep):
                # 调试运行库不可分发：单独如实报告，交给调用方给出「换 Release」的指引。
                debug_crt.append(dep)
                continue
            if lowered in SYSTEM_DLLS:
                continue
            if os.path.exists(os.path.join(out_dir, dep)):
                continue
            for directory in search_dirs:
                candidate = os.path.join(directory, dep)
                if os.path.exists(candidate):
                    shutil.copy2(candidate, os.path.join(out_dir, dep))
                    copied.append(dep)
                    break
            else:
                missing.append(dep)
        if missing:
            hint = "\n       搜索路径: " + "; ".join(search_dirs)
            if any(name.lower().startswith(("vcruntime", "msvcp", "concrt")) for name in missing):
                hint += ("\n       这是 Release 版动态运行库（/MD）。两种解法："
                         "\n         a) 用 -DGAL_STATIC_RUNTIME=ON（/MT）重新构建；"
                         "\n         b) 打包 VC++ Redistributable，或提醒玩家自行安装。")
            fail("以下 DLL 找不到，导出包启动会失败: " + ", ".join(missing) + hint)
    else:
        # 没有 dumpbin 时退化为「目录里有什么就带什么」，至少不会漏掉最常见的 SDL3.dll。
        for directory in search_dirs:
            if not os.path.isdir(directory):
                continue
            for dll in glob.glob(os.path.join(directory, "*.dll")):
                name = os.path.basename(dll)
                if not os.path.exists(os.path.join(out_dir, name)):
                    shutil.copy2(dll, os.path.join(out_dir, name))
                    copied.append(name)
        print("[警告] 没有 dumpbin，无法核对依赖；已按目录扫描拷贝，请自行确认包能启动。")

    if copied:
        print("[信息] 随包 DLL: " + ", ".join(sorted(set(copied))))
    return copied, debug_crt


def human_size(path):
    total = 0
    for base, _dirs, files in os.walk(path):
        for name in files:
            total += os.path.getsize(os.path.join(base, name))
    return f"{total / 1024 / 1024:.1f} MB"


def main():
    parser = argparse.ArgumentParser(description="导出 Galgame 玩家版可执行包")
    parser.add_argument("--project", default="",
                        help="工程文件路径（默认 <build-dir>/project.gal.json）")
    parser.add_argument("--out", default="", help="输出目录（默认 dist/<工程名>）")
    parser.add_argument("--no-assets", action="store_true", help="跳过资源目录复制（快速验证用）")
    parser.add_argument("--build-dir", default="build-app",
                        help="构建目录；正式分发请用 build-release（Release + 静态运行库）")
    args = parser.parse_args()

    global BUILD, PLAYER_EXE
    BUILD = os.path.join(ROOT, args.build_dir)
    PLAYER_EXE = os.path.join(BUILD, "gal_player.exe")

    if not os.path.exists(PLAYER_EXE):
        fail(f"找不到 {PLAYER_EXE}，请先执行: cmake --build {args.build_dir}")

    project_path = args.project or os.path.join(BUILD, "project.gal.json")
    if not os.path.exists(project_path):
        # 没有工程文件时用播放器自带的内置示例生成一份，保证导出流程可独立跑通。
        print(f"[信息] 未找到工程文件，生成内置示例: {project_path}")
        os.makedirs(os.path.dirname(os.path.abspath(project_path)), exist_ok=True)
        result = subprocess.run([PLAYER_EXE, "--dump-project", project_path], capture_output=True)
        if result.returncode != 0 or not os.path.exists(project_path):
            reason = (result.stderr or result.stdout or b"").decode("utf-8", "replace").strip()
            fail("生成示例工程失败: " + (reason or f"退出码 {result.returncode:#x}"
                                        "（0xc0000135 通常是缺少 SDL3.dll）"))

    name = project_name_of(project_path)
    out_dir = args.out or os.path.join(ROOT, "dist", safe_dir_name(name))
    out_dir = os.path.abspath(out_dir)

    # 只清理自己创建的导出目录：删之前确认它确实在 dist/ 之下。
    dist_root = os.path.join(ROOT, "dist")
    if os.path.isdir(out_dir):
        if not out_dir.startswith(os.path.abspath(dist_root) + os.sep):
            fail(f"拒绝清理非 dist 目录: {out_dir}")
        shutil.rmtree(out_dir)
    os.makedirs(out_dir, exist_ok=True)

    exe_name = safe_dir_name(name) + ".exe"
    shutil.copy2(PLAYER_EXE, os.path.join(out_dir, exe_name))
    shutil.copy2(project_path, os.path.join(out_dir, "project.gal.json"))

    # SDL3 是动态库：漏带 SDL3.dll 时双击只会弹"找不到 SDL3.dll"，且只有到别人机器上才发现。
    dlls, debug_crt = copy_runtime_dlls(out_dir, os.path.join(out_dir, exe_name))

    if debug_crt:
        print("[警告] 这是 Debug 构建，依赖调试版运行库: " + ", ".join(debug_crt))
        print("       这些 DLL 只有装过 Visual Studio 的机器才有，别人双击会报错。")
        print("       请用 Release + 静态运行库重新导出：")
        print("       cmake -S . -B build-release -DGAL_BUILD_APP=ON "
              "-DCMAKE_BUILD_TYPE=Release -DGAL_STATIC_RUNTIME=ON")
        print("       cmake --build build-release --target gal_player --config Release")
        print("       python tools/export_player.py --build-dir build-release")
        print("[可能不可分发] 本次导出仅适合本机验证。")
    elif not dlls:
        print("[警告] 没有拷贝任何 DLL，也没检出调试运行库——请确认这是静态运行库的 Release 包。")

    # 资源目录以仓库根的 assets/ 为准：构建目录里的 assets 只是历史遗留的手工拷贝，
    # 新开的 build-release 里并没有，按构建目录找会直接失败。
    assets_src = os.path.join(ROOT, "assets")
    if not os.path.isdir(assets_src):
        assets_src = os.path.join(BUILD, "assets")
    if not args.no_assets:
        if not os.path.isdir(assets_src):
            fail(f"找不到资源目录 {assets_src}（可用 --no-assets 跳过）")
        shutil.copytree(assets_src, os.path.join(out_dir, "assets"))

    readme = (
        f"{name}\n\n"
        "运行方式：双击本目录下的 " + exe_name + "\n\n"
        "操作：\n"
        "  空格 / 回车 / 鼠标左键   推进对白\n"
        "  Ctrl（按住）             跳过已读\n"
        "  Tab                      存档 / 读档\n"
        "  H                        回看\n"
        "  F1                       设置（音量 / 文字速度）\n"
        "  F5 / F9                  快速存档 / 快速读档（槽位 16）\n"
        "  Esc                      关闭当前窗口 / 退出\n"
    )
    with open(os.path.join(out_dir, "玩法说明.txt"), "w", encoding="utf-8") as handle:
        handle.write(readme)

    print(f"[完成] {out_dir}")
    print(f"       程序 {os.path.getsize(os.path.join(out_dir, exe_name)) / 1024 / 1024:.2f} MB"
          f" · 总计 {human_size(out_dir)}")


if __name__ == "__main__":
    main()
