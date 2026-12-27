#pragma once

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
    FastMono,      // A2 / DU waveform for quick UI/HUD feedback
    StandardText,  // GL16 / GLR16 waveform for crisp reading page turns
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
    uint64_t turns_since_full = 0;
    RefreshMode last_mode = RefreshMode::FullCleanup;
    Rect last_region{};
};

constexpr int kKoboLibraColourWidth = 1264;
constexpr int kKoboLibraColourHeight = 1680;
constexpr int kKoboLibraColourDpi = 300;

}  // namespace tome::hal
