#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <vector>

namespace omg {
struct UiDirtyRect {
    std::uint32_t x, y, width, height;
};

// Static sheets own immutable RGBA. Live UI sheets own a top-left premultiplied
// BGRA8 buffer in rgba, with stable dimensions, srgb=false and clamp=true.
// Only the render thread may commit revisions, before calling Device::draw.
struct TextureImage {
    std::uint32_t width{}, height{};
    bool srgb{}; // Source encoding. Float RGB has already been linearized.
    bool clamp{}; // false repeats, true clamps to the edge
    std::vector<std::uint8_t> rgba;
    std::vector<float> rgba32f{};

    std::uint64_t uiRevision{}; // 0 = static, otherwise monotonically increasing
    std::vector<UiDirtyRect> uiDirty{};

    // Combine overlapping dirty rectangles for a single ordered GPU copy.
    // First use or a missed revision requires the entire current image.
    UiDirtyRect uploadRegion(std::uint64_t previous) const {
        if (!previous || previous + 1 != uiRevision || uiDirty.empty())
            return {0, 0, width, height};
        std::uint32_t x = width, y = height, endX{}, endY{};
        for (auto r : uiDirty) {
            x = std::min(x, r.x);
            y = std::min(y, r.y);
            endX = std::max(endX, r.x + r.width);
            endY = std::max(endY, r.y + r.height);
        }
        return {x, y, endX - x, endY - y};
    }

    bool floating() const { return !rgba32f.empty(); }
    std::span<const std::byte> bytes() const {
        return floating() ? std::as_bytes(std::span{rgba32f}) : std::as_bytes(std::span{rgba});
    }
    void validate() const {
        const auto pixels = std::uint64_t{width} * height;
        const auto stride = floating() ? 4 * sizeof(float) : 4;
        if (!pixels || pixels > std::numeric_limits<std::size_t>::max() / stride ||
            rgba.empty() == rgba32f.empty() || bytes().size() != pixels * stride)
            throw std::invalid_argument("invalid RGBA texture storage or dimensions");
    }
};
} // namespace omg
