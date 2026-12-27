#pragma once

#include "hal/types.hpp"
#include "render/font_manager.hpp"

#include <cstdint>
#include <string>

namespace tome::render {

class Canvas {
public:
    Canvas(uint32_t* pixels, int width, int height);

    int width() const { return width_; }
    int height() const { return height_; }
    uint32_t* data() { return pixels_; }

    void fill(uint32_t color);
    void fill_rect(const hal::Rect& r, uint32_t color);
    void draw_rect(const hal::Rect& r, uint32_t color, int thickness = 2);
    void fill_rounded_rect(const hal::Rect& r, int radius, uint32_t color);
    void draw_rounded_rect(const hal::Rect& r, int radius, uint32_t color, int thickness = 2);
    void fill_circle(int cx, int cy, int r, uint32_t color);
    void draw_circle(int cx, int cy, int r, uint32_t color, int thickness = 2);
    void draw_line(int x0, int y0, int x1, int y1, uint32_t color, int thickness = 2);
    void draw_hline(int x, int y, int w, uint32_t color, int thickness = 1);
    void draw_vline(int x, int y, int h, uint32_t color, int thickness = 1);

    void blit_glyph(int baseline_x, int baseline_y, const GlyphBitmap& bmp, uint32_t fg_color);
    float draw_shaped_run(float x, float baseline_y, const ShapedRun& run, FontManager& fonts,
                          uint32_t fg_color);
    float draw_text(float x, float baseline_y, const std::string& utf8, FontManager& fonts,
                    FontFamily family, FontStyle style, int size_px, uint32_t fg_color,
                    const std::string& custom_family = "");
    void draw_text_centered(const hal::Rect& box, const std::string& utf8, FontManager& fonts,
                            FontFamily family, FontStyle style, int size_px, uint32_t fg_color,
                            const std::string& custom_family = "");
    void draw_text_elided(float x, float baseline_y, float max_w, const std::string& utf8,
                          FontManager& fonts, FontFamily family, FontStyle style, int size_px,
                          uint32_t fg_color, const std::string& custom_family = "");

    void blit_rgba(const hal::Rect& dst, const uint8_t* rgba_src, int src_w, int src_h);

private:
    uint32_t* pixels_;
    int width_;
    int height_;
};

}  // namespace tome::render
