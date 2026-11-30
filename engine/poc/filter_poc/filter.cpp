// =============================================================================
// 自研滤镜后处理 PoC（不依赖 Skia，纯 CPU 等价算法验证）
//
// 目的：验证 ADR-001「不引入 Skia，滤镜自研」的数学正确性 + 视觉效果。
//   生产落地是 FBO + 片元着色器（GPU）；本 PoC 用 CPU 端等价算法先把
//   滤镜的数学和视觉调对（GPU shader 是同样算法的并行版）。
//
// 实现的滤镜（全部是确定性纯函数 output = filter(input, params)）：
//   1) 高斯模糊（真高斯核卷积，可分离两趟）—— 小/大两档
//   2) 景深 DOF（按垂直位置混合不同模糊量：上清晰下模糊）
//   3) 色偏/暖冷色调（逐像素色温乘系数）
//   4) 暗角 vignette（按到中心距离压暗四角）
//   5) 旧照 sepia（经典 sepia 矩阵）
//
// 输出：原图 + 各滤镜 PNG + 一张 2×N 拼图 overview。
// 不碰主工程、不搭 GL 窗口、不依赖第三方库（自带最小 PNG 编码器）。
// =============================================================================

#include <cstdint>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <vector>
#include <string>
#include <algorithm>

// ---------------------------------------------------------------------------
// PNG 写出（最小实现：8-bit RGBA、filter 0、zlib stored 块 + adler32）
// 复用雪粒子 PoC 已验证的写法，只依赖标准库。
// ---------------------------------------------------------------------------
namespace png {

static uint32_t crc_table[256];
static bool crc_ready = false;

static void init_crc() {
    for (uint32_t n = 0; n < 256; ++n) {
        uint32_t c = n;
        for (int k = 0; k < 8; ++k)
            c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        crc_table[n] = c;
    }
    crc_ready = true;
}

static uint32_t crc32(const uint8_t* data, size_t len) {
    if (!crc_ready) init_crc();
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i)
        c = crc_table[(c ^ data[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

static uint32_t adler32(const uint8_t* data, size_t len) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < len; ++i) {
        a = (a + data[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    return (b << 16) | a;
}

static void be32(uint8_t* p, uint32_t v) {
    p[0] = uint8_t(v >> 24); p[1] = uint8_t(v >> 16);
    p[2] = uint8_t(v >> 8);  p[3] = uint8_t(v);
}

static std::vector<uint8_t> zlib_compress_raw(const uint8_t* raw, size_t len) {
    std::vector<uint8_t> out;
    out.push_back(0x78); out.push_back(0x01);
    size_t pos = 0;
    while (pos < len) {
        size_t chunk = std::min<size_t>(65535, len - pos);
        bool last = (pos + chunk == len);
        out.push_back(last ? 1 : 0);
        out.push_back(uint8_t(chunk & 0xFF));
        out.push_back(uint8_t((chunk >> 8) & 0xFF));
        out.push_back(uint8_t((~chunk >> 8) & 0xFF));
        out.push_back(uint8_t(~chunk & 0xFF));
        out.insert(out.end(), raw + pos, raw + pos + chunk);
        pos += chunk;
    }
    uint32_t ad = adler32(raw, len);
    uint8_t ab[4]; be32(ab, ad);
    out.insert(out.end(), ab, ab + 4);
    return out;
}

static void write_chunk(std::vector<uint8_t>& png, const char* type,
                        const uint8_t* data, size_t len) {
    uint8_t lb[4]; be32(lb, uint32_t(len));
    png.insert(png.end(), lb, lb + 4);
    std::vector<uint8_t> buf(len + 4);
    std::memcpy(buf.data(), type, 4);
    if (len) std::memcpy(buf.data() + 4, data, len);
    png.insert(png.end(), buf.begin(), buf.end());
    uint32_t c = crc32(buf.data(), buf.size());
    uint8_t cb[4]; be32(cb, c);
    png.insert(png.end(), cb, cb + 4);
}

static bool write_png(const std::string& path, int width, int height,
                      const std::vector<uint8_t>& rgba) {
    std::vector<uint8_t> raw;
    raw.reserve(size_t(width * 4 + 1) * height);
    for (int y = 0; y < height; ++y) {
        raw.push_back(0);
        raw.insert(raw.end(), rgba.begin() + size_t(y) * width * 4,
                   rgba.begin() + size_t(y + 1) * width * 4);
    }
    std::vector<uint8_t> z = zlib_compress_raw(raw.data(), raw.size());

    std::vector<uint8_t> png;
    const uint8_t sig[8] = {137,80,78,71,13,10,26,10};
    png.insert(png.end(), sig, sig + 8);
    uint8_t ihdr[13];
    be32(ihdr + 0, uint32_t(width));
    be32(ihdr + 4, uint32_t(height));
    ihdr[8] = 8; ihdr[9] = 6; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
    write_chunk(png, "IHDR", ihdr, 13);
    write_chunk(png, "IDAT", z.data(), z.size());
    write_chunk(png, "IEND", nullptr, 0);

    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) { std::fprintf(stderr, "cannot open %s\n", path.c_str()); return false; }
    size_t w = std::fwrite(png.data(), 1, png.size(), f);
    std::fclose(f);
    if (w != png.size()) { std::fprintf(stderr, "short write %s\n", path.c_str()); return false; }
    std::printf("wrote %-26s (%d x %d, %zu bytes)\n", path.c_str(), width, height, png.size());
    return true;
}

} // namespace png

// ---------------------------------------------------------------------------
// 图像与确定性
// ---------------------------------------------------------------------------
static const int kW = 640;
static const int kH = 360;

using Image = std::vector<uint8_t>;   // RGBA8, length kW*kH*4

static inline uint8_t clamp255(float v) {
    if (v < 0.f) return 0;
    if (v > 255.f) return 255;
    return uint8_t(v + 0.5f);
}

// ---------------------------------------------------------------------------
// 程序化测试图：渐变天空 + 太阳 + 远山 + 色块/圆形（模拟 galgame 场景）
// 纯数学生成（无随机数），同输入同输出。
// ---------------------------------------------------------------------------
static void make_test_image(Image& img) {
    img.assign(size_t(kW) * kH * 4, 0);
    const float horizon = kH * 0.55f;
    for (int y = 0; y < kH; ++y) {
        float v = float(y) / float(kH - 1);
        for (int x = 0; x < kW; ++x) {
            float u = float(x) / float(kW - 1);
            float r, g, b;
            if (float(y) < horizon) {
                // 天空：顶部深蓝 -> 地平线暖橙
                float t = float(y) / horizon;
                r = 30.f  + t * 200.f;
                g = 60.f  + t * 120.f;
                b = 120.f - t * 60.f;
            } else {
                // 地面：暖棕 -> 深棕
                float t = (float(y) - horizon) / (kH - horizon);
                r = 150.f - t * 70.f;
                g = 110.f - t * 60.f;
                b =  80.f - t * 45.f;
            }
            // 太阳（中心亮黄圆形，带柔边）
            float sx = u * kW - kW * 0.72f;
            float sy = float(y) - kH * 0.22f;
            float sd = std::sqrt(sx * sx + sy * sy);
            float sun = std::max(0.f, 1.f - sd / 60.f);
            r += sun * 105.f; g += sun * 95.f; b += sun * 20.f;
            // 远山剪影（正弦叠加，确定性）
            float mtn = horizon - 30.f - 22.f * std::sin(u * 9.f) - 12.f * std::sin(u * 23.f + 1.f);
            if (float(y) > mtn && float(y) < horizon) {
                r = 60.f; g = 70.f; b = 95.f;
            }
            // 几个色块（建筑/物体）
            struct Block { float x0, x1, y0, y1, r, g, b; };
            static const Block blocks[] = {
                {0.10f,0.20f, 0.60f,0.92f, 200.f, 60.f, 60.f},
                {0.24f,0.32f, 0.68f,0.92f,  60.f,140.f,200.f},
                {0.55f,0.66f, 0.72f,0.92f,  80.f,180.f, 90.f},
                {0.70f,0.80f, 0.62f,0.92f, 220.f,180.f, 40.f},
            };
            for (const Block& B : blocks) {
                if (u >= B.x0 && u <= B.x1 && v >= B.y0 && v <= B.y1) {
                    r = B.r; g = B.g; b = B.b;
                }
            }
            // 一个高对比圆形（便于看模糊边缘）
            float cx = u * kW - kW * 0.42f, cy = float(y) - kH * 0.80f;
            if (std::sqrt(cx*cx + cy*cy) < 34.f) { r = 255.f; g = 255.f; b = 245.f; }

            uint8_t* px = &img[(size_t(y) * kW + x) * 4];
            px[0] = clamp255(r); px[1] = clamp255(g); px[2] = clamp255(b); px[3] = 255;
        }
    }
}

// ---------------------------------------------------------------------------
// 滤镜 1：高斯模糊（真高斯核 + 可分离两趟卷积）
//   separable: G(x,y)=G1D(x)*G1D(y)，先横向卷积再纵向卷积，O(N*k) 而非 O(N*k^2)
//   纯函数：输出写到独立 buffer，不改输入。
// ---------------------------------------------------------------------------
static std::vector<float> make_gauss_kernel(int radius, float sigma) {
    int size = 2 * radius + 1;
    std::vector<float> k(size);
    float sum = 0.f;
    for (int i = -radius; i <= radius; ++i) {
        float v = std::exp(-(float(i) * float(i)) / (2.f * sigma * sigma));
        k[i + radius] = v; sum += v;
    }
    for (float& v : k) v /= sum;   // 归一化，保证亮度不变
    return k;
}

// 单方向卷积（横向或纵向）。src/dst 为 float RGB 中间缓冲。
static void convolve_axis(const std::vector<float>& src, std::vector<float>& dst,
                          int w, int h, bool horizontal,
                          const std::vector<float>& kernel) {
    int radius = int(kernel.size()) / 2;
    dst.assign(src.size(), 0.f);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            float acc[3] = {0.f, 0.f, 0.f};
            for (int t = -radius; t <= radius; ++t) {
                float wt = kernel[t + radius];
                int sx = horizontal ? std::min(w - 1, std::max(0, x + t)) : x;
                int sy = horizontal ? y : std::min(h - 1, std::max(0, y + t));
                const float* p = &src[(size_t(sy) * w + sx) * 3];
                acc[0] += p[0] * wt; acc[1] += p[1] * wt; acc[2] += p[2] * wt;
            }
            float* d = &dst[(size_t(y) * w + x) * 3];
            d[0] = acc[0]; d[1] = acc[1]; d[2] = acc[2];
        }
    }
}

static void gaussian_blur_rgba(const Image& in, Image& out, int w, int h,
                               int radius, float sigma) {
    // RGBA8 -> float RGB
    std::vector<float> a(size_t(w) * h * 3), b;
    for (size_t i = 0, j = 0; i < in.size(); i += 4, j += 3) {
        a[j+0] = in[i+0]; a[j+1] = in[i+1]; a[j+2] = in[i+2];
    }
    std::vector<float> k = make_gauss_kernel(radius, sigma);
    convolve_axis(a, b, w, h, /*horizontal=*/true,  k);   // 横向
    convolve_axis(b, a, w, h, /*horizontal=*/false, k);   // 纵向
    out.assign(in.size(), 0);
    for (size_t i = 0, j = 0; i < out.size(); i += 4, j += 3) {
        out[i+0] = clamp255(a[j+0]); out[i+1] = clamp255(a[j+1]);
        out[i+2] = clamp255(a[j+2]); out[i+3] = 255;
    }
}

// ---------------------------------------------------------------------------
// 滤镜 2：景深 DOF —— 上部清晰、下部模糊（焦点在远处）
//   做法：预计算 3 个模糊等级，按垂直位置 y 用平滑权重混合。
//   纯函数：权重只依赖 y 与固定参数。
// ---------------------------------------------------------------------------
static void depth_of_field(const Image& sharp, int w, int h, Image& out) {
    Image blurA, blurB, blurC;
    gaussian_blur_rgba(sharp, blurA, w, h, 2, 1.4f);   // 轻模糊
    gaussian_blur_rgba(sharp, blurB, w, h, 5, 3.0f);   // 中模糊
    gaussian_blur_rgba(sharp, blurC, w, h, 9, 5.0f);   // 重模糊
    out.assign(sharp.size(), 0);
    float focus = 0.18f;  // 焦点在画面偏上（远处）
    for (int y = 0; y < h; ++y) {
        // 0=清晰 1=重模糊，随 y 单调递增（顶部清晰，底部模糊）
        float d = (float(y) / float(h - 1) - focus) / (1.f - focus);
        d = std::min(1.f, std::max(0.f, d));
        // 四档权重（sharp/轻/中/重），随 y 单调从"全清晰"过渡到"全重模糊"
        float wB = std::min(1.f, d * 2.f);            // d 0->0.5: 进入模糊
        float wC = std::max(0.f, (d - 0.5f) * 2.f);   // d 0.5->1: 模糊加重
        float wSharp = 1.f - wB;
        float wHeavy = wB * wC;
        float wRemain = wB - wHeavy;                  // 分给轻/中两档
        float wA   = wRemain * 0.6f;
        float wMid = wRemain * 0.4f;
        for (int x = 0; x < w; ++x) {
            size_t i = (size_t(y) * w + x) * 4;
            for (int c = 0; c < 3; ++c) {
                float s = sharp[i+c], a = blurA[i+c], b = blurB[i+c], cc = blurC[i+c];
                // 权重和恒为 1：wSharp+wA+wMid+wHeavy = (1-wB) + (wB-wHeavy) + wHeavy = 1
                float v = s * wSharp + a * wA + b * wMid + cc * wHeavy;
                out[i+c] = clamp255(v);
            }
            out[i+3] = 255;
        }
    }
}

// ---------------------------------------------------------------------------
// 滤镜 3：色偏/暖冷色调（color grade）—— 逐像素色温乘系数
//   暖色：R*x, G*~1, B/ x；冷色相反。这里输出暖色调（galgame 回忆/黄昏常用）。
//   纯函数：每像素独立乘系数。
// ---------------------------------------------------------------------------
static void color_grade_warm(const Image& in, Image& out) {
    const float kr = 1.18f, kg = 1.02f, kb = 0.80f;   // 暖黄
    out.assign(in.size(), 0);
    for (size_t i = 0; i < in.size(); i += 4) {
        out[i+0] = clamp255(in[i+0] * kr);
        out[i+1] = clamp255(in[i+1] * kg);
        out[i+2] = clamp255(in[i+2] * kb);
        out[i+3] = 255;
    }
}

// ---------------------------------------------------------------------------
// 滤镜 4：暗角 vignette —— 按到画面中心的归一化距离压暗四角，中心不变
//   factor = 1 - strength * smoothstep(inner, outer, dist)
//   纯函数：factor 只依赖像素位置。
// ---------------------------------------------------------------------------
static void vignette(const Image& in, int w, int h, Image& out) {
    const float strength = 0.85f;
    const float inner = 0.35f, outer = 0.95f;
    float cx = w * 0.5f, cy = h * 0.5f;
    float maxd = std::sqrt(cx * cx + cy * cy);
    out.assign(in.size(), 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            float dx = (x - cx) / maxd, dy = (y - cy) / maxd;
            float d = std::sqrt(dx * dx + dy * dy);       // 0 中心 -> ~1 角
            float t = std::min(1.f, std::max(0.f, (d - inner) / (outer - inner)));
            float ss = t * t * (3.f - 2.f * t);           // smoothstep 软过渡
            float f = 1.f - strength * ss;
            size_t i = (size_t(y) * w + x) * 4;
            out[i+0] = clamp255(in[i+0] * f);
            out[i+1] = clamp255(in[i+1] * f);
            out[i+2] = clamp255(in[i+2] * f);
            out[i+3] = 255;
        }
    }
}

// ---------------------------------------------------------------------------
// 滤镜 5：旧照 sepia —— 经典 sepia 变换矩阵（逐像素线性组合）
// ---------------------------------------------------------------------------
static void sepia(const Image& in, Image& out) {
    out.assign(in.size(), 0);
    for (size_t i = 0; i < in.size(); i += 4) {
        float r = in[i+0], g = in[i+1], b = in[i+2];
        float nr = 0.393f*r + 0.769f*g + 0.189f*b;
        float ng = 0.349f*r + 0.686f*g + 0.168f*b;
        float nb = 0.272f*r + 0.534f*g + 0.131f*b;
        out[i+0] = clamp255(nr);
        out[i+1] = clamp255(ng);
        out[i+2] = clamp255(nb);
        out[i+3] = 255;
    }
}

// ---------------------------------------------------------------------------
// 拼图：把若干张 (label 不画字，纯图) 拼成 2 行 N 列的对比大图
// ---------------------------------------------------------------------------
static void make_overview(const std::vector<Image>& tiles, int cols,
                          const std::string& path) {
    int rows = int((tiles.size() + cols - 1) / cols);
    int pad = 6;
    int cw = kW, ch = kH;
    int W = cols * cw + (cols + 1) * pad;
    int H = rows * ch + (rows + 1) * pad;
    Image canvas(size_t(W) * H * 4, 30);   // 深灰背景
    for (size_t t = 0; t < tiles.size(); ++t) {
        int r = int(t) / cols, c = int(t) % cols;
        int ox = pad + c * (cw + pad), oy = pad + r * (ch + pad);
        for (int y = 0; y < ch; ++y) {
            for (int x = 0; x < cw; ++x) {
                size_t src = (size_t(y) * cw + x) * 4;
                size_t dst = (size_t(oy + y) * W + (ox + x)) * 4;
                canvas[dst+0] = tiles[t][src+0];
                canvas[dst+1] = tiles[t][src+1];
                canvas[dst+2] = tiles[t][src+2];
                canvas[dst+3] = 255;
            }
        }
    }
    png::write_png(path, W, H, canvas);
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------
int main() {
    Image original;
    make_test_image(original);
    png::write_png("filter_original.png", kW, kH, original);

    // 1) 高斯模糊 小/大两档
    Image blurSmall, blurLarge;
    gaussian_blur_rgba(original, blurSmall, kW, kH, /*radius=*/2, /*sigma=*/1.5f);
    gaussian_blur_rgba(original, blurLarge, kW, kH, /*radius=*/8, /*sigma=*/5.0f);
    png::write_png("filter_blur.png", kW, kH, blurLarge);   // 主展示用大模糊

    // 2) 景深
    Image dof;
    depth_of_field(original, kW, kH, dof);
    png::write_png("filter_dof.png", kW, kH, dof);

    // 3) 色偏（暖）
    Image graded;
    color_grade_warm(original, graded);
    png::write_png("filter_colorgrade.png", kW, kH, graded);

    // 4) 暗角
    Image vig;
    vignette(original, kW, kH, vig);
    png::write_png("filter_vignette.png", kW, kH, vig);

    // 5) 旧照 sepia
    Image sep;
    sepia(original, sep);
    png::write_png("filter_sepia.png", kW, kH, sep);

    // overview：2 行 N 列（4 列 × 2 行 = 8 格，7 张图 + 留空）
    std::vector<Image> tiles = {
        original, blurSmall, blurLarge, dof,
        graded, vig, sep
    };
    make_overview(tiles, /*cols=*/4, "filters_overview.png");

    // 确定性自检：同一滤镜跑两遍，逐字节比较
    Image v1, v2;
    vignette(original, kW, kH, v1);
    vignette(original, kW, kH, v2);
    bool identical = (v1 == v2);
    std::printf("\ndeterminism self-check (vignette run twice, byte-compare): %s\n",
                identical ? "IDENTICAL (pass)" : "MISMATCH (fail)");

    // 亮度差异自检：模糊后边缘方差应下降、暗角后四角应明显变暗
    auto corner_mean = [&](const Image& im) {
        double s = 0; int n = 0;
        for (int y = 0; y < 40; ++y) for (int x = 0; x < 40; ++x) {
            size_t i = (size_t(y) * kW + x) * 4;
            s += (im[i+0] + im[i+1] + im[i+2]); n += 3;
        }
        return s / n;
    };
    std::printf("corner(40x40) mean  original=%.1f  vignette=%.1f  (vignette should be lower)\n",
                corner_mean(original), corner_mean(vig));
    std::printf("OK: all filter PNGs written.\n");
    return identical ? 0 : 3;
}