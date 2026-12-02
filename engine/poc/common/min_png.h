// =============================================================================
// min_png.h — 最小 PNG 编码器（header-only，零第三方依赖）
//
// 从 particle_snow / transition_poc / filter_poc 三个 PoC 中逐行重复的
// PNG 写出代码抽出来共享：8-bit RGBA、filter 0（None）、zlib stored deflate
// 块 + adler32，只依赖 C 标准库（cstdint / cstdio / cstring / vector / string）。
//
// 用法：
//     #include "../common/min_png.h"   // 从 poc/<name>/ 目录相对引用
//     std::vector<uint8_t> rgba;       // width*height*4，逐行从上到下
//     png::write_png("out.png", width, height, rgba);
//
// 所有函数均为 inline，可安全在多个翻译单元 include（各 PoC 都是单 TU）。
// CRC 表用函数局部 static，首次调用时惰性初始化一次，避免 ODR / 初始化顺序问题。
// =============================================================================
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h> // MultiByteToWideChar / _wfopen：中文路径宽字符打开
#endif

namespace png {

inline uint32_t crc32(const uint8_t* data, size_t len) {
    static uint32_t table[256];
    static bool ready = false;
    if (!ready) {
        for (uint32_t n = 0; n < 256; ++n) {
            uint32_t c = n;
            for (int k = 0; k < 8; ++k)
                c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            table[n] = c;
        }
        ready = true;
    }
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i)
        c = table[(c ^ data[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

inline uint32_t adler32(const uint8_t* data, size_t len) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < len; ++i) {
        a = (a + data[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    return (b << 16) | a;
}

inline void be32(uint8_t* p, uint32_t v) {
    p[0] = uint8_t(v >> 24); p[1] = uint8_t(v >> 16);
    p[2] = uint8_t(v >> 8);  p[3] = uint8_t(v);
}

// 把 raw RGBA 像素打包成 zlib 流（用 stored deflate 块，简单可靠）
inline std::vector<uint8_t> zlib_compress_raw(const uint8_t* raw, size_t len) {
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

inline void write_chunk(std::vector<uint8_t>& png, const char* type,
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
inline bool write_png(const std::string& path, int width, int height,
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
    const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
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

    // 中文路径：窄字符 fopen 按 ACP 解释会打不开（写 PNG 失败）。
    // Windows 走 _wfopen + MultiByteToWideChar 宽字符（自包含，零新依赖）；
    // 其他平台 fopen 直接用（执行字符集即 UTF-8）。
#ifdef _WIN32
    const int wlen = MultiByteToWideChar(CP_UTF8, 0, path.c_str(),
                                         static_cast<int>(path.size()), nullptr, 0);
    std::wstring wpath(static_cast<std::size_t>(wlen > 0 ? wlen : 0), L'\0');
    if (wlen > 0) {
        MultiByteToWideChar(CP_UTF8, 0, path.c_str(), static_cast<int>(path.size()),
                            &wpath[0], wlen);
    }
    FILE* f = wlen > 0 ? _wfopen(wpath.c_str(), L"wb") : nullptr;
#else
    FILE* f = std::fopen(path.c_str(), "wb");
#endif
    if (!f) { std::fprintf(stderr, "cannot open %s for write\n", path.c_str()); return false; }
    size_t w = std::fwrite(png.data(), 1, png.size(), f);
    std::fclose(f);
    if (w != png.size()) { std::fprintf(stderr, "short write to %s\n", path.c_str()); return false; }
    std::printf("wrote %s (%d x %d, %zu bytes)\n", path.c_str(), width, height, png.size());
    return true;
}

} // namespace png