#pragma once

#include "platform/interfaces.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pc::img {

struct EncodedImage {
    std::vector<uint8_t> bytes;
    std::string mime_type; // "image/jpeg" or "image/png"
    int width = 0;
    int height = 0;
};

// Load PNG/JPEG from file into 3-channel RGB RawImage.
std::optional<RawImage> loadFromFile(const std::string& path);

// Load PNG/JPEG from memory buffer into 3-channel RGB RawImage.
std::optional<RawImage> loadFromMemory(const uint8_t* data, size_t len);

// Crop image to rect (clamped to bounds).
RawImage crop(const RawImage& src, const Rect& region);

// Downscale image if width > max_width (preserves aspect ratio).
RawImage resizeToMaxWidth(const RawImage& src, int max_width);

// Encode RGB RawImage directly into memory (no temp files on disk!).
// format: "jpeg" (default, 3-5x smaller) or "png".
std::optional<EncodedImage> encodeToMemory(const RawImage& img,
                                           const std::string& format = "jpeg",
                                           int jpeg_quality = 82);

// Optionally dump encoded image to disk (for debug/CLI --save).
bool saveBytes(const std::string& path, const std::vector<uint8_t>& bytes);

} // namespace pc::img
