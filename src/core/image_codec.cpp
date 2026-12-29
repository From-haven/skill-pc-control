#include "core/image_codec.h"

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_RESIZE_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image.h"
#include "stb_image_resize2.h"
#include "stb_image_write.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

namespace pc::img {

namespace {
void writeCallback(void* ctx, void* data, int size) {
    auto* out = static_cast<std::vector<uint8_t>*>(ctx);
    const auto* bytes = static_cast<const uint8_t*>(data);
    out->insert(out->end(), bytes, bytes + size);
}
} // namespace

std::optional<RawImage> loadFromFile(const std::string& path) {
    int w = 0, h = 0, ch = 0;
    uint8_t* px = stbi_load(path.c_str(), &w, &h, &ch, 3);
    if (!px) return std::nullopt;
    RawImage out;
    out.width = w;
    out.height = h;
    out.channels = 3;
    out.pixels.assign(px, px + static_cast<size_t>(w) * h * 3);
    stbi_image_free(px);
    return out;
}

std::optional<RawImage> loadFromMemory(const uint8_t* data, size_t len) {
    int w = 0, h = 0, ch = 0;
    uint8_t* px = stbi_load_from_memory(data, static_cast<int>(len), &w, &h, &ch, 3);
    if (!px) return std::nullopt;
    RawImage out;
    out.width = w;
    out.height = h;
    out.channels = 3;
    out.pixels.assign(px, px + static_cast<size_t>(w) * h * 3);
    stbi_image_free(px);
    return out;
}

RawImage crop(const RawImage& src, const Rect& region) {
    if (src.empty()) return {};
    int x0 = std::clamp(region.x, 0, src.width);
    int y0 = std::clamp(region.y, 0, src.height);
    int x1 = std::clamp(region.x + region.w, 0, src.width);
    int y1 = std::clamp(region.y + region.h, 0, src.height);
    int cw = x1 - x0;
    int ch = y1 - y0;
    if (cw <= 0 || ch <= 0) return {};

    RawImage dst;
    dst.width = cw;
    dst.height = ch;
    dst.channels = src.channels;
    dst.pixels.resize(static_cast<size_t>(cw) * ch * src.channels);

    const size_t row_bytes = static_cast<size_t>(cw) * src.channels;
    for (int y = 0; y < ch; ++y) {
        const uint8_t* srow = src.pixels.data() +
            (static_cast<size_t>(y0 + y) * src.width + x0) * src.channels;
        uint8_t* drow = dst.pixels.data() + static_cast<size_t>(y) * row_bytes;
        std::memcpy(drow, srow, row_bytes);
    }
    return dst;
}

RawImage resizeToMaxWidth(const RawImage& src, int max_width) {
    if (src.empty() || max_width <= 0 || src.width <= max_width) {
        return src;
    }
    const int new_w = max_width;
    const int new_h = std::max(
        1, static_cast<int>(std::lround(static_cast<double>(src.height) * new_w / src.width)));

    RawImage dst;
    dst.width = new_w;
    dst.height = new_h;
    dst.channels = src.channels;
    dst.pixels.resize(static_cast<size_t>(new_w) * new_h * src.channels);

    auto layout = (src.channels == 4) ? STBIR_RGBA : STBIR_RGB;
    stbir_resize_uint8_linear(
        src.pixels.data(), src.width, src.height, 0,
        dst.pixels.data(), new_w, new_h, 0,
        layout);
    return dst;
}

std::optional<EncodedImage> encodeToMemory(const RawImage& img,
                                           const std::string& format,
                                           int jpeg_quality) {
    if (img.empty()) return std::nullopt;
    EncodedImage out;
    out.width = img.width;
    out.height = img.height;
    out.bytes.reserve(static_cast<size_t>(img.width) * img.height / 4);

    int ok = 0;
    if (format == "png") {
        out.mime_type = "image/png";
        ok = stbi_write_png_to_func(writeCallback, &out.bytes,
                                    img.width, img.height, img.channels,
                                    img.pixels.data(), img.width * img.channels);
    } else {
        out.mime_type = "image/jpeg";
        const int q = std::clamp(jpeg_quality, 10, 100);
        ok = stbi_write_jpg_to_func(writeCallback, &out.bytes,
                                    img.width, img.height, img.channels,
                                    img.pixels.data(), q);
    }
    if (!ok || out.bytes.empty()) return std::nullopt;
    return out;
}

bool saveBytes(const std::string& path, const std::vector<uint8_t>& bytes) {
    std::ofstream ofs(path, std::ios::binary);
    if (!ofs) return false;
    ofs.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(ofs);
}

} // namespace pc::img
