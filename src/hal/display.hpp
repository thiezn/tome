#pragma once

#include "hal/types.hpp"

#include <cstdint>

namespace tome::hal {

class DisplayHAL {
public:
    virtual ~DisplayHAL() = default;

    virtual int width() const = 0;
    virtual int height() const = 0;
    virtual int dpi() const = 0;

    // 32-bit XRGB8888 working canvas (byte order: B, G, R, X on little-endian)
    virtual uint32_t* framebuffer() = 0;
    virtual const uint32_t* framebuffer() const = 0;

    virtual bool dark_mode() const = 0;
    virtual void set_dark_mode(bool enabled) = 0;

    virtual int rotation() const { return 0; }
    virtual void set_rotation(int degrees) { (void)degrees; }

    // Kernel framebuffer rotation (Linux fb_var_screeninfo.rotate: 0..3).
    virtual int fb_rotate() const { return 1; }

    // Called after waking from hardware suspend or software standby.
    virtual void on_resume() {}

    virtual int full_refresh_interval() const = 0;
    virtual void set_full_refresh_interval(int turns) = 0;

    virtual void clear(uint8_t gray) = 0;
    virtual void flush(const Rect& region, RefreshMode mode) = 0;
    void flush_full(RefreshMode mode) { flush({0, 0, width(), height()}, mode); }

    // Low-latency direct-to-framebuffer stylus segment fast-path (uses WAVE_A2).
    virtual void draw_stylus_segment(int x0, int y0, int x1, int y1,
                                     int thickness, uint32_t color) {
        uint32_t* buf = framebuffer();
        const int w = width();
        const int h = height();
        if (!buf || w <= 0 || h <= 0 || thickness <= 0) return;
        const uint32_t c = color & 0x00FFFFFFu;
        int dx = (x1 > x0) ? (x1 - x0) : (x0 - x1);
        int sx = (x0 < x1) ? 1 : -1;
        int dy = -((y1 > y0) ? (y1 - y0) : (y0 - y1));
        int sy = (y0 < y1) ? 1 : -1;
        int err = dx + dy;
        int half = thickness / 2;

        int min_x = (x0 < x1 ? x0 : x1) - half;
        int min_y = (y0 < y1 ? y0 : y1) - half;
        int max_x = (x0 > x1 ? x0 : x1) + half + 1;
        int max_y = (y0 > y1 ? y0 : y1) + half + 1;

        int cx = x0;
        int cy = y0;
        while (true) {
            for (int oy = -half; oy <= half; ++oy) {
                int py = cy + oy;
                if (py < 0 || py >= h) continue;
                uint32_t* row = buf + static_cast<std::size_t>(py) * w;
                for (int ox = -half; ox <= half; ++ox) {
                    int px = cx + ox;
                    if (px < 0 || px >= w) continue;
                    row[px] = c;
                }
            }
            if (cx == x1 && cy == y1) break;
            int e2 = 2 * err;
            if (e2 >= dy) { err += dy; cx += sx; }
            if (e2 <= dx) { err += dx; cy += sy; }
        }

        Rect bbox = Rect{min_x, min_y, max_x - min_x + 1, max_y - min_y + 1}
                        .intersected({0, 0, w, h});
        if (!bbox.empty()) {
            flush(bbox, RefreshMode::FastStylus);
        }
    }

    virtual RefreshStats refresh_stats() const = 0;
};

}  // namespace tome::hal
