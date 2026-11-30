// =============================================================================
// 确定性（deterministic）下雪粒子 PoC
//
// 核心思想：雪粒子的位置**不是**逐帧累积更新的状态，而是时间 t 的解析函数：
//     (x, y, size, alpha) = f(t, particle_seed)
// 任意时刻 t 直接算出每个粒子的位置，与是否逐帧播放无关，
// 因此存档读档 / 回看跳转 / 快进都能精确复现同一画面。
//
// 本程序：
//   1) 用固定随机种子生成 N 个粒子的静态参数（x0/y0/speed/drift/freq/phase/层）
//   2) 对给定 t 计算每个粒子的 (x, y, size, alpha)，软件光栅化到 RGBA8 帧缓冲
//   3) 把帧缓冲写成 PNG（自带最小 PNG 编码器，不依赖任何第三方库）
//   4) 对 t=0/1/2 各写一张 PNG；并做一次可复现性自检：
//      同一 t 计算两遍，逐字节比较位置数组，必须完全一致
//
// 编译：见 README.md（MSVC: cl /std:c++17 /utf-8 /O2 snow.cpp）
// =============================================================================

#include <cstdint>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <vector>
#include <string>
#include <random>
#include <algorithm>

// ---------------------------------------------------------------------------
// 1) PNG 写出（最小实现：8-bit RGBA、filter 0、zlib stored 块 + adler32）
//    只依赖标准库，避免引入第三方依赖。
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

// 把 raw RGBA 像素打包成 zlib 流（用 stored deflate 块，简单可靠）
static std::vector<uint8_t> zlib_compress_raw(const uint8_t* raw, size_t len) {
    std::vector<uint8_t> out;
    out.push_back(0x78); out.push_back(0x01); // zlib header, no compression
    size_t pos = 0;
    while (pos < len) {
        size_t chunk = std::min<size_t>(65535, len - pos);
        bool last = (pos + chunk == len);
        out.push_back(last ? 1 : 0);
        out.push_back(uint8_t(chunk & 0xFF));
        out.push_back(uint8_t((chunk >> 8) & 0xFF));
        out.push_back(uint8_t(~chunk & 0xFF));
        out.push_back(uint8_t((~chunk >> 8) & 0xFF));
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

// rgba: width*height*4，逐行从上到下
static bool write_png(const std::string& path, int width, int height,
                      const std::vector<uint8_t>& rgba) {
    // 加 filter byte（每行第一个字节 = 0 = None）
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
    ihdr[8] = 8;  // bit depth
    ihdr[9] = 6;  // color type RGBA
    ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
    write_chunk(png, "IHDR", ihdr, 13);
    write_chunk(png, "IDAT", z.data(), z.size());
    write_chunk(png, "IEND", nullptr, 0);

    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) { std::fprintf(stderr, "cannot open %s for write\n", path.c_str()); return false; }
    size_t w = std::fwrite(png.data(), 1, png.size(), f);
    std::fclose(f);
    if (w != png.size()) { std::fprintf(stderr, "short write to %s\n", path.c_str()); return false; }
    std::printf("wrote %s (%d x %d, %zu bytes)\n", path.c_str(), width, height, png.size());
    return true;
}

} // namespace png

// ---------------------------------------------------------------------------
// 2) 确定性雪粒子模型
// ---------------------------------------------------------------------------
static const int   kWidth      = 640;
static const int   kHeight     = 360;
static const int   kNumLayers  = 3;
static const int   kPerLayer   = 140;      // 每层粒子数
static const int   kNumParticles = kNumLayers * kPerLayer;

struct Particle {
    float x0, y0;        // 初始位置（像素）
    float speed;         // 下落速度（像素/秒）
    float drift;         // 水平摆动幅度（像素）
    float freq;          // 水平摆动角频率（rad/s）
    float phase;         // 水平摆动初相（rad）
    float size;          // 半径（像素）
    float alpha;         // 不透明度 0..1
    int   layer;         // 0=远 1=中 2=近
};

// 用固定种子的 PRNG 生成粒子的静态参数；种子固定 → 参数固定 → 任意 t 结果可复现
static std::vector<Particle> make_particles(uint32_t seed) {
    std::mt19937 rng(seed);
    auto u = [&](float lo, float hi) {
        return std::uniform_real_distribution<float>(lo, hi)(rng);
    };
    std::vector<Particle> ps(kNumParticles);
    int i = 0;
    for (int L = 0; L < kNumLayers; ++L) {
        for (int k = 0; k < kPerLayer; ++k, ++i) {
            Particle& p = ps[i];
            p.layer = L;
            p.x0 = u(0.f, float(kWidth));
            p.y0 = u(0.f, float(kHeight));
            // 近大远小 / 近快远慢：按层给不同区间
            switch (L) {
                case 0: // 远景：小、慢、淡
                    p.speed = u(18.f,  35.f);
                    p.size  = u(0.8f,  1.6f);
                    p.alpha = u(0.30f, 0.50f);
                    p.drift = u(4.f,   10.f);
                    p.freq  = u(0.6f,  1.2f);
                    break;
                case 1: // 中景
                    p.speed = u(40.f,  70.f);
                    p.size  = u(1.6f,  2.6f);
                    p.alpha = u(0.50f, 0.75f);
                    p.drift = u(8.f,   18.f);
                    p.freq  = u(0.9f,  1.8f);
                    break;
                default: // 近景：大、快、实
                    p.speed = u(80.f, 130.f);
                    p.size  = u(2.6f,  4.2f);
                    p.alpha = u(0.75f, 0.95f);
                    p.drift = u(14.f,  30.f);
                    p.freq  = u(1.2f,  2.4f);
                    break;
            }
            p.phase = u(0.f, 6.2831853f);
        }
    }
    return ps;
}

struct ScreenPos { float x, y, size, alpha; };

// ★ 核心：位置是时间 t 的解析函数，无任何跨帧累积状态
static ScreenPos evaluate(const Particle& p, float t) {
    ScreenPos s;
    s.y = std::fmod(p.y0 + p.speed * t, float(kHeight));        // 循环下落
    if (s.y < 0) s.y += float(kHeight);
    s.x = p.x0 + p.drift * std::sin(t * p.freq + p.phase);      // 正弦漂移
    // 水平环绕，保证出屏后从另一侧回来（仍是 t 的解析函数）
    s.x = std::fmod(s.x, float(kWidth));
    if (s.x < 0) s.x += float(kWidth);
    s.size  = p.size;
    s.alpha = p.alpha;
    return s;
}

// ---------------------------------------------------------------------------
// 3) 极简软件光栅化：把背景渐变 + 雪粒画到 RGBA8 帧缓冲
// ---------------------------------------------------------------------------
static void render_frame(std::vector<uint8_t>& fb, const std::vector<Particle>& ps,
                         float t) {
    fb.assign(size_t(kWidth) * kHeight * 4, 0);
    // 夜空渐变背景（上深下稍亮），模拟 galgame 夜景
    for (int y = 0; y < kHeight; ++y) {
        float v = float(y) / float(kHeight - 1);
        uint8_t r = uint8_t(18 + 14 * v);
        uint8_t g = uint8_t(22 + 18 * v);
        uint8_t b = uint8_t(40 + 26 * v);
        for (int x = 0; x < kWidth; ++x) {
            uint8_t* px = &fb[(size_t(y) * kWidth + x) * 4];
            px[0] = r; px[1] = g; px[2] = b; px[3] = 255;
        }
    }
    // 远 → 近绘制，近景覆盖远景，制造景深
    for (int L = 0; L < kNumLayers; ++L) {
        for (const Particle& p : ps) {
            if (p.layer != L) continue;
            ScreenPos s = evaluate(p, t);
            int cx = int(s.x + 0.5f), cy = int(s.y + 0.5f);
            int rad = std::max(1, int(s.size + 0.5f));
            int a = int(s.alpha * 255.f + 0.5f);
            for (int dy = -rad; dy <= rad; ++dy) {
                for (int dx = -rad; dx <= rad; ++dx) {
                    if (dx*dx + dy*dy > rad*rad) continue;
                    int X = cx + dx, Y = cy + dy;
                    if (X < 0 || X >= kWidth || Y < 0 || Y >= kHeight) continue;
                    // 边缘略微柔和（越靠边越透明）
                    float d = std::sqrt(float(dx*dx + dy*dy)) / float(rad);
                    int aa = int(a * (1.f - 0.5f * d));
                    uint8_t* px = &fb[(size_t(Y) * kWidth + X) * 4];
                    // 白雪 + source-over alpha 混合
                    px[0] = uint8_t((255 * aa + px[0] * (255 - aa)) / 255);
                    px[1] = uint8_t((255 * aa + px[1] * (255 - aa)) / 255);
                    px[2] = uint8_t((255 * aa + px[2] * (255 - aa)) / 255);
                    px[3] = 255;
                }
            }
        }
    }
}

// ---------------------------------------------------------------------------
// 4) main：渲染 t=0/1/2 三张 PNG，并做可复现性自检
// ---------------------------------------------------------------------------
int main() {
    const uint32_t kSeed = 20261130u; // 固定种子
    std::vector<Particle> ps = make_particles(kSeed);

    // 可复现性自检：同一 t 计算两遍，逐字节比较
    float test_t = 1.2345f;
    std::vector<ScreenPos> a(kNumParticles), b(kNumParticles);
    for (int i = 0; i < kNumParticles; ++i) a[i] = evaluate(ps[i], test_t);
    for (int i = 0; i < kNumParticles; ++i) b[i] = evaluate(ps[i], test_t);
    bool identical = (0 == std::memcmp(a.data(), b.data(), sizeof(ScreenPos) * kNumParticles));
    std::printf("reproducibility self-check (t=%.4f, two independent evaluations): %s\n",
                test_t, identical ? "IDENTICAL (pass)" : "MISMATCH (fail)");
    if (!identical) return 1;

    const float times[3] = {0.f, 1.f, 2.f};
    const char* names[3] = {"snow_t0.png", "snow_t1.png", "snow_t2.png"};
    std::vector<uint8_t> fb;
    for (int i = 0; i < 3; ++i) {
        render_frame(fb, ps, times[i]);
        if (!png::write_png(names[i], kWidth, kHeight, fb)) return 2;
    }

    // 输出一个小样本：同一粒子在三个 t 的位置，直观看到"在动"
    std::printf("\nsample particle #0 (layer %d) positions:\n", ps[0].layer);
    for (int i = 0; i < 3; ++i) {
        ScreenPos s = evaluate(ps[0], times[i]);
        std::printf("  t=%.0fs -> x=%.2f y=%.2f size=%.2f alpha=%.2f\n",
                    times[i], s.x, s.y, s.size, s.alpha);
    }
    std::printf("\nOK: 3 deterministic snow frames written.\n");
    return 0;
}