#include "gal/game/texture_manager.h"

// 仅用于声明 gl* 函数原型（不调用任何 SDL3 功能）。
#include <SDL3/SDL_opengl.h>

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#define STB_IMAGE_IMPLEMENTATION
#include "stb/stb_image.h"

namespace gal::game {
namespace {

// 加载失败时返回的共享无效项（gl_texture == 0，valid() 为 false）。
const TextureInfo kInvalidTexture{};

// stb 解码出的第 0 行是图像顶部；原生 GL 上传时第 0 行落在 v=0（底部），
// 直接上传会上下颠倒。这里手动交换第 y 行与第 h-1-y 行，使图像顶部最终位于 v=1。
void flip_vertically(unsigned char* pixels, int width, int height) {
    const std::size_t row_bytes = static_cast<std::size_t>(width) * 4u;  // 强制 RGBA
    for (int y = 0; y < height / 2; ++y) {
        unsigned char* top = pixels + static_cast<std::size_t>(y) * row_bytes;
        unsigned char* bottom =
            pixels + static_cast<std::size_t>(height - 1 - y) * row_bytes;
        std::swap_ranges(top, top + row_bytes, bottom);
    }
}

} // namespace

TextureManager::~TextureManager() {
    clear();
}

const TextureInfo* TextureManager::load(const std::string& file_path) {
    if (file_path.empty()) {
        return &kInvalidTexture;
    }

    const auto cached = cache_.find(file_path);
    if (cached != cache_.end()) {
        return &cached->second;
    }

    int width = 0;
    int height = 0;
    int channels = 0;  // 源图通道数，用于判定 has_alpha
    unsigned char* pixels = nullptr;

#ifdef _WIN32
    // Windows 下 stbi_load(char*) 内部用 fopen，无法打开 UTF-8 中文路径
    // （如 "Character/女主1/..."）。改为宽字符读文件到内存，再用
    // stbi_load_from_memory 解码，彻底绕开窄字符路径限制。
    {
        const int wide_len = MultiByteToWideChar(CP_UTF8, 0, file_path.c_str(),
                                                  static_cast<int>(file_path.size()),
                                                  nullptr, 0);
        if (wide_len <= 0) return &kInvalidTexture;
        std::wstring wide_path(static_cast<std::size_t>(wide_len), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, file_path.c_str(),
                            static_cast<int>(file_path.size()),
                            wide_path.data(), wide_len);

        FILE* file = nullptr;
        if (_wfopen_s(&file, wide_path.c_str(), L"rb") != 0 || file == nullptr) {
            return &kInvalidTexture;
        }
        std::vector<unsigned char> bytes;
        char buffer[8192];
        std::size_t read = 0;
        while ((read = std::fread(buffer, 1, sizeof(buffer), file)) > 0) {
            bytes.insert(bytes.end(), buffer, buffer + read);
        }
        std::fclose(file);
        if (bytes.empty()) return &kInvalidTexture;
        pixels = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()),
                                       &width, &height, &channels, 4);
    }
#else
    pixels = stbi_load(file_path.c_str(), &width, &height, &channels, 4);
#endif

    if (pixels == nullptr || width <= 0 || height <= 0) {
        if (pixels != nullptr) {
            stbi_image_free(pixels);
        }
        return &kInvalidTexture;
    }

    flip_vertically(pixels, width, height);

    unsigned int texture = 0;
    glGenTextures(1, &texture);
    if (texture == 0) {
        stbi_image_free(pixels);
        return &kInvalidTexture;
    }

    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);  // 恢复状态，避免干扰其他 GL 使用者

    stbi_image_free(pixels);

    TextureInfo info;
    info.gl_texture = texture;
    info.width = width;
    info.height = height;
    info.has_alpha = (channels == 4 || channels == 2);

    const auto inserted = cache_.emplace(file_path, info);
    return &inserted.first->second;  // std::map 节点稳定，已有元素指针不失效
}

const TextureInfo* TextureManager::find(const std::string& file_path) const {
    const auto it = cache_.find(file_path);
    return it == cache_.end() ? nullptr : &it->second;
}

void TextureManager::clear() {
    if (cache_.empty()) {
        return;
    }

    std::vector<unsigned int> textures;
    textures.reserve(cache_.size());
    for (const auto& entry : cache_) {
        if (entry.second.gl_texture != 0) {
            textures.push_back(entry.second.gl_texture);
        }
    }
    if (!textures.empty()) {
        glDeleteTextures(static_cast<GLsizei>(textures.size()), textures.data());
    }
    cache_.clear();
}

std::size_t TextureManager::cache_size() const {
    return cache_.size();
}

} // namespace gal::game
