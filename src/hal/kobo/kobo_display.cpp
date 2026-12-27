#ifdef TOME_HAS_KOBO_HAL

#include "hal/kobo/kobo_hal.hpp"

#include <fcntl.h>
#include <linux/fb.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>

namespace tome::hal::kobo {
namespace {

// MediaTek MT8113 (Kobo Libra Colour / Monza, Clara Colour, Clara BW) hwtcon ioctl definitions.
struct hwtcon_rect {
    uint32_t top;
    uint32_t left;
    uint32_t width;
    uint32_t height;
};

struct hwtcon_update_marker_data {
    uint32_t update_marker;
    uint32_t collision_test;
};

struct hwtcon_update_data {
    struct hwtcon_rect update_region;
    uint32_t waveform_mode;
    uint32_t update_mode;
    uint32_t update_marker;
    unsigned int flags;
    int dither_mode;
};

static_assert(sizeof(hwtcon_update_data) == 36, "hwtcon_update_data must be 36 bytes");
static_assert(sizeof(hwtcon_update_marker_data) == 8, "hwtcon_update_marker_data must be 8 bytes");

constexpr unsigned long kHwtconSendUpdate = _IOW('F', 0x2E, struct hwtcon_update_data);
constexpr unsigned long kHwtconWaitForUpdateSubmission = _IOW('F', 0x37, uint32_t);
constexpr unsigned long kHwtconWaitForUpdateComplete =
    _IOWR('F', 0x2F, struct hwtcon_update_marker_data);

// Legacy NXP/Freescale MXCFB ioctl definitions (fallback for non-MTK Kobos).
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

// MediaTek MT8113 (Kobo Libra Colour / Monza, Clara Colour, Clara BW) hwtcon waveforms.
constexpr uint32_t kWaveformInit = 0;
constexpr uint32_t kWaveformDu = 1;
constexpr uint32_t kWaveformGc16 = 2;
constexpr uint32_t kWaveformGl16 = 3;
constexpr uint32_t kWaveformGlr16 = 4;
constexpr uint32_t kWaveformGld16 = 5;
constexpr uint32_t kWaveformA2 = 6;
constexpr uint32_t kWaveformAuto = 257;
constexpr uint32_t kUpdateModePartial = 0;
constexpr uint32_t kUpdateModeFull = 1;
constexpr int kTempUseAmbient = 0x1000;

Rect align_rect_2px(const Rect& r, int max_w, int max_h) {
    if (r.empty()) return {};
    int x0 = r.x & ~1;
    int y0 = r.y & ~1;
    int x1 = std::min(max_w, (r.x + r.w + 1) & ~1);
    int y1 = std::min(max_h, (r.y + r.h + 1) & ~1);
    if (x1 <= x0 || y1 <= y0) return {};
    return {x0, y0, x1 - x0, y1 - y0};
}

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
    if (fd_ < 0) {
        std::fprintf(stderr, "[KoboDisplay] open(%s) failed: %s\n",
                     fb_path_.c_str(), std::strerror(errno));
        return false;
    }

    fb_var_screeninfo vinfo{};
    fb_fix_screeninfo finfo{};
    if (ioctl(fd_, FBIOGET_VSCREENINFO, &vinfo) < 0 ||
        ioctl(fd_, FBIOGET_FSCREENINFO, &finfo) < 0) {
        std::fprintf(stderr, "[KoboDisplay] FBIOGET_* failed: %s\n", std::strerror(errno));
        close(fd_);
        fd_ = -1;
        return false;
    }

    phys_width_ = static_cast<int>(vinfo.xres);
    phys_height_ = static_cast<int>(vinfo.yres);
    width_ = phys_width_;
    height_ = phys_height_;
    bpp_ = vinfo.bits_per_pixel;
    line_length_ = finfo.line_length;
    fb_size_ = finfo.smem_len;
    fb_rotate_ = static_cast<int>(vinfo.rotate & 3);
    is_hwtcon_ = (std::strstr(finfo.id, "hwtcon") != nullptr);

    // Use active visible framebuffer slice if valid.
    if ((static_cast<std::size_t>(vinfo.yoffset) + static_cast<std::size_t>(height_)) *
            line_length_ <= fb_size_) {
        yoffset_ = vinfo.yoffset;
    } else {
        yoffset_ = 0;
    }

    std::fprintf(stderr,
                 "[KoboDisplay] id='%s' %dx%d bpp=%u line_length=%u smem_len=%zu yoffset=%u rotate=%u hwtcon=%d\n",
                 finfo.id, width_, height_, bpp_, line_length_, fb_size_, yoffset_,
                 vinfo.rotate, is_hwtcon_ ? 1 : 0);

    if (is_hwtcon_) {
        // Ensure MT8113 EPD power rail (fiti) is enabled.
        std::ofstream cmd("/proc/hwtcon/cmd");
        if (cmd) {
            cmd << "fiti_power 1\n";
        }
    }

    fb_map_ = static_cast<uint8_t*>(
        mmap(nullptr, fb_size_, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0));
    if (fb_map_ == MAP_FAILED) {
        std::fprintf(stderr, "[KoboDisplay] mmap failed: %s\n", std::strerror(errno));
        fb_map_ = nullptr;
        close(fd_);
        fd_ = -1;
        return false;
    }

    canvas_.assign(static_cast<std::size_t>(width_) * height_, 0x00FFFFFFu);
    prev_presented_.assign(static_cast<std::size_t>(width_) * height_, 0x00FFFFFFu);
    prev_valid_ = false;
    return true;
}

uint32_t KoboDisplay::next_marker() {
    uint32_t m = update_marker_++;
    if (m == 0) m = update_marker_++;
    return m;
}

void KoboDisplay::set_dark_mode(bool enabled) {
    if (dark_mode_ == enabled) return;
    dark_mode_ = enabled;
    flush_full(RefreshMode::FullCleanup);
}

void KoboDisplay::set_rotation(int degrees) {
    int r = ((degrees % 360) + 360) % 360;
    rotation_ = (r == 90 || r == 180 || r == 270) ? r : 0;
    int new_w = (rotation_ == 90 || rotation_ == 270) ? phys_height_ : phys_width_;
    int new_h = (rotation_ == 90 || rotation_ == 270) ? phys_width_ : phys_height_;
    if (new_w != width_ || new_h != height_) {
        width_ = new_w;
        height_ = new_h;
        canvas_.assign(static_cast<std::size_t>(width_) * height_, 0x00FFFFFFu);
        prev_presented_.assign(static_cast<std::size_t>(width_) * height_, 0x00FFFFFFu);
    }
    prev_valid_ = false;
}

void KoboDisplay::on_resume() {
    last_submitted_marker_ = 0;
    prev_valid_ = false;
    ioctl_error_logged_ = false;
    if (is_hwtcon_) {
        // Re-enable MT8113 EPD power rail (fiti) after kernel suspend/resume.
        std::ofstream cmd("/proc/hwtcon/cmd");
        if (cmd) {
            cmd << "fiti_power 1\n";
        }
        usleep(150000);
    }
    std::fprintf(stderr, "[KoboDisplay] on_resume complete (fiti_power=1, marker reset)\n");
}

void KoboDisplay::map_logical_to_physical(int lx, int ly, int& px, int& py) const {
    map_logical_to_physical_coords(lx, ly, phys_width_, phys_height_, rotation_, px, py);
}

Rect KoboDisplay::logical_rect_to_physical(const Rect& r) const {
    if (r.empty()) return {};
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    map_logical_to_physical(r.x, r.y, x0, y0);
    map_logical_to_physical(r.x + r.w - 1, r.y + r.h - 1, x1, y1);
    int min_x = std::min(x0, x1);
    int max_x = std::max(x0, x1);
    int min_y = std::min(y0, y1);
    int max_y = std::max(y0, y1);
    Rect out{min_x, min_y, max_x - min_x + 1, max_y - min_y + 1};
    return out.intersected({0, 0, phys_width_, phys_height_});
}

void KoboDisplay::clear(uint8_t gray) {
    uint32_t px = (static_cast<uint32_t>(gray) << 16) |
                  (static_cast<uint32_t>(gray) << 8) |
                  static_cast<uint32_t>(gray);
    std::fill(canvas_.begin(), canvas_.end(), px);
}

void KoboDisplay::blit_region_to_fb(const Rect& r) {
    if (!fb_map_) return;

    if (rotation_ == 0) {
        for (int y = r.y; y < r.y + r.h; ++y) {
            const uint32_t* src_row = canvas_.data() + static_cast<std::size_t>(y) * width_;
            uint8_t* dst_row =
                fb_map_ + (static_cast<std::size_t>(yoffset_) + static_cast<std::size_t>(y)) * line_length_;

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
        return;
    }

    for (int ly = r.y; ly < r.y + r.h; ++ly) {
        const uint32_t* src_row = canvas_.data() + static_cast<std::size_t>(ly) * width_;
        for (int lx = r.x; lx < r.x + r.w; ++lx) {
            int dx = 0, dy = 0;
            map_logical_to_physical(lx, ly, dx, dy);
            if (dx < 0 || dx >= phys_width_ || dy < 0 || dy >= phys_height_) continue;

            uint32_t px = src_row[lx] & 0x00FFFFFFu;
            if (dark_mode_) px = (~px) & 0x00FFFFFFu;

            uint8_t* dst_row =
                fb_map_ + (static_cast<std::size_t>(yoffset_) + static_cast<std::size_t>(dy)) * line_length_;
            if (bpp_ == 32) {
                reinterpret_cast<uint32_t*>(dst_row)[dx] = px | 0xFF000000u;
            } else if (bpp_ == 16) {
                uint16_t red = static_cast<uint16_t>((px >> 19) & 0x1Fu);
                uint16_t grn = static_cast<uint16_t>((px >> 10) & 0x3Fu);
                uint16_t blu = static_cast<uint16_t>((px >> 3) & 0x1Fu);
                reinterpret_cast<uint16_t*>(dst_row)[dx] = static_cast<uint16_t>((red << 11) | (grn << 5) | blu);
            } else if (bpp_ == 8) {
                uint8_t red = static_cast<uint8_t>((px >> 16) & 0xFFu);
                uint8_t grn = static_cast<uint8_t>((px >> 8) & 0xFFu);
                uint8_t blu = static_cast<uint8_t>(px & 0xFFu);
                dst_row[dx] = static_cast<uint8_t>((red * 77u + grn * 150u + blu * 29u) >> 8);
            }
        }
    }
}

void KoboDisplay::write_fb_pixel_raw(int lx, int ly, uint32_t eff_rgb) {
    if (!fb_map_) return;
    int dx = lx;
    int dy = ly;
    if (rotation_ != 0) {
        map_logical_to_physical(lx, ly, dx, dy);
    }
    if (dx < 0 || dx >= phys_width_ || dy < 0 || dy >= phys_height_) return;

    uint8_t* dst_row =
        fb_map_ + (static_cast<std::size_t>(yoffset_) + static_cast<std::size_t>(dy)) * line_length_;
    if (bpp_ == 32) {
        reinterpret_cast<uint32_t*>(dst_row)[dx] = (eff_rgb & 0x00FFFFFFu) | 0xFF000000u;
    } else if (bpp_ == 16) {
        uint16_t red = static_cast<uint16_t>((eff_rgb >> 19) & 0x1Fu);
        uint16_t grn = static_cast<uint16_t>((eff_rgb >> 10) & 0x3Fu);
        uint16_t blu = static_cast<uint16_t>((eff_rgb >> 3) & 0x1Fu);
        reinterpret_cast<uint16_t*>(dst_row)[dx] =
            static_cast<uint16_t>((red << 11) | (grn << 5) | blu);
    } else if (bpp_ == 8) {
        uint8_t red = static_cast<uint8_t>((eff_rgb >> 16) & 0xFFu);
        uint8_t grn = static_cast<uint8_t>((eff_rgb >> 8) & 0xFFu);
        uint8_t blu = static_cast<uint8_t>(eff_rgb & 0xFFu);
        dst_row[dx] = static_cast<uint8_t>((red * 77u + grn * 150u + blu * 29u) >> 8);
    }
}

void KoboDisplay::send_epd_update(const Rect& r, RefreshMode mode) {
    if (fd_ < 0 || r.empty()) return;

    if (is_hwtcon_) {
        hwtcon_update_data upd{};
        upd.update_region.left = static_cast<uint32_t>(r.x);
        upd.update_region.top = static_cast<uint32_t>(r.y);
        upd.update_region.width = static_cast<uint32_t>(r.w);
        upd.update_region.height = static_cast<uint32_t>(r.h);
        upd.update_marker = next_marker();
        upd.flags = 0;
        upd.dither_mode = 0;

        switch (mode) {
            case RefreshMode::FastMono:
                upd.waveform_mode = kWaveformDu;
                upd.update_mode = kUpdateModePartial;
                break;
            case RefreshMode::FastStylus:
                upd.waveform_mode = kWaveformA2;
                upd.update_mode = kUpdateModePartial;
                break;
            case RefreshMode::StandardText:
                upd.waveform_mode = kWaveformGlr16;
                upd.update_mode = kUpdateModePartial;
                break;
            case RefreshMode::Color:
                upd.waveform_mode = kWaveformGld16;
                upd.update_mode = kUpdateModePartial;
                break;
            case RefreshMode::FullCleanup:
                upd.waveform_mode = kWaveformGc16;
                upd.update_mode = kUpdateModeFull;
                break;
        }

        if (ioctl(fd_, kHwtconSendUpdate, &upd) < 0) {
            int first_err = errno;
            upd.waveform_mode = (mode == RefreshMode::Color) ? kWaveformGlr16 : kWaveformAuto;
            if (ioctl(fd_, kHwtconSendUpdate, &upd) < 0) {
                upd.waveform_mode = kWaveformAuto;
                if (ioctl(fd_, kHwtconSendUpdate, &upd) < 0) {
                    if (!ioctl_error_logged_) {
                        ioctl_error_logged_ = true;
                        std::fprintf(stderr,
                                     "[KoboDisplay] HWTCON_SEND_UPDATE failed (first=%s, auto=%s)\n",
                                     std::strerror(first_err), std::strerror(errno));
                    }
                    return;
                }
            }
            last_submitted_marker_ = upd.update_marker;
        } else {
            last_submitted_marker_ = upd.update_marker;
            if (mode == RefreshMode::FullCleanup) {
                hwtcon_update_marker_data mdata{};
                mdata.update_marker = upd.update_marker;
                mdata.collision_test = 0;
                (void)ioctl(fd_, kHwtconWaitForUpdateComplete, &mdata);
            }
        }
        return;
    }

    mxcfb_update_data upd{};
    upd.update_region.left = static_cast<uint32_t>(r.x);
    upd.update_region.top = static_cast<uint32_t>(r.y);
    upd.update_region.width = static_cast<uint32_t>(r.w);
    upd.update_region.height = static_cast<uint32_t>(r.h);
    upd.update_marker = next_marker();
    upd.temp = kTempUseAmbient;

    switch (mode) {
        case RefreshMode::FastMono:
            upd.waveform_mode = kWaveformDu;
            upd.update_mode = kUpdateModePartial;
            break;
        case RefreshMode::FastStylus:
            upd.waveform_mode = kWaveformA2;
            upd.update_mode = kUpdateModePartial;
            break;
        case RefreshMode::StandardText:
            upd.waveform_mode = kWaveformGl16;
            upd.update_mode = kUpdateModePartial;
            break;
        case RefreshMode::Color:
            upd.waveform_mode = kWaveformGlr16;
            upd.update_mode = kUpdateModePartial;
            break;
        case RefreshMode::FullCleanup:
            upd.waveform_mode = kWaveformGc16;
            upd.update_mode = kUpdateModeFull;
            break;
    }

    if (ioctl(fd_, kMxcfbSendUpdate, &upd) < 0) {
        int first_err = errno;
        upd.waveform_mode = kWaveformAuto;
        if (ioctl(fd_, kMxcfbSendUpdate, &upd) < 0 && !ioctl_error_logged_) {
            ioctl_error_logged_ = true;
            std::fprintf(stderr,
                         "[KoboDisplay] MXCFB_SEND_UPDATE failed (first=%s, auto=%s)\n",
                         std::strerror(first_err), std::strerror(errno));
        }
    } else if (mode == RefreshMode::FullCleanup) {
        uint32_t marker = upd.update_marker;
        (void)ioctl(fd_, kMxcfbWaitForUpdateComplete, &marker);
    }
}

void KoboDisplay::flush(const Rect& region, RefreshMode mode) {
    Rect clipped = region.intersected({0, 0, width_, height_});
    if (clipped.empty()) return;

    RefreshMode effective = mode;
    if ((mode == RefreshMode::StandardText || mode == RefreshMode::Color) &&
        stats_.turns_since_full + 1 >= static_cast<uint64_t>(full_refresh_interval_)) {
        effective = RefreshMode::FullCleanup;
    }

    // Slate-style minimal dirty-region diffing for partial updates.
    if (effective != RefreshMode::FullCleanup && prev_valid_ &&
        prev_presented_.size() == canvas_.size()) {
        Rect dirty = compute_dirty_rect(canvas_.data(), prev_presented_.data(),
                                        width_, height_, clipped, dark_mode_);
        if (dirty.empty()) {
            ++stats_.skipped_noop_refreshes;
            return;
        }
        clipped = (effective == RefreshMode::Color)
                      ? align_rect_2px(dirty, width_, height_)
                      : dirty;
        if (clipped.empty()) {
            ++stats_.skipped_noop_refreshes;
            return;
        }
    }

    // Wait for HWTCON to finish reading previous framebuffer submission before overwriting.
    if (is_hwtcon_ && last_submitted_marker_ != 0) {
        uint32_t marker = last_submitted_marker_;
        (void)ioctl(fd_, kHwtconWaitForUpdateSubmission, &marker);
    }

    blit_region_to_fb(clipped);

    // Update shadow buffer for future dirty-region diffs.
    if (prev_presented_.size() == canvas_.size()) {
        const uint32_t inv_mask = dark_mode_ ? 0x00FFFFFFu : 0x00000000u;
        for (int y = clipped.y; y < clipped.y + clipped.h; ++y) {
            const std::size_t row = static_cast<std::size_t>(y) * static_cast<std::size_t>(width_);
            for (int x = clipped.x; x < clipped.x + clipped.w; ++x) {
                prev_presented_[row + x] = (canvas_[row + x] & 0x00FFFFFFu) ^ inv_mask;
            }
        }
        if (clipped.x == 0 && clipped.y == 0 && clipped.w == width_ && clipped.h == height_) {
            prev_valid_ = true;
        }
    }

    send_epd_update(logical_rect_to_physical(clipped), effective);

    stats_.pixels_updated += static_cast<uint64_t>(clipped.w) * static_cast<uint64_t>(clipped.h);
    if (effective == RefreshMode::FullCleanup) {
        ++stats_.full_refreshes;
        stats_.turns_since_full = 0;
    } else if (effective == RefreshMode::FastMono || effective == RefreshMode::FastStylus) {
        ++stats_.fast_refreshes;
        ++stats_.partial_refreshes;
        if (effective == RefreshMode::FastStylus) ++stats_.stylus_flushes;
    } else if (effective == RefreshMode::Color) {
        ++stats_.color_refreshes;
        ++stats_.partial_refreshes;
        ++stats_.turns_since_full;
    } else {
        ++stats_.partial_refreshes;
        ++stats_.turns_since_full;
    }
    stats_.last_mode = effective;
    stats_.last_region = clipped;
}

void KoboDisplay::draw_stylus_segment(int x0, int y0, int x1, int y1,
                                      int thickness, uint32_t color) {
    if (width_ <= 0 || height_ <= 0 || thickness <= 0) return;
    const uint32_t raw_rgb = color & 0x00FFFFFFu;
    const uint32_t eff_rgb = dark_mode_ ? ((~raw_rgb) & 0x00FFFFFFu) : raw_rgb;

    const int half = thickness / 2;
    int dx = std::abs(x1 - x0);
    int sx = (x0 < x1) ? 1 : -1;
    int dy = -std::abs(y1 - y0);
    int sy = (y0 < y1) ? 1 : -1;
    int err = dx + dy;

    int min_x = std::min(x0, x1) - half;
    int min_y = std::min(y0, y1) - half;
    int max_x = std::max(x0, x1) + half;
    int max_y = std::max(y0, y1) + half;

    int cx = x0;
    int cy = y0;
    const bool has_shadow = (prev_presented_.size() == canvas_.size());

    while (true) {
        for (int oy = -half; oy <= half; ++oy) {
            int ly = cy + oy;
            if (ly < 0 || ly >= height_) continue;
            const std::size_t row = static_cast<std::size_t>(ly) * static_cast<std::size_t>(width_);
            for (int ox = -half; ox <= half; ++ox) {
                int lx = cx + ox;
                if (lx < 0 || lx >= width_) continue;
                canvas_[row + lx] = raw_rgb;
                if (has_shadow) prev_presented_[row + lx] = eff_rgb;
                write_fb_pixel_raw(lx, ly, eff_rgb);
            }
        }
        if (cx == x1 && cy == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; cx += sx; }
        if (e2 <= dx) { err += dx; cy += sy; }
    }

    Rect logical_bbox = Rect{min_x, min_y, max_x - min_x + 1, max_y - min_y + 1}
                            .intersected({0, 0, width_, height_});
    if (logical_bbox.empty()) return;

    send_epd_update(logical_rect_to_physical(logical_bbox), RefreshMode::FastStylus);
    stats_.pixels_updated +=
        static_cast<uint64_t>(logical_bbox.w) * static_cast<uint64_t>(logical_bbox.h);
    ++stats_.stylus_flushes;
    ++stats_.fast_refreshes;
    ++stats_.partial_refreshes;
    stats_.last_mode = RefreshMode::FastStylus;
    stats_.last_region = logical_bbox;
}

}  // namespace tome::hal::kobo

#endif  // TOME_HAS_KOBO_HAL
