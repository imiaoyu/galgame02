#!/usr/bin/env python3
"""同场景两截图逐像素相除，提取滤镜的纯乘性效应（消掉画面内容差异）。
用法: python tools/compare_filter_ratio.py <no_filter.png> <filter.png>
沿 16:9 舞台对角线输出 亮度比(filter/nofilter) 与 R/B 比 的径向剖面。
"""
import sys
sys.path.insert(0, __file__.rsplit('\\', 1)[0])
from compare_filter import load_png, lum, stage_center


def main():
    a_path, b_path = sys.argv[1], sys.argv[2]
    w, h, A = load_png(a_path)
    w2, h2, B = load_png(b_path)
    assert (w, h) == (w2, h2), 'size mismatch'

    cx, cy, sh = stage_center(w, h)
    half_w, half_h = w / 2.0, sh / 2.0

    bands = 8
    la = [0.0] * bands
    lb = [0.0] * bands
    ra = [0.0] * bands
    rb = [0.0] * bands
    n = [0] * bands
    steps = 240
    for _ in range(steps):
        for sx, sy in ((1, 1), (1, -1), (-1, 1), (-1, -1)):
            for k in range(bands):
                f = (k + 0.5) / bands
                px = min(w - 1, max(0, int(cx + sx * f * half_w * 0.97)))
                py = min(h - 1, max(0, int(cy + sy * f * half_h * 0.97)))
                La, Ra, Ga, Ba = lum(px, py, A)
                Lb, Rb, Gb, Bb = lum(px, py, B)
                la[k] += La
                lb[k] += Lb
                ra[k] += Ra / max(Ba, 1)
                rb[k] += Rb / max(Bb, 1)
                n[k] += 1
    print('band  r(center->corner)  lumRatio(f/nf)  warmthR/B(nf)  warmthR/B(f)')
    for k in range(bands):
        f = (k + 0.5) / bands
        print('  %.2f            %.3f          %.3f         %.3f' % (
            f, (lb[k] / max(la[k], 1e-6)), (ra[k] / n[k]), (rb[k] / n[k])))


if __name__ == '__main__':
    main()
