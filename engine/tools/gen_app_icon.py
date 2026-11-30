"""从已有 PNG 素材生成应用图标 app.ico（多尺寸 16/32/48/256）。

源图是竖版立绘（女主1），直接缩成正方形会变形；这里取头部区域做正方形裁切，
再交给 Pillow 生成多尺寸 ICO，让资源管理器/任务栏/窗口都能显示清晰图标。

用法（在 engine/ 目录下）:
    python tools/gen_app_icon.py [源PNG] [输出ICO]

默认:
    源:   assets/Character/女主1/VirtualTiesCharacter_01.png
    输出: resources/app.ico

产物 resources/app.ico 须提交进版本控制（不是临时目录）。
"""

import os
import sys

from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_SRC = os.path.join(ROOT, "assets", "Character", "女主1",
                           "VirtualTiesCharacter_01.png")
DEFAULT_OUT = os.path.join(ROOT, "resources", "app.ico")
SIZES = [16, 32, 48, 256]


def square_crop(img):
    """从竖版立绘里裁出头部正方形区域：取顶部一段，居中，避免整张缩放变形。

    头部约占立绘上部，取边长 = 图宽（保证能铺满），再向上留一点余量。
    """
    w, h = img.size
    side = min(w, h)
    # 竖图：横向铺满，纵向从顶部往下裁（头部在上面）
    left = (w - side) // 2
    top = 0 if h > w else (h - side) // 2
    return img.crop((left, top, left + side, top + side))


def main():
    src = sys.argv[1] if len(sys.argv) > 1 else DEFAULT_SRC
    out = sys.argv[2] if len(sys.argv) > 2 else DEFAULT_OUT

    if not os.path.exists(src):
        print("[错误] 源图不存在: " + src)
        sys.exit(1)

    img = Image.open(src).convert("RGBA")
    cropped = square_crop(img)

    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    # 生成各尺寸并交给 Pillow 打包成单一 .ico（含多尺寸位图）
    frames = [cropped.resize((s, s), Image.LANCZOS) for s in SIZES]
    frames[-1].save(out, format="ICO",
                    sizes=[(s, s) for s in SIZES])

    print("[完成] " + out + "  尺寸: " + ", ".join(str(s) for s in SIZES))
    print("       源图: " + src + " (" + str(img.size) + ")")


if __name__ == "__main__":
    main()
