#include "render/canvas.hpp"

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

void Canvas::blit_glyph(int baseline_x, int baseline_y, const GlyphBitmap& bmp, uint32_t fg_color) {
    if (!pixels_ || bmp.width <= 0 || bmp.height <= 0) return;

    const int dst_x0 = baseline_x + bmp.bearing_x;
    const int dst_y0 = baseline_y - bmp.bearing_y;

    const uint32_t fr = (fg_color >> 16) & 0xFFu;
    const uint32_t fg = (fg_color >> 8) & 0xFFu;
    const uint32_t fb = fg_color & 0xFFu;

    for (int row = 0; row < bmp.height; ++row) {
        int dy = dst_y0 + row;
        if (dy < 0 || dy >= height_) continue;
        uint32_t* dst_row = pixels_ + static_cast<std::size_t>(dy) * width_;
        const uint8_t* alpha_row = bmp.alpha.data() + static_cast<std::size_t>(row) * bmp.width;

        for (int col = 0; col < bmp.width; ++col) {
            uint32_t a = alpha_row[col];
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
                uint32_t rr = (fr * a + br * inv) / 255u;
                uint32_t rg = (fg * a + bgc * inv) / 255u;
                uint32_t rb = (fb * a + bb * inv) / 255u;
                dst_row[dx] = (rr << 16) | (rg << 8) | rb;
            }
        }
    }
}

float Canvas::draw_shaped_run(float x, float baseline_y, const ShapedRun& run, FontManager& fonts,
                              uint32_t fg_color) {
    float cx = x;
    for (const auto& g : run.glyphs) {
        const GlyphBitmap* bmp = fonts.get_glyph(run.family, run.style, run.size_px, g.glyph_id);
        if (bmp) {
            blit_glyph(static_cast<int>(std::lround(cx + g.x_offset)),
                       static_cast<int>(std::lround(baseline_y - g.y_offset)), *bmp, fg_color);
        }
        cx += g.x_advance;
    }
    return cx - x;
}

float Canvas::draw_text(float x, float baseline_y, const std::string& utf8, FontManager& fonts,
                        FontFamily family, FontStyle style, int size_px, uint32_t fg_color) {
    ShapedRun run = fonts.shape_run(utf8, family, style, size_px);
    return draw_shaped_run(x, baseline_y, run, fonts, fg_color);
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
            dst_row[x] = (static_cast<uint32_t>(p[0]) << 16) |
                         (static_cast<uint32_t>(p[1]) << 8) |
                         static_cast<uint32_t>(p[2]);
        }
    }
}

}  // namespace tome::render
