#ifdef TOME_HAS_KOBO_HAL

#include "hal/kobo/kobo_hal.hpp"

#include <fcntl.h>
#include <linux/fb.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>

namespace tome::hal::kobo {
namespace {

// Minimal MXCFB / Kobo E Ink ioctl definitions (compatible with Kobo MT8113 kernels).
struct mxcfb_rect {
    uint32_t top;
    uint32_t left;
    uint32_t width;
    uint32_t height;
};

struct mxcfb_alt_buffer_data {
    uint32_t phys_addr;
    uint32_t width;
    uint32_t height;
    struct mxcfb_rect alt_update_region;
};

struct mxcfb_update_data {
    struct mxcfb_rect update_region;
    uint32_t waveform_mode;
    uint32_t update_mode;
    uint32_t update_marker;
    int temp;
    unsigned int flags;
    struct mxcfb_alt_buffer_data alt_buffer_data;
};

constexpr unsigned long kMxcfbSendUpdate = _IOW('F', 0x2E, struct mxcfb_update_data);
constexpr unsigned long kMxcfbWaitForUpdateComplete = _IOW('F', 0x2F, uint32_t);

constexpr uint32_t kWaveformAuto = 257;
constexpr uint32_t kWaveformDu = 1;
constexpr uint32_t kWaveformGc16 = 2;
constexpr uint32_t kWaveformGl16 = 3;
constexpr uint32_t kUpdateModePartial = 0;
constexpr uint32_t kUpdateModeFull = 1;
constexpr int kTempUseAmbient = 0x1000;

}  // namespace

KoboDisplay::KoboDisplay(const std::string& fb_path, int full_refresh_interval)
    : fb_path_(fb_path), full_refresh_interval_(full_refresh_interval > 0 ? full_refresh_interval : 1) {}

KoboDisplay::~KoboDisplay() {
    if (fb_map_ && fb_map_ != MAP_FAILED) {
        munmap(fb_map_, fb_size_);
    }
    if (fd_ >= 0) {
        close(fd_);
    }
}

bool KoboDisplay::init() {
    fd_ = open(fb_path_.c_str(), O_RDWR | O_CLOEXEC);
    if (fd_ < 0) return false;

    fb_var_screeninfo vinfo{};
    fb_fix_screeninfo finfo{};
    if (ioctl(fd_, FBIOGET_VSCREENINFO, &vinfo) < 0 ||
        ioctl(fd_, FBIOGET_FSCREENINFO, &finfo) < 0) {
        close(fd_);
        fd_ = -1;
        return false;
    }

    width_ = static_cast<int>(vinfo.xres);
    height_ = static_cast<int>(vinfo.yres);
    bpp_ = vinfo.bits_per_pixel;
    line_length_ = finfo.line_length;
    fb_size_ = finfo.smem_len;

    fb_map_ = static_cast<uint8_t*>(
        mmap(nullptr, fb_size_, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0));
    if (fb_map_ == MAP_FAILED) {
        fb_map_ = nullptr;
        close(fd_);
        fd_ = -1;
        return false;
    }

    canvas_.assign(static_cast<std::size_t>(width_) * height_, 0x00FFFFFFu);
    return true;
}

void KoboDisplay::set_dark_mode(bool enabled) {
    if (dark_mode_ == enabled) return;
    dark_mode_ = enabled;
    flush_full(RefreshMode::FullCleanup);
}

void KoboDisplay::clear(uint8_t gray) {
    uint32_t px = (static_cast<uint32_t>(gray) << 16) |
                  (static_cast<uint32_t>(gray) << 8) |
                  static_cast<uint32_t>(gray);
    std::fill(canvas_.begin(), canvas_.end(), px);
}

void KoboDisplay::blit_region_to_fb(const Rect& r) {
    if (!fb_map_) return;

    for (int y = r.y; y < r.y + r.h; ++y) {
        const uint32_t* src_row = canvas_.data() + static_cast<std::size_t>(y) * width_;
        uint8_t* dst_row = fb_map_ + static_cast<std::size_t>(y) * line_length_;

        if (bpp_ == 32) {
            uint32_t* dst = reinterpret_cast<uint32_t*>(dst_row);
            for (int x = r.x; x < r.x + r.w; ++x) {
                uint32_t px = src_row[x] & 0x00FFFFFFu;
                if (dark_mode_) px = (~px) & 0x00FFFFFFu;
                dst[x] = px | 0xFF000000u;
            }
        } else if (bpp_ == 16) {
            uint16_t* dst = reinterpret_cast<uint16_t*>(dst_row);
            for (int x = r.x; x < r.x + r.w; ++x) {
                uint32_t px = src_row[x] & 0x00FFFFFFu;
                if (dark_mode_) px = (~px) & 0x00FFFFFFu;
                uint16_t red = static_cast<uint16_t>((px >> 19) & 0x1Fu);
                uint16_t grn = static_cast<uint16_t>((px >> 10) & 0x3Fu);
                uint16_t blu = static_cast<uint16_t>((px >> 3) & 0x1Fu);
                dst[x] = static_cast<uint16_t>((red << 11) | (grn << 5) | blu);
            }
        } else if (bpp_ == 8) {
            for (int x = r.x; x < r.x + r.w; ++x) {
                uint32_t px = src_row[x] & 0x00FFFFFFu;
                if (dark_mode_) px = (~px) & 0x00FFFFFFu;
                uint8_t red = static_cast<uint8_t>((px >> 16) & 0xFFu);
                uint8_t grn = static_cast<uint8_t>((px >> 8) & 0xFFu);
                uint8_t blu = static_cast<uint8_t>(px & 0xFFu);
                dst_row[x] = static_cast<uint8_t>((red * 77u + grn * 150u + blu * 29u) >> 8);
            }
        }
    }
}

void KoboDisplay::send_epd_update(const Rect& r, RefreshMode mode) {
    if (fd_ < 0) return;

    mxcfb_update_data upd{};
    upd.update_region.left = static_cast<uint32_t>(r.x);
    upd.update_region.top = static_cast<uint32_t>(r.y);
    upd.update_region.width = static_cast<uint32_t>(r.w);
    upd.update_region.height = static_cast<uint32_t>(r.h);
    upd.update_marker = update_marker_++;
    upd.temp = kTempUseAmbient;

    switch (mode) {
        case RefreshMode::FastMono:
            upd.waveform_mode = kWaveformDu;
            upd.update_mode = kUpdateModePartial;
            break;
        case RefreshMode::StandardText:
            upd.waveform_mode = kWaveformGl16;
            upd.update_mode = kUpdateModePartial;
            break;
        case RefreshMode::FullCleanup:
            upd.waveform_mode = kWaveformGc16;
            upd.update_mode = kUpdateModeFull;
            break;
    }

    if (ioctl(fd_, kMxcfbSendUpdate, &upd) < 0) {
        // Fallback for MTK/Kobo drivers expecting AUTO waveform.
        upd.waveform_mode = kWaveformAuto;
        (void)ioctl(fd_, kMxcfbSendUpdate, &upd);
    } else if (mode == RefreshMode::FullCleanup) {
        uint32_t marker = upd.update_marker;
        (void)ioctl(fd_, kMxcfbWaitForUpdateComplete, &marker);
    }
}

void KoboDisplay::flush(const Rect& region, RefreshMode mode) {
    Rect clipped = region.intersected({0, 0, width_, height_});
    if (clipped.empty()) return;

    RefreshMode effective = mode;
    if (mode == RefreshMode::StandardText &&
        stats_.turns_since_full + 1 >= static_cast<uint64_t>(full_refresh_interval_)) {
        effective = RefreshMode::FullCleanup;
    }

    blit_region_to_fb(clipped);
    send_epd_update(clipped, effective);

    if (effective == RefreshMode::FullCleanup) {
        ++stats_.full_refreshes;
        stats_.turns_since_full = 0;
    } else if (effective == RefreshMode::FastMono) {
        ++stats_.fast_refreshes;
        ++stats_.partial_refreshes;
    } else {
        ++stats_.partial_refreshes;
        ++stats_.turns_since_full;
    }
    stats_.last_mode = effective;
    stats_.last_region = clipped;
}

}  // namespace tome::hal::kobo

#endif  // TOME_HAS_KOBO_HAL
