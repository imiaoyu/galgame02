"""资源打包工具（D-02）。

把工程的 assets/ 目录打包成一个 pak 归档，带每文件 SHA-256 哈希校验，
用于分发时防止资源被随手改/拷走，并支持增量更新差分。

产出结构（JSON 容器，人类可读、可 diff）：
    <out>.pak.json
    {
      "format": "gal-pak",
      "format_version": 1,
      "created_at": "2026-12-03T...",
      "file_count": N,
      "total_bytes": M,
      "files": [
        {"path": "image/foo.png", "size": 12345, "sha256": "..."},
        ...
      ]
    }

用法:
    python tools/pack_resources.py --project my.gal.json            # 打包到 my.gal.pak.json
    python tools/pack_resources.py --assets assets --out bundle
    python tools/pack_resources.py --verify my.gal.pak.json         # 校验已打包资源

设计说明：
    - 归档用 JSON 而非自定义二进制：可读、可 diff、可被引擎 JSON 解析器直接读。
      资源本体仍按相对路径存放（pak 记录路径+大小+哈希），这样"打包"的本质是
      生成一份带完整性校验的清单，导出时随包分发，加载时可校验资源未被篡改/缺失。
    - 哈希用 SHA-256：防篡改，也用于增量更新时判断文件是否真的变了（差分更新）。
"""

import argparse
import datetime
import hashlib
import json
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# 打包时忽略的文件（编辑器/系统垃圾）
IGNORE_NAMES = {".DS_Store", "Thumbs.db", "desktop.ini"}
IGNORE_SUFFIXES = (".tmp", ".bak", ".swp")


def fail(message):
    print("[错误] " + message)
    sys.exit(1)


def sha256_of_file(path):
    """流式计算文件 SHA-256，返回十六进制摘要。"""
    hasher = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(65536), b""):
            hasher.update(chunk)
    return hasher.hexdigest()


def should_ignore(name):
    """判断文件是否应被忽略（系统垃圾/临时文件）。"""
    if name in IGNORE_NAMES:
        return True
    return name.endswith(IGNORE_SUFFIXES)


def collect_files(assets_dir):
    """递归收集 assets 下所有应打包的文件，返回相对路径列表（正斜杠，稳定排序）。"""
    collected = []
    for dirpath, _dirnames, filenames in os.walk(assets_dir):
        for name in filenames:
            if should_ignore(name):
                continue
            full = os.path.join(dirpath, name)
            rel = os.path.relpath(full, assets_dir).replace(os.sep, "/")
            collected.append((rel, full))
    # 稳定排序：按相对路径，保证同内容产出可 diff
    collected.sort(key=lambda item: item[0])
    return collected


def pack(assets_dir, out_path):
    """打包 assets 目录，写出 pak 清单 JSON。"""
    if not os.path.isdir(assets_dir):
        fail("资源目录不存在: " + assets_dir)

    files = collect_files(assets_dir)
    entries = []
    total_bytes = 0
    for rel, full in files:
        size = os.path.getsize(full)
        digest = sha256_of_file(full)
        entries.append({"path": rel, "size": size, "sha256": digest})
        total_bytes += size

    manifest = {
        "format": "gal-pak",
        "format_version": 1,
        "created_at": datetime.datetime.now().isoformat(timespec="seconds"),
        "source_dir": os.path.relpath(assets_dir, ROOT).replace(os.sep, "/"),
        "file_count": len(entries),
        "total_bytes": total_bytes,
        "files": entries,
    }

    with open(out_path, "w", encoding="utf-8") as handle:
        json.dump(manifest, handle, ensure_ascii=False, indent=2)
        handle.write("\n")

    print(f"[打包] {len(entries)} 个文件，共 {total_bytes} 字节 -> {out_path}")
    return manifest


def verify(pak_path, assets_dir=None):
    """校验 pak 清单里的资源是否都存在且哈希匹配。返回缺失/被改的文件列表。"""
    if not os.path.isfile(pak_path):
        fail("pak 清单不存在: " + pak_path)

    with open(pak_path, "r", encoding="utf-8") as handle:
        manifest = json.load(handle)

    if manifest.get("format") != "gal-pak":
        fail("不是有效的 gal-pak 清单: " + pak_path)

    # 资源根目录：优先用命令行给的，否则按清单里的 source_dir 相对工程根推导
    if assets_dir is None:
        source_dir = manifest.get("source_dir", "assets/")
        assets_dir = os.path.join(ROOT, source_dir)

    missing = []
    modified = []
    for entry in manifest.get("files", []):
        rel = entry["path"]
        full = os.path.join(assets_dir, rel.replace("/", os.sep))
        if not os.path.isfile(full):
            missing.append(rel)
            continue
        actual = sha256_of_file(full)
        if actual != entry.get("sha256"):
            modified.append(rel)

    return missing, modified


def main():
    parser = argparse.ArgumentParser(description="资源打包（pak 清单 + SHA-256 校验）")
    parser.add_argument("--assets", help="资源目录（默认 <工程>/assets）")
    parser.add_argument("--project", help="工程 JSON，用于推导 assets 目录与输出名")
    parser.add_argument("--out", help="输出 pak 清单路径")
    parser.add_argument("--verify", help="校验模式：校验该 pak 清单对应的资源")
    args = parser.parse_args()

    # 校验模式
    if args.verify:
        missing, modified = verify(args.verify, args.assets)
        if not missing and not modified:
            print("[校验通过] 所有资源存在且未被改动")
            return
        for rel in missing:
            print("[缺失] " + rel)
        for rel in modified:
            print("[被改动] " + rel)
        sys.exit(1)

    # 打包模式：推导 assets 目录
    assets_dir = args.assets
    out_path = args.out
    if assets_dir is None:
        if args.project:
            project_path = os.path.abspath(args.project)
            project_dir = os.path.dirname(project_path)
            assets_dir = os.path.join(project_dir, "assets")
            if out_path is None:
                base = os.path.splitext(project_path)[0]
                out_path = base + ".pak.json"
        else:
            assets_dir = os.path.join(ROOT, "assets")
    if out_path is None:
        out_path = os.path.abspath("assets.pak.json")

    pack(assets_dir, out_path)


if __name__ == "__main__":
    main()
