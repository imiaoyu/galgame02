#!/usr/bin/env python3
"""对比两张真机截图的暗角/色偏（径向亮度剖面 + 中心暖度）。
用法: python tools/compare_filter.py <no_filter.png> <filter.png>
纯标准库（自带 PNG 解码），不依赖 PIL。
"""
import sys
import zlib
import struct


def load_png(p):
    d = open(p, 'rb').read()
    assert d[:8] == b'\x89PNG\r\n\x1a\n', 'not png'
    i = 8
    w = h = 0
    idat = b''
    while i < len(d):
        ln = struct.unpack('>I', d[i:i+4])[0]
        t = d[i+4:i+8]
        data = d[i+8:i+8+ln]
        if t == b'IHDR':
            w, h = struct.unpack('>II', data[:8])
        elif t == b'IDAT':
            idat += data
        i += 12 + ln
    raw = zlib.decompress(idat)
    bpp = 3
    stride = w * bpp
    rows = []
    prev = [0] * stride
    pos = 0
    for _ in range(h):
        f = raw[pos]
        pos += 1
        line = list(raw[pos:pos + stride])
        pos += stride
        for x in range(stride):
            a = line[x - bpp] if x >= bpp else 0
            b = prev[x]
            c = prev[x - bpp] if x >= bpp else 0
            if f == 1:
                line[x] = (line[x] + a) & 255
            elif f == 2:
                line[x] = (line[x] + b) & 255
            elif f == 3:
                line[x] = (line[x] + (a + b) // 2) & 255
            elif f == 4:
                pp = a + b - c
                pa, pb, pc = abs(pp - a), abs(pp - b), abs(pp - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                line[x] = (line[x] + pr) & 255
        prev = line
        rows.append(line)
    return w, h, rows


def lum(px, py, rows):
    o = px * 3
    r, g, b = rows[py][o], rows[py][o + 1], rows[py][o + 2]
    return 0.299 * r + 0.587 * g + 0.114 * b, r, g, b


def stage_center(w, h):
    # 截图含标题栏；16:9 舞台宽=窗口宽，垂直居中于客户区。用底部对齐近似。
    sh = int(w / 16 * 9)
    top = max(0, (h - sh) // 2)
    return w // 2, top + sh // 2, sh


def radial_profile(w, h, rows, bands=6):
    cx, cy, sh = stage_center(w, h)
    half_w, half_h = w / 2.0, sh / 2.0
    acc = [[0, 0.0] for _ in range(bands)]
    steps = 240
    for _ in range(steps):
        for sx, sy in ((1, 1), (1, -1), (-1, 1), (-1, -1)):
            for k in range(bands):
                f = (k + 0.5) / bands
                px = min(w - 1, max(0, int(cx + sx * f * half_w * 0.97)))
                py = min(h - 1, max(0, int(cy + sy * f * half_h * 0.97)))
                L, _, _, _ = lum(px, py, rows)
                acc[k][0] += 1
                acc[k][1] += L
    return [(s[1] / s[0] if s[0] else 0) for s in acc]


def center_warm(w, h, rows):
    cx, cy, _ = stage_center(w, h)
    r = g = b = n = 0
    for yy in range(max(0, cy - 30), cy + 30):
        for xx in range(max(0, cx - 40), cx + 40):
            _, R, G, B = lum(xx, yy, rows)
            r += R
            g += G
            b += B
            n += 1
    return r / n, g / n, b / n


def main():
    a_path, b_path = sys.argv[1], sys.argv[2]
    for name, p in (('NOFILTER', a_path), ('FILTER  ', b_path)):
        w, h, rows = load_png(p)
        prof = radial_profile(w, h, rows)
        c = center_warm(w, h, rows)
        ratio = prof[-1] / max(prof[0], 1e-6)
        print(name, '%dx%d' % (w, h))
        print('  径向亮度(中心->角, 6带):', ' '.join('%.0f' % v for v in prof))
        print('  角/心亮度比=%.2f   中心RGB=(%.0f,%.0f,%.0f) R/B=%.3f'
              % (ratio, c[0], c[1], c[2], c[0] / max(c[2], 1)))


if __name__ == '__main__':
    main()
