#pragma once

#include <cstddef>
#include <cstdint>

namespace tome::hal {

struct Rect {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;

    bool empty() const { return w <= 0 || h <= 0; }

    Rect intersected(const Rect& other) const {
        int x0 = x > other.x ? x : other.x;
        int y0 = y > other.y ? y : other.y;
        int x1 = (x + w) < (other.x + other.w) ? (x + w) : (other.x + other.w);
        int y1 = (y + h) < (other.y + other.h) ? (y + h) : (other.y + other.h);
        if (x1 <= x0 || y1 <= y0) return {};
        return {x0, y0, x1 - x0, y1 - y0};
    }
};

enum class RefreshMode {
    FastMono,      // DU waveform for quick UI/typing feedback
    FastStylus,    // A2 waveform for ultra-low-latency stylus strokes
    StandardText,  // GL16 / GLR16 waveform for crisp reading page turns
    Color,         // GLD16 / GLR16 waveform for Kaleido 3 color content
    FullCleanup    // GC16 waveform for full ghosting removal
};

enum class PixelFormat {
    Gray8,
    RGB565,
    RGBA8888
};

enum class OrientationLock {
    Unlocked = 0,
    Portrait = 1,
    Landscape = 2
};

struct RefreshStats {
    uint64_t partial_refreshes = 0;
    uint64_t full_refreshes = 0;
    uint64_t fast_refreshes = 0;
    uint64_t color_refreshes = 0;
    uint64_t stylus_flushes = 0;
    uint64_t skipped_noop_refreshes = 0;
    uint64_t pixels_updated = 0;
    uint64_t turns_since_full = 0;
    RefreshMode last_mode = RefreshMode::FullCleanup;
    Rect last_region{};
};

// Slate-style minimal dirty-region diffing: returns the tightest bounding box
// of pixels inside `clip` whose effective (post-dark-mode) RGB values differ
// between `cur` and `prev`. Returns an empty Rect when nothing changed.
inline Rect compute_dirty_rect(const uint32_t* cur, const uint32_t* prev,
                               int width, int height, const Rect& clip,
                               bool dark_mode) {
    if (!cur || !prev || width <= 0 || height <= 0) return {};
    Rect c = clip.intersected({0, 0, width, height});
    if (c.empty()) return {};

    int min_x = width;
    int min_y = height;
    int max_x = -1;
    int max_y = -1;
    const uint32_t inv_mask = dark_mode ? 0x00FFFFFFu : 0x00000000u;

    for (int y = c.y; y < c.y + c.h; ++y) {
        const std::size_t row = static_cast<std::size_t>(y) * static_cast<std::size_t>(width);
        int row_first = -1;
        int row_last = -1;
        for (int x = c.x; x < c.x + c.w; ++x) {
            uint32_t p = (cur[row + x] & 0x00FFFFFFu) ^ inv_mask;
            if (p != (prev[row + x] & 0x00FFFFFFu)) {
                row_first = x;
                break;
            }
        }
        if (row_first < 0) continue;
        for (int x = c.x + c.w - 1; x >= row_first; --x) {
            uint32_t p = (cur[row + x] & 0x00FFFFFFu) ^ inv_mask;
            if (p != (prev[row + x] & 0x00FFFFFFu)) {
                row_last = x;
                break;
            }
        }
        if (y < min_y) min_y = y;
        if (y > max_y) max_y = y;
        if (row_first < min_x) min_x = row_first;
        if (row_last > max_x) max_x = row_last;
    }

    if (max_x < min_x || max_y < min_y) return {};
    return {min_x, min_y, max_x - min_x + 1, max_y - min_y + 1};
}

constexpr int kKoboLibraColourWidth = 1264;
constexpr int kKoboLibraColourHeight = 1680;
constexpr int kKoboLibraColourDpi = 300;

}  // namespace tome::hal
