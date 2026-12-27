#include "render/canvas.hpp"
#include "render/kaleido_color.hpp"

#include <algorithm>
#include <cmath>

namespace tome::render {

Canvas::Canvas(uint32_t* pixels, int width, int height)
    : pixels_(pixels), width_(width), height_(height) {}

void Canvas::fill(uint32_t color) {
    if (!pixels_) return;
    const uint32_t c = color & 0x00FFFFFFu;
    std::fill(pixels_, pixels_ + static_cast<std::size_t>(width_) * height_, c);
}

void Canvas::fill_rect(const hal::Rect& r, uint32_t color) {
    if (!pixels_) return;
    hal::Rect clipped = r.intersected({0, 0, width_, height_});
    if (clipped.empty()) return;
    const uint32_t c = color & 0x00FFFFFFu;
    for (int y = clipped.y; y < clipped.y + clipped.h; ++y) {
        uint32_t* row = pixels_ + static_cast<std::size_t>(y) * width_;
        std::fill(row + clipped.x, row + clipped.x + clipped.w, c);
    }
}

void Canvas::draw_hline(int x, int y, int w, uint32_t color, int thickness) {
    fill_rect({x, y, w, thickness}, color);
}

void Canvas::draw_vline(int x, int y, int h, uint32_t color, int thickness) {
    fill_rect({x, y, thickness, h}, color);
}

void Canvas::draw_rect(const hal::Rect& r, uint32_t color, int thickness) {
    if (r.empty() || thickness <= 0) return;
    draw_hline(r.x, r.y, r.w, color, thickness);
    draw_hline(r.x, r.y + r.h - thickness, r.w, color, thickness);
    draw_vline(r.x, r.y, r.h, color, thickness);
    draw_vline(r.x + r.w - thickness, r.y, r.h, color, thickness);
}

void Canvas::fill_rounded_rect(const hal::Rect& r, int radius, uint32_t color) {
    if (!pixels_ || r.empty()) return;
    int rad = std::min(radius, std::min(r.w, r.h) / 2);
    if (rad <= 0) {
        fill_rect(r, color);
        return;
    }
    const uint32_t c = color & 0x00FFFFFFu;
    const int x0 = r.x;
    const int y0 = r.y;
    const int x1 = r.x + r.w - 1;
    const int y1 = r.y + r.h - 1;

    // Middle band
    fill_rect({x0, y0 + rad, r.w, r.h - 2 * rad}, c);

    // Top and bottom rounded bands
    const int r2 = rad * rad;
    for (int dy = 0; dy < rad; ++dy) {
        int y_off = rad - dy - 1;
        int dx = 0;
        while ((dx + 1) * (dx + 1) + y_off * y_off <= r2) {
            ++dx;
        }
        int row_x0 = x0 + rad - dx;
        int row_w = (x1 - rad + dx) - row_x0 + 1;
        int top_y = y0 + dy;
        int bot_y = y1 - dy;
        if (top_y >= 0 && top_y < height_) {
            int cx0 = std::max(0, row_x0);
            int cx1 = std::min(width_, row_x0 + row_w);
            if (cx1 > cx0) {
                uint32_t* row = pixels_ + static_cast<std::size_t>(top_y) * width_;
                std::fill(row + cx0, row + cx1, c);
            }
        }
        if (bot_y >= 0 && bot_y < height_ && bot_y != top_y) {
            int cx0 = std::max(0, row_x0);
            int cx1 = std::min(width_, row_x0 + row_w);
            if (cx1 > cx0) {
                uint32_t* row = pixels_ + static_cast<std::size_t>(bot_y) * width_;
                std::fill(row + cx0, row + cx1, c);
            }
        }
    }
}

void Canvas::draw_rounded_rect(const hal::Rect& r, int radius, uint32_t color, int thickness) {
    if (!pixels_ || r.empty() || thickness <= 0) return;
    int rad = std::min(radius, std::min(r.w, r.h) / 2);
    if (rad <= 0) {
        draw_rect(r, color, thickness);
        return;
    }
    const uint32_t c = color & 0x00FFFFFFu;
    const int x0 = r.x;
    const int y0 = r.y;
    const int x1 = r.x + r.w - 1;
    const int y1 = r.y + r.h - 1;

    // Straight edges
    draw_hline(x0 + rad, y0, r.w - 2 * rad, c, thickness);
    draw_hline(x0 + rad, y1 - thickness + 1, r.w - 2 * rad, c, thickness);
    draw_vline(x0, y0 + rad, r.h - 2 * rad, c, thickness);
    draw_vline(x1 - thickness + 1, y0 + rad, r.h - 2 * rad, c, thickness);

    // Corner arcs
    const int inner_rad = std::max(0, rad - thickness);
    const int r2_out = rad * rad;
    const int r2_in = inner_rad * inner_rad;

    auto set_px = [&](int px, int py) {
        if (px >= 0 && px < width_ && py >= 0 && py < height_) {
            pixels_[static_cast<std::size_t>(py) * width_ + px] = c;
        }
    };

    for (int oy = 0; oy <= rad; ++oy) {
        for (int ox = 0; ox <= rad; ++ox) {
            int d2 = ox * ox + oy * oy;
            if (d2 <= r2_out && d2 >= r2_in) {
                set_px(x0 + rad - ox, y0 + rad - oy);
                set_px(x1 - rad + ox, y0 + rad - oy);
                set_px(x0 + rad - ox, y1 - rad + oy);
                set_px(x1 - rad + ox, y1 - rad + oy);
            }
        }
    }
}

void Canvas::fill_circle(int cx, int cy, int r, uint32_t color) {
    if (!pixels_ || r <= 0) return;
    const uint32_t c = color & 0x00FFFFFFu;
    const int r2 = r * r;
    int min_y = std::max(0, cy - r);
    int max_y = std::min(height_ - 1, cy + r);
    for (int y = min_y; y <= max_y; ++y) {
        int dy = y - cy;
        int dx_max = static_cast<int>(std::floor(std::sqrt(static_cast<double>(r2 - dy * dy))));
        int x0 = std::max(0, cx - dx_max);
        int x1 = std::min(width_ - 1, cx + dx_max);
        if (x1 >= x0) {
            uint32_t* row = pixels_ + static_cast<std::size_t>(y) * width_;
            std::fill(row + x0, row + x1 + 1, c);
        }
    }
}

void Canvas::draw_circle(int cx, int cy, int r, uint32_t color, int thickness) {
    if (!pixels_ || r <= 0 || thickness <= 0) return;
    const uint32_t c = color & 0x00FFFFFFu;
    const int inner = std::max(0, r - thickness);
    const int r2_out = r * r;
    const int r2_in = inner * inner;
    int min_y = std::max(0, cy - r);
    int max_y = std::min(height_ - 1, cy + r);
    int min_x = std::max(0, cx - r);
    int max_x = std::min(width_ - 1, cx + r);
    for (int y = min_y; y <= max_y; ++y) {
        int dy = y - cy;
        int dy2 = dy * dy;
        uint32_t* row = pixels_ + static_cast<std::size_t>(y) * width_;
        for (int x = min_x; x <= max_x; ++x) {
            int dx = x - cx;
            int d2 = dx * dx + dy2;
            if (d2 <= r2_out && d2 >= r2_in) {
                row[x] = c;
            }
        }
    }
}

void Canvas::draw_line(int x0, int y0, int x1, int y1, uint32_t color, int thickness) {
    if (!pixels_ || thickness <= 0) return;
    const uint32_t c = color & 0x00FFFFFFu;
    int dx = std::abs(x1 - x0);
    int sx = x0 < x1 ? 1 : -1;
    int dy = -std::abs(y1 - y0);
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    int half = thickness / 2;

    while (true) {
        if (thickness == 1) {
            if (x0 >= 0 && x0 < width_ && y0 >= 0 && y0 < height_) {
                pixels_[static_cast<std::size_t>(y0) * width_ + x0] = c;
            }
        } else {
            fill_rect({x0 - half, y0 - half, thickness, thickness}, c);
        }
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

void Canvas::blit_glyph(int baseline_x, int baseline_y, const GlyphBitmap& bmp, uint32_t fg_color) {
    if (!pixels_ || bmp.width <= 0 || bmp.height <= 0) return;

    const int dst_x0 = baseline_x + bmp.bearing_x;
    const int dst_y0 = baseline_y - bmp.bearing_y;

    const uint32_t fr = (fg_color >> 16) & 0xFFu;
    const uint32_t fg = (fg_color >> 8) & 0xFFu;
    const uint32_t fb = fg_color & 0xFFu;
    const bool fg_neutral = is_neutral_gray(static_cast<uint8_t>(fr),
                                            static_cast<uint8_t>(fg),
                                            static_cast<uint8_t>(fb), 0);

    for (int row = 0; row < bmp.height; ++row) {
        int dy = dst_y0 + row;
        if (dy < 0 || dy >= height_) continue;
        uint32_t* dst_row = pixels_ + static_cast<std::size_t>(dy) * width_;
        const uint8_t* alpha_row = bmp.alpha.data() + static_cast<std::size_t>(row) * bmp.width;

        for (int col = 0; col < bmp.width; ++col) {
            uint32_t a = sharpen_eink_glyph_alpha(alpha_row[col]);
            if (a == 0) continue;
            int dx = dst_x0 + col;
            if (dx < 0 || dx >= width_) continue;

            if (a == 255) {
                dst_row[dx] = (fr << 16) | (fg << 8) | fb;
            } else {
                uint32_t bg = dst_row[dx];
                uint32_t br = (bg >> 16) & 0xFFu;
                uint32_t bgc = (bg >> 8) & 0xFFu;
                uint32_t bb = bg & 0xFFu;
                uint32_t inv = 255u - a;
                if (fg_neutral && br == bgc && bgc == bb) {
                    // Strictly preserve neutral R==G==B to eliminate CFA color bleed on 300 PPI text.
                    uint32_t g = (fr * a + br * inv + 127u) / 255u;
                    dst_row[dx] = (g << 16) | (g << 8) | g;
                } else {
                    uint32_t rr = (fr * a + br * inv) / 255u;
                    uint32_t rg = (fg * a + bgc * inv) / 255u;
                    uint32_t rb = (fb * a + bb * inv) / 255u;
                    dst_row[dx] = (rr << 16) | (rg << 8) | rb;
                }
            }
        }
    }
}

float Canvas::draw_shaped_run(float x, float baseline_y, const ShapedRun& run, FontManager& fonts,
                              uint32_t fg_color) {
    float cx = x;
    for (const auto& g : run.glyphs) {
        const GlyphBitmap* bmp =
            fonts.get_glyph(run.family, run.style, run.size_px, g.glyph_id, run.family_name);
        if (bmp) {
            blit_glyph(static_cast<int>(std::lround(cx + g.x_offset)),
                       static_cast<int>(std::lround(baseline_y - g.y_offset)), *bmp, fg_color);
        }
        cx += g.x_advance;
    }
    return cx - x;
}

float Canvas::draw_text(float x, float baseline_y, const std::string& utf8, FontManager& fonts,
                        FontFamily family, FontStyle style, int size_px, uint32_t fg_color,
                        const std::string& custom_family) {
    ShapedRun run = fonts.shape_run(utf8, family, style, size_px, custom_family);
    return draw_shaped_run(x, baseline_y, run, fonts, fg_color);
}

void Canvas::draw_text_centered(const hal::Rect& box, const std::string& utf8, FontManager& fonts,
                                FontFamily family, FontStyle style, int size_px, uint32_t fg_color,
                                const std::string& custom_family) {
    float tw = fonts.measure_text(utf8, family, style, size_px, custom_family);
    FontMetrics fm = fonts.metrics(family, style, size_px, custom_family);
    float tx = static_cast<float>(box.x) + (static_cast<float>(box.w) - tw) * 0.5f;
    // Approximate cap-height vertical centering using ascender * 0.72
    float cap_h = fm.ascender * 0.72f;
    float ty = static_cast<float>(box.y) + (static_cast<float>(box.h) + cap_h) * 0.5f;
    draw_text(tx, ty, utf8, fonts, family, style, size_px, fg_color, custom_family);
}

void Canvas::draw_text_elided(float x, float baseline_y, float max_w, const std::string& utf8,
                              FontManager& fonts, FontFamily family, FontStyle style, int size_px,
                              uint32_t fg_color, const std::string& custom_family) {
    if (max_w <= 0.0f || utf8.empty()) return;
    if (fonts.measure_text(utf8, family, style, size_px, custom_family) <= max_w) {
        draw_text(x, baseline_y, utf8, fonts, family, style, size_px, fg_color, custom_family);
        return;
    }
    const std::string ell = "...";
    std::string truncated = utf8;
    while (!truncated.empty()) {
        // Trim one UTF-8 codepoint
        while (!truncated.empty() &&
               (static_cast<unsigned char>(truncated.back()) & 0xC0u) == 0x80u) {
            truncated.pop_back();
        }
        if (!truncated.empty()) truncated.pop_back();
        std::string candidate = truncated + ell;
        if (fonts.measure_text(candidate, family, style, size_px, custom_family) <= max_w) {
            draw_text(x, baseline_y, candidate, fonts, family, style, size_px, fg_color,
                      custom_family);
            return;
        }
    }
    draw_text(x, baseline_y, ell, fonts, family, style, size_px, fg_color, custom_family);
}

void Canvas::blit_rgba(const hal::Rect& dst, const uint8_t* rgba_src, int src_w, int src_h) {
    if (!pixels_ || !rgba_src || src_w <= 0 || src_h <= 0) return;
    hal::Rect clipped = dst.intersected({0, 0, width_, height_});
    if (clipped.empty()) return;
    for (int y = clipped.y; y < clipped.y + clipped.h; ++y) {
        int sy = ((y - dst.y) * src_h) / std::max(1, dst.h);
        if (sy < 0 || sy >= src_h) continue;
        uint32_t* dst_row = pixels_ + static_cast<std::size_t>(y) * width_;
        const uint8_t* src_row = rgba_src + static_cast<std::size_t>(sy) * src_w * 4;
        for (int x = clipped.x; x < clipped.x + clipped.w; ++x) {
            int sx = ((x - dst.x) * src_w) / std::max(1, dst.w);
            if (sx < 0 || sx >= src_w) continue;
            const uint8_t* p = src_row + sx * 4;
            dst_row[x] = map_kaleido_pixel(p[0], p[1], p[2], x, y);
        }
    }
}

}  // namespace tome::render
