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

    virtual RefreshStats refresh_stats() const = 0;
};

}  // namespace tome::hal
