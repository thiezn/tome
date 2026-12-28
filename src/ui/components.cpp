#include "ui/components.hpp"

#include <algorithm>
#include <cmath>

namespace tome::ui {

void draw_icon(render::Canvas& c, IconKind kind, const hal::Rect& box, uint32_t color,
               int thickness) {
    const int cx = box.x + box.w / 2;
    const int cy = box.y + box.h / 2;
    const int r = std::min(box.w, box.h) / 2 - 2;
    const int t = std::max(2, thickness);

    switch (kind) {
        case IconKind::BackArrow:
            c.draw_line(box.x + box.w - 4, cy, box.x + 5, cy, color, t);
            c.draw_line(box.x + 5, cy, box.x + 5 + r / 2 + 2, cy - r / 2 - 2, color, t);
            c.draw_line(box.x + 5, cy, box.x + 5 + r / 2 + 2, cy + r / 2 + 2, color, t);
            break;

        case IconKind::Display: {
            int cr = std::max(4, r / 2);
            c.draw_circle(cx, cy, cr, color, t);
            for (int i = 0; i < 8; ++i) {
                double ang = static_cast<double>(i) * 3.1415926535 / 4.0;
                int x0 = cx + static_cast<int>(std::lround(std::cos(ang) * (cr + 3)));
                int y0 = cy + static_cast<int>(std::lround(std::sin(ang) * (cr + 3)));
                int x1 = cx + static_cast<int>(std::lround(std::cos(ang) * r));
                int y1 = cy + static_cast<int>(std::lround(std::sin(ang) * r));
                c.draw_line(x0, y0, x1, y1, color, std::max(1, t - 1));
            }
            break;
        }

        case IconKind::Connectivity:
            c.draw_circle(cx, cy, r, color, t);
            c.draw_hline(cx - r, cy, r * 2, color, std::max(1, t - 1));
            c.draw_vline(cx, cy - r, r * 2, color, std::max(1, t - 1));
            c.draw_hline(cx - r + 4, cy - r / 2, (r - 4) * 2, color, std::max(1, t - 1));
            c.draw_hline(cx - r + 4, cy + r / 2, (r - 4) * 2, color, std::max(1, t - 1));
            break;

        case IconKind::Gestures: {
            int g = std::max(4, (box.w - 8) / 2);
            int gh = std::max(4, (box.h - 8) / 2);
            c.draw_rect({box.x + 2, box.y + 2, g, gh}, color, t);
            c.draw_rect({box.x + box.w - 2 - g, box.y + 2, g, gh}, color, t);
            c.draw_rect({box.x + 2, box.y + box.h - 2 - gh, g, gh}, color, t);
            c.draw_rect({box.x + box.w - 2 - g, box.y + box.h - 2 - gh, g, gh}, color, t);
            break;
        }

        case IconKind::Wifi: {
            int base_y = box.y + box.h - 5;
            c.fill_circle(cx, base_y, std::max(2, t), color);
            for (int band = 1; band <= 2; ++band) {
                int span = (r * band) / 2;
                int y = base_y - span + 2;
                c.draw_line(cx - span, y, cx, y - span / 2, color, t);
                c.draw_line(cx, y - span / 2, cx + span, y, color, t);
            }
            break;
        }

        case IconKind::Bluetooth:
            c.draw_vline(cx, box.y + 3, box.h - 6, color, t);
            c.draw_line(cx, box.y + 3, cx + r * 2 / 3, cy - r / 2, color, t);
            c.draw_line(cx + r * 2 / 3, cy - r / 2, cx - r / 2, cy + r / 2, color, t);
            c.draw_line(cx, box.y + box.h - 3, cx + r * 2 / 3, cy + r / 2, color, t);
            c.draw_line(cx + r * 2 / 3, cy + r / 2, cx - r / 2, cy - r / 2, color, t);
            break;

        case IconKind::ChevronRight:
            c.draw_line(cx - r / 3, cy - r * 2 / 3, cx + r / 2, cy, color, t);
            c.draw_line(cx + r / 2, cy, cx - r / 3, cy + r * 2 / 3, color, t);
            break;

        case IconKind::Lock: {
            int bw = std::max(8, r + 4);
            int bh = std::max(6, r);
            c.draw_rect({cx - bw / 2, cy, bw, bh}, color, t);
            c.draw_circle(cx, cy, std::max(3, bw / 3), color, t);
            break;
        }

        case IconKind::Refresh:
            c.draw_circle(cx, cy, r - 1, color, t);
            c.draw_line(cx + r - 3, cy - 3, cx + r + 2, cy + 3, color, t);
            c.draw_line(cx + r - 3, cy - 3, cx + r - 8, cy + 2, color, t);
            break;

        case IconKind::Check:
            c.draw_line(cx - r * 2 / 3, cy, cx - r / 6, cy + r / 2, color, t);
            c.draw_line(cx - r / 6, cy + r / 2, cx + r * 2 / 3, cy - r / 2, color, t);
            break;

        case IconKind::Warning:
            c.draw_line(cx, box.y + 3, box.x + 3, box.y + box.h - 3, color, t);
            c.draw_line(cx, box.y + 3, box.x + box.w - 3, box.y + box.h - 3, color, t);
            c.draw_hline(box.x + 3, box.y + box.h - 3, box.w - 6, color, t);
            c.draw_vline(cx, cy - r / 4, r / 2, color, t);
            break;

        case IconKind::Sync:
            c.draw_line(cx - r + 2, cy - r / 3, cx + r - 2, cy - r / 3, color, t);
            c.draw_line(cx + r - 6, cy - r / 3 - 4, cx + r - 2, cy - r / 3, color, t);
            c.draw_line(cx + r - 2, cy + r / 3, cx - r + 2, cy + r / 3, color, t);
            c.draw_line(cx - r + 6, cy + r / 3 + 4, cx - r + 2, cy + r / 3, color, t);
            break;

        case IconKind::Terminal:
            c.draw_rect({box.x + 2, box.y + 4, box.w - 4, box.h - 8}, color, t);
            c.draw_line(box.x + 7, cy - 4, box.x + 12, cy, color, t);
            c.draw_line(box.x + 12, cy, box.x + 7, cy + 4, color, t);
            c.draw_hline(box.x + 15, cy + 4, std::max(4, box.w / 3), color, t);
            break;

        case IconKind::Sliders:
            c.draw_hline(box.x + 3, cy - r / 2, box.w - 6, color, t);
            c.fill_rect({cx - 3, cy - r / 2 - 4, 6, 9}, color);
            c.draw_hline(box.x + 3, cy + r / 2, box.w - 6, color, t);
            c.fill_rect({cx + r / 4, cy + r / 2 - 4, 6, 9}, color);
            break;

        case IconKind::Bookmark:
            c.draw_vline(cx - r / 2, box.y + 3, box.h - 6, color, t);
            c.draw_vline(cx + r / 2, box.y + 3, box.h - 6, color, t);
            c.draw_hline(cx - r / 2, box.y + 3, r, color, t);
            c.draw_line(cx - r / 2, box.y + box.h - 3, cx, cy + r / 3, color, t);
            c.draw_line(cx + r / 2, box.y + box.h - 3, cx, cy + r / 3, color, t);
            break;

        case IconKind::Search: {
            int cr = std::max(4, r * 2 / 3);
            int lcx = cx - r / 5;
            int lcy = cy - r / 5;
            c.draw_circle(lcx, lcy, cr, color, t);
            c.draw_line(lcx + cr * 3 / 4, lcy + cr * 3 / 4, box.x + box.w - 3, box.y + box.h - 3,
                        color, t);
            break;
        }

        case IconKind::Book:
            c.draw_rect({box.x + 4, box.y + 3, box.w - 8, box.h - 6}, color, t);
            c.draw_vline(box.x + 10, box.y + 3, box.h - 6, color, std::max(1, t - 1));
            c.draw_hline(box.x + 14, cy - 3, std::max(4, box.w - 22), color, std::max(1, t - 1));
            c.draw_hline(box.x + 14, cy + 4, std::max(4, box.w - 26), color, std::max(1, t - 1));
            break;

        case IconKind::Download:
            c.draw_vline(cx, box.y + 3, box.h * 2 / 3, color, t);
            c.draw_line(cx - r / 2, cy + 2, cx, box.y + box.h * 2 / 3 + 2, color, t);
            c.draw_line(cx + r / 2, cy + 2, cx, box.y + box.h * 2 / 3 + 2, color, t);
            c.draw_hline(box.x + 4, box.y + box.h - 4, box.w - 8, color, t);
            break;

        case IconKind::Star: {
            c.draw_line(cx, box.y + 3, cx + r / 3, cy - r / 5, color, t);
            c.draw_line(cx + r / 3, cy - r / 5, box.x + box.w - 3, cy - r / 5, color, t);
            c.draw_line(box.x + box.w - 3, cy - r / 5, cx + r / 2, cy + r / 4, color, t);
            c.draw_line(cx + r / 2, cy + r / 4, cx + r * 2 / 3, box.y + box.h - 3, color, t);
            c.draw_line(cx + r * 2 / 3, box.y + box.h - 3, cx, cy + r / 2, color, t);
            c.draw_line(cx, cy + r / 2, cx - r * 2 / 3, box.y + box.h - 3, color, t);
            c.draw_line(cx - r * 2 / 3, box.y + box.h - 3, cx - r / 2, cy + r / 4, color, t);
            c.draw_line(cx - r / 2, cy + r / 4, box.x + 3, cy - r / 5, color, t);
            c.draw_line(box.x + 3, cy - r / 5, cx - r / 3, cy - r / 5, color, t);
            c.draw_line(cx - r / 3, cy - r / 5, cx, box.y + 3, color, t);
            break;
        }

        case IconKind::Globe:
            c.draw_circle(cx, cy, r, color, t);
            c.draw_hline(cx - r, cy, r * 2, color, std::max(1, t - 1));
            c.draw_vline(cx, cy - r, r * 2, color, std::max(1, t - 1));
            c.draw_circle(cx, cy, std::max(3, r / 2), color, std::max(1, t - 1));
            break;
    }
}

void draw_button(render::Canvas& c, render::FontManager& fonts, const Palette& pal,
                 HitRegistry& hits, const hal::Rect& r, const std::string& label,
                 ButtonStyle style, int font_px, std::function<void()> on_tap,
                 const std::string& tag, int border_px) {
    uint32_t bg = pal.paper;
    uint32_t fg = pal.ink;
    uint32_t bd = pal.border;
    render::FontStyle fstyle = render::FontStyle::Regular;

    switch (style) {
        case ButtonStyle::Outline:
            bg = pal.paper;
            fg = pal.ink;
            bd = pal.border;
            break;
        case ButtonStyle::Solid:
            bg = pal.ink;
            fg = pal.paper;
            bd = pal.ink;
            fstyle = render::FontStyle::Regular;
            break;
        case ButtonStyle::Accent:
            bg = pal.accent;
            fg = pal.paper;
            bd = pal.accent;
            break;
        case ButtonStyle::Danger:
            bg = pal.paper;
            fg = pal.danger;
            bd = pal.danger;
            break;
        case ButtonStyle::Disabled:
            bg = pal.paper;
            fg = pal.disabled;
            bd = pal.border_light;
            break;
    }

    c.fill_rect(r, bg);
    c.draw_rect(r, bd, border_px);
    c.draw_text_centered(r, label, fonts, render::FontFamily::Sans, fstyle, font_px, fg);

    if (style != ButtonStyle::Disabled && on_tap) {
        hits.add(r, std::move(on_tap), tag);
    }
}

void draw_toggle_pill(render::Canvas& c, render::FontManager& fonts, const Palette& pal,
                      HitRegistry& hits, const hal::Rect& r, const std::string& label,
                      bool is_on, int font_px, std::function<void()> on_tap,
                      const std::string& tag, IconKind icon, bool show_icon) {
    uint32_t bg = is_on ? pal.ink : pal.paper;
    uint32_t fg = is_on ? pal.paper : pal.ink;
    c.fill_rect(r, bg);
    c.draw_rect(r, pal.border, 2);

    if (show_icon && r.w > r.h) {
        int ic = std::max(14, r.h - 22);
        hal::Rect icon_box{r.x + 10, r.y + (r.h - ic) / 2, ic, ic};
        draw_icon(c, icon, icon_box, fg, 2);
        hal::Rect txt_box{icon_box.x + ic + 4, r.y, r.w - ic - 18, r.h};
        c.draw_text_centered(txt_box, label, fonts, render::FontFamily::Sans,
                             render::FontStyle::Regular, font_px, fg);
    } else {
        c.draw_text_centered(r, label, fonts, render::FontFamily::Sans,
                             render::FontStyle::Regular, font_px, fg);
    }

    if (on_tap) hits.add(r, std::move(on_tap), tag);
}

void draw_segmented_control(render::Canvas& c, render::FontManager& fonts, const Palette& pal,
                            HitRegistry& hits, const hal::Rect& r,
                            const std::vector<std::string>& options, int selected_idx,
                            int font_px, std::function<void(int)> on_select,
                            const std::string& tag_prefix, uint32_t active_color) {
    if (options.empty() || r.empty()) return;
    const int n = static_cast<int>(options.size());
    const int seg_w = r.w / n;

    c.fill_rect(r, pal.paper);
    for (int i = 0; i < n; ++i) {
        int sx = r.x + i * seg_w;
        int sw = (i == n - 1) ? (r.x + r.w - sx) : seg_w;
        hal::Rect seg{sx, r.y, sw, r.h};
        bool active = (i == selected_idx);
        uint32_t bg = active ? active_color : pal.paper;
        uint32_t fg = active ? pal.paper : pal.ink;
        c.fill_rect(seg, bg);
        if (i > 0) {
            c.draw_vline(sx, r.y, r.h, pal.border, 2);
        }
        c.draw_text_centered(seg, options[static_cast<std::size_t>(i)], fonts,
                             render::FontFamily::Sans, render::FontStyle::Regular, font_px, fg);
        if (on_select) {
            std::string tag = tag_prefix.empty() ? "" : (tag_prefix + "_" + std::to_string(i));
            hits.add(seg, [on_select, i]() { on_select(i); }, tag);
        }
    }
    c.draw_rect(r, pal.border, 2);
}

void draw_stepper_bar(render::Canvas& c, render::FontManager& fonts, const Palette& pal,
                      HitRegistry& hits, const hal::Rect& r, int value_pct, int steps,
                      uint32_t fill_color, int font_px, std::function<void()> on_minus,
                      std::function<void()> on_plus, const std::string& tag_prefix) {
    if (r.empty() || steps <= 0) return;
    int btn_w = std::min(r.h + 16, r.w / 5);
    int gap = std::max(8, btn_w / 6);

    hal::Rect minus_r{r.x, r.y, btn_w, r.h};
    hal::Rect plus_r{r.x + r.w - btn_w, r.y, btn_w, r.h};

    draw_button(c, fonts, pal, hits, minus_r, "-",
                value_pct <= 0 ? ButtonStyle::Disabled : ButtonStyle::Outline,
                font_px + 6, std::move(on_minus),
                tag_prefix.empty() ? "" : (tag_prefix + "_minus"));
    draw_button(c, fonts, pal, hits, plus_r, "+",
                value_pct >= 100 ? ButtonStyle::Disabled : ButtonStyle::Outline,
                font_px + 6, std::move(on_plus),
                tag_prefix.empty() ? "" : (tag_prefix + "_plus"));

    int bar_x = minus_r.x + minus_r.w + gap;
    int bar_w = plus_r.x - gap - bar_x;
    if (bar_w <= 20) return;

    int filled = std::clamp((value_pct * steps + 50) / 100, 0, steps);
    int seg_gap = std::max(4, bar_w / (steps * 8));
    int seg_w = (bar_w - seg_gap * (steps - 1)) / steps;
    int seg_h = std::max(14, r.h * 58 / 100);
    int seg_y = r.y + (r.h - seg_h) / 2;

    for (int i = 0; i < steps; ++i) {
        hal::Rect seg{bar_x + i * (seg_w + seg_gap), seg_y, seg_w, seg_h};
        if (i < filled) {
            c.fill_rect(seg, fill_color);
            c.draw_rect(seg, pal.border, 2);
        } else {
            c.fill_rect(seg, pal.paper);
            c.draw_rect(seg, pal.border_light, 2);
        }
    }
}

void draw_stepper_value(render::Canvas& c, render::FontManager& fonts, const Palette& pal,
                        HitRegistry& hits, const hal::Rect& r, const std::string& value_text,
                        int font_px, std::function<void()> on_minus,
                        std::function<void()> on_plus, const std::string& tag_prefix) {
    if (r.empty()) return;
    int btn_w = std::min(r.h + 24, r.w / 4);
    hal::Rect minus_r{r.x, r.y, btn_w, r.h};
    hal::Rect plus_r{r.x + r.w - btn_w, r.y, btn_w, r.h};
    hal::Rect mid_r{minus_r.x + minus_r.w + 8, r.y,
                    plus_r.x - 8 - (minus_r.x + minus_r.w + 8), r.h};

    draw_button(c, fonts, pal, hits, minus_r, "-", ButtonStyle::Outline, font_px + 6,
                std::move(on_minus), tag_prefix.empty() ? "" : (tag_prefix + "_minus"));
    c.fill_rect(mid_r, pal.surface);
    c.draw_rect(mid_r, pal.border, 2);
    c.draw_text_centered(mid_r, value_text, fonts, render::FontFamily::Sans,
                         render::FontStyle::Regular, font_px, pal.ink);
    draw_button(c, fonts, pal, hits, plus_r, "+", ButtonStyle::Outline, font_px + 6,
                std::move(on_plus), tag_prefix.empty() ? "" : (tag_prefix + "_plus"));
}

void draw_menu_card(render::Canvas& c, render::FontManager& fonts, const Palette& pal,
                    HitRegistry& hits, const hal::Rect& r, const MenuCardSpec& spec,
                    float scale, std::function<void()> on_tap) {
    if (r.empty()) return;
    uint32_t bg = spec.selected ? pal.ink : pal.paper;
    uint32_t bd = spec.destructive ? pal.danger : pal.border;
    uint32_t title_fg = spec.selected ? pal.paper : (spec.destructive ? pal.danger : pal.ink);
    uint32_t sub_fg = spec.selected ? pal.surface : pal.muted;

    c.fill_rect(r, bg);
    c.draw_rect(r, bd, spec.destructive ? 3 : 2);

    int pad_x = scaled_px(scale, 26);
    int left_x = r.x + pad_x;
    if (spec.show_icon) {
        int ic = std::min(scaled_px(scale, 34), r.h - 20);
        draw_icon(c, spec.icon, {left_x, r.y + (r.h - ic) / 2, ic, ic}, title_fg, 2);
        left_x += ic + scaled_px(scale, 18);
    }

    int right_edge = r.x + r.w - pad_x;
    if (spec.show_chevron) {
        int ch = std::min(scaled_px(scale, 26), r.h - 24);
        draw_icon(c, IconKind::ChevronRight,
                  {right_edge - ch, r.y + (r.h - ch) / 2, ch, ch}, title_fg, 2);
        right_edge -= ch + scaled_px(scale, 14);
    }

    if (!spec.badge_text.empty()) {
        int badge_px = scaled_px(scale, 26);
        float bw = fonts.measure_text(spec.badge_text, render::FontFamily::Sans,
                                      render::FontStyle::Regular, badge_px);
        int pill_w = static_cast<int>(bw) + scaled_px(scale, 28);
        int pill_h = std::min(r.h - scaled_px(scale, 26), scaled_px(scale, 46));
        hal::Rect pill{right_edge - pill_w, r.y + (r.h - pill_h) / 2, pill_w, pill_h};
        uint32_t pbg = spec.selected ? pal.paper : pal.paper;
        uint32_t pfg = spec.selected ? pal.ink : spec.badge_color;
        uint32_t pbd = spec.selected ? pal.paper : spec.badge_color;
        c.fill_rect(pill, pbg);
        c.draw_rect(pill, pbd, 2);
        c.draw_text_centered(pill, spec.badge_text, fonts, render::FontFamily::Sans,
                             render::FontStyle::Regular, badge_px, pfg);
        right_edge -= pill_w + scaled_px(scale, 16);
    }

    float max_txt_w = static_cast<float>(std::max(20, right_edge - left_x));
    int title_px = scaled_px(scale, 32);
    int sub_px = scaled_px(scale, 24);

    if (spec.subtitle.empty()) {
        render::FontMetrics fm =
            fonts.metrics(render::FontFamily::Sans, render::FontStyle::Regular, title_px);
        float by = static_cast<float>(r.y) + (static_cast<float>(r.h) + fm.ascender * 0.72f) * 0.5f;
        c.draw_text_elided(static_cast<float>(left_x), by, max_txt_w, spec.title, fonts,
                           render::FontFamily::Sans, render::FontStyle::Regular, title_px,
                           title_fg);
    } else {
        float ty = static_cast<float>(r.y) + static_cast<float>(r.h) * 0.44f;
        float sy = static_cast<float>(r.y) + static_cast<float>(r.h) * 0.77f;
        c.draw_text_elided(static_cast<float>(left_x), ty, max_txt_w, spec.title, fonts,
                           render::FontFamily::Sans, render::FontStyle::Regular, title_px,
                           title_fg);
        c.draw_text_elided(static_cast<float>(left_x), sy, max_txt_w, spec.subtitle, fonts,
                           render::FontFamily::Sans, render::FontStyle::Regular, sub_px, sub_fg);
    }

    if (on_tap) hits.add(r, std::move(on_tap), spec.tag);
}

void draw_breadcrumb_bar(render::Canvas& c, render::FontManager& fonts, const Palette& pal,
                         HitRegistry& hits, const hal::Rect& r,
                         const std::vector<std::string>& labels, int font_px,
                         std::function<void(std::size_t)> on_tap_crumb) {
    c.fill_rect(r, pal.surface);
    c.draw_hline(r.x, r.y + r.h - 2, r.w, pal.border, 2);

    float x = static_cast<float>(r.x + 20);
    render::FontMetrics fm =
        fonts.metrics(render::FontFamily::Sans, render::FontStyle::Regular, font_px);
    float by = static_cast<float>(r.y) + (static_cast<float>(r.h) + fm.ascender * 0.72f) * 0.5f;

    const std::string sep = "  >  ";
    float sep_w = fonts.measure_text(sep, render::FontFamily::Sans,
                                     render::FontStyle::Regular, font_px);

    for (std::size_t i = 0; i < labels.size(); ++i) {
        bool is_last = (i + 1 == labels.size());
        uint32_t fg = is_last ? pal.ink : pal.accent;
        float lw = fonts.measure_text(labels[i], render::FontFamily::Sans,
                                      render::FontStyle::Regular, font_px);
        int hit_w = static_cast<int>(lw) + 12;
        hal::Rect hit_r{static_cast<int>(x) - 6, r.y, hit_w, r.h};
        c.draw_text(x, by, labels[i], fonts, render::FontFamily::Sans,
                    render::FontStyle::Regular, font_px, fg);
        if (!is_last) {
            // Crisp underline for parent breadcrumb links
            c.draw_hline(static_cast<int>(x), static_cast<int>(by) + 4,
                         static_cast<int>(lw), pal.accent, 2);
            if (on_tap_crumb) {
                hits.add(hit_r, [on_tap_crumb, i]() { on_tap_crumb(i); },
                         "crumb_" + std::to_string(i));
            }
            x += lw;
            c.draw_text(x, by, sep, fonts, render::FontFamily::Sans,
                        render::FontStyle::Regular, font_px, pal.muted);
            x += sep_w;
        } else {
            x += lw;
        }
        if (x > static_cast<float>(r.x + r.w - 20)) break;
    }
}

void draw_pagination_bar(render::Canvas& c, render::FontManager& fonts, const Palette& pal,
                         HitRegistry& hits, const hal::Rect& r, int current_page,
                         int total_pages, int font_px,
                         std::function<void()> on_prev, std::function<void()> on_next,
                         const std::string& tag_prefix) {
    int safe_total = std::max(1, total_pages);
    int safe_cur = std::clamp(current_page, 0, safe_total - 1);

    c.fill_rect(r, pal.paper);
    c.draw_hline(r.x, r.y, r.w, pal.border, 2);

    int pad_y = std::max(6, r.h / 8);
    int bh = r.h - pad_y * 2;
    int bw = std::min(r.w / 4, bh * 3 + 40);

    hal::Rect prev_r{r.x + 16, r.y + pad_y, bw, bh};
    hal::Rect next_r{r.x + r.w - 16 - bw, r.y + pad_y, bw, bh};

    draw_button(c, fonts, pal, hits, prev_r, "< Prev",
                safe_cur > 0 ? ButtonStyle::Outline : ButtonStyle::Disabled, font_px,
                std::move(on_prev), tag_prefix + "_prev");
    draw_button(c, fonts, pal, hits, next_r, "Next >",
                safe_cur + 1 < safe_total ? ButtonStyle::Outline : ButtonStyle::Disabled, font_px,
                std::move(on_next), tag_prefix + "_next");

    std::string label = "Page " + std::to_string(safe_cur + 1) + " / " + std::to_string(safe_total);
    hal::Rect mid{prev_r.x + prev_r.w, r.y, next_r.x - (prev_r.x + prev_r.w), r.h};
    c.draw_text_centered(mid, label, fonts, render::FontFamily::Sans,
                         render::FontStyle::Regular, font_px, pal.ink);
}

void draw_keyboard_modal(render::Canvas& c, render::FontManager& fonts, const Palette& pal,
                         HitRegistry& hits, const hal::Rect& bounds, KeyboardState& kb,
                         float scale) {
    if (!kb.open) return;
    // Clear modal backdrop with crisp frame
    c.fill_rect(bounds, pal.paper);
    c.draw_rect(bounds, pal.border, 3);
    // Block taps falling through modal onto underlying UI; keys registered below take precedence.
    hits.add(bounds, []() {}, "kb_guard");

    int pad = scaled_px(scale, 28);
    int inner_w = bounds.w - pad * 2;
    int cur_y = bounds.y + pad;

    // Header bar
    int title_px = scaled_px(scale, 34);
    c.draw_text(static_cast<float>(bounds.x + pad),
                static_cast<float>(cur_y + scaled_px(scale, 36)),
                kb.title, fonts, render::FontFamily::Serif, render::FontStyle::Bold,
                title_px, pal.ink);

    int cancel_w = scaled_px(scale, 150);
    int hdr_h = scaled_px(scale, 58);
    hal::Rect cancel_r{bounds.x + bounds.w - pad - cancel_w, cur_y, cancel_w, hdr_h};
    draw_button(c, fonts, pal, hits, cancel_r, "Cancel", ButtonStyle::Danger,
                scaled_px(scale, 26), [&kb]() {
                    auto cb = kb.on_cancel;
                    kb.close();
                    if (cb) cb();
                }, "kb_cancel");
    cur_y += hdr_h + scaled_px(scale, 18);

    // Input field box
    int field_h = scaled_px(scale, 76);
    hal::Rect field_r{bounds.x + pad, cur_y, inner_w, field_h};
    c.fill_rect(field_r, pal.surface);
    c.draw_rect(field_r, pal.border, 2);
    std::string shown = kb.masked ? std::string(kb.text.size(), '*') : kb.text;
    shown.push_back('_');
    int field_px = scaled_px(scale, 30);
    c.draw_text_elided(static_cast<float>(field_r.x + scaled_px(scale, 20)),
                       static_cast<float>(field_r.y + field_h * 64 / 100),
                       static_cast<float>(field_r.w - scaled_px(scale, 40)),
                       shown, fonts, render::FontFamily::Mono, render::FontStyle::Regular,
                       field_px, pal.ink);
    cur_y += field_h + scaled_px(scale, 24);

    // Key rows
    const std::vector<std::string> alpha_rows = {
        "qwertyuiop",
        "asdfghjkl",
        "zxcvbnm",
    };
    const std::vector<std::string> sym_rows = {
        "1234567890",
        "-/:;()$&@\"",
        ".,?!'_+=#",
    };
    const auto& rows = kb.symbols ? sym_rows : alpha_rows;
    int key_gap = std::max(4, scaled_px(scale, 10));
    int key_h = std::min(scaled_px(scale, 88),
                         (bounds.y + bounds.h - cur_y - pad - key_gap * 4) / 4);
    if (key_h < 36) key_h = 36;
    int key_px = scaled_px(scale, 28);

    for (std::size_t ri = 0; ri < rows.size(); ++ri) {
        const std::string& row = rows[ri];
        int count = static_cast<int>(row.size());
        int kw = (inner_w - key_gap * (count - 1)) / count;
        int row_w = kw * count + key_gap * (count - 1);
        int rx = bounds.x + pad + (inner_w - row_w) / 2;

        for (int ci = 0; ci < count; ++ci) {
            char ch = row[static_cast<std::size_t>(ci)];
            if (!kb.symbols && kb.shift && ch >= 'a' && ch <= 'z') {
                ch = static_cast<char>(ch - 'a' + 'A');
            }
            std::string lbl(1, ch);
            hal::Rect kr{rx + ci * (kw + key_gap), cur_y, kw, key_h};
            draw_button(c, fonts, pal, hits, kr, lbl, ButtonStyle::Outline, key_px,
                        [&kb, ch]() { kb.text.push_back(ch); }, "kb_key_" + lbl);
        }
        cur_y += key_h + key_gap;
    }

    // Bottom control row: [ Shift/Sym ] [ Space ] [ Del ] [ Save ]
    int sym_w = inner_w * 17 / 100;
    int shift_w = inner_w * 15 / 100;
    int del_w = inner_w * 15 / 100;
    int save_w = inner_w * 20 / 100;
    int space_w = inner_w - sym_w - shift_w - del_w - save_w - key_gap * 4;
    int bx = bounds.x + pad;

    draw_button(c, fonts, pal, hits, {bx, cur_y, sym_w, key_h},
                kb.symbols ? "ABC" : "123",
                kb.symbols ? ButtonStyle::Solid : ButtonStyle::Outline,
                scaled_px(scale, 24), [&kb]() { kb.symbols = !kb.symbols; }, "kb_sym");
    bx += sym_w + key_gap;

    draw_button(c, fonts, pal, hits, {bx, cur_y, shift_w, key_h},
                "Shift", kb.shift ? ButtonStyle::Solid : ButtonStyle::Outline,
                scaled_px(scale, 24), [&kb]() { kb.shift = !kb.shift; }, "kb_shift");
    bx += shift_w + key_gap;

    draw_button(c, fonts, pal, hits, {bx, cur_y, space_w, key_h},
                "Space", ButtonStyle::Outline, scaled_px(scale, 24),
                [&kb]() { kb.text.push_back(' '); }, "kb_space");
    bx += space_w + key_gap;

    draw_button(c, fonts, pal, hits, {bx, cur_y, del_w, key_h},
                "Del", ButtonStyle::Outline, scaled_px(scale, 24),
                [&kb]() {
                    if (!kb.text.empty()) kb.text.pop_back();
                }, "kb_del");
    bx += del_w + key_gap;

    draw_button(c, fonts, pal, hits, {bx, cur_y, save_w, key_h},
                "Save", ButtonStyle::Accent, scaled_px(scale, 26),
                [&kb]() {
                    std::string val = kb.text;
                    auto cb = kb.on_submit;
                    kb.close();
                    if (cb) cb(val);
                }, "kb_save");
}

void draw_chip_bar(render::Canvas& c, render::FontManager& fonts, const Palette& pal,
                   HitRegistry& hits, const hal::Rect& r,
                   const std::vector<std::string>& labels, int selected_idx,
                   int font_px, std::function<void(int)> on_select,
                   const std::string& tag_prefix) {
    if (labels.empty() || r.empty()) return;
    int gap = std::max(6, r.h / 6);
    int n = static_cast<int>(labels.size());
    int chip_w = (r.w - gap * (n - 1)) / n;
    if (chip_w < 20) return;

    int x = r.x;
    for (int i = 0; i < n; ++i) {
        int cw = (i == n - 1) ? (r.x + r.w - x) : chip_w;
        hal::Rect cr{x, r.y, cw, r.h};
        bool sel = (i == selected_idx);
        draw_button(c, fonts, pal, hits, cr, labels[static_cast<std::size_t>(i)],
                    sel ? ButtonStyle::Solid : ButtonStyle::Outline, font_px,
                    [on_select, i]() {
                        if (on_select) on_select(i);
                    },
                    tag_prefix + "_" + std::to_string(i), 2);
        x += cw + gap;
    }
}

void draw_status_banner(render::Canvas& c, render::FontManager& fonts, const Palette& pal,
                        HitRegistry& hits, const hal::Rect& r,
                        uint32_t accent_color, const std::string& title,
                        const std::string& subtitle, float scale,
                        const std::string& action_label,
                        std::function<void()> on_action,
                        const std::string& action_tag) {
    if (r.empty()) return;
    c.fill_rect(r, pal.surface);
    c.draw_rect(r, pal.border_light, 2);
    int stripe_w = std::max(4, scaled_px(scale, 8));
    c.fill_rect({r.x, r.y, stripe_w, r.h}, accent_color);

    int pad_x = scaled_px(scale, 18);
    int tx = r.x + stripe_w + pad_x;
    int right_edge = r.x + r.w - pad_x;

    if (!action_label.empty() && on_action) {
        int btn_w = std::min(r.w / 3, scaled_px(scale, 220));
        int btn_h = std::max(28, r.h - scaled_px(scale, 24));
        if (btn_h > r.h - 8) btn_h = r.h - 8;
        int by = r.y + (r.h - btn_h) / 2;
        hal::Rect br{right_edge - btn_w, by, btn_w, btn_h};
        draw_button(c, fonts, pal, hits, br, action_label, ButtonStyle::Outline,
                    scaled_px(scale, 22), std::move(on_action), action_tag, 2);
        right_edge = br.x - pad_x;
    }

    int avail_w = std::max(40, right_edge - tx);
    int title_px = scaled_px(scale, 24);
    int sub_px = scaled_px(scale, 20);

    std::string t = title;
    while (t.size() > 4 &&
           fonts.measure_text(t, render::FontFamily::Sans, render::FontStyle::Regular,
                              static_cast<float>(title_px)) > static_cast<float>(avail_w)) {
        t.resize(t.size() - 4);
        t += "...";
    }

    if (subtitle.empty()) {
        float baseline = static_cast<float>(r.y + (r.h + title_px * 3 / 4) / 2);
        c.draw_text(static_cast<float>(tx), baseline, t, fonts,
                    render::FontFamily::Sans, render::FontStyle::Regular,
                    static_cast<float>(title_px), pal.ink);
    } else {
        std::string sub = subtitle;
        while (sub.size() > 4 &&
               fonts.measure_text(sub, render::FontFamily::Sans, render::FontStyle::Regular,
                                  static_cast<float>(sub_px)) > static_cast<float>(avail_w)) {
            sub.resize(sub.size() - 4);
            sub += "...";
        }
        float t_y = static_cast<float>(r.y + r.h * 40 / 100 + title_px / 4);
        float s_y = static_cast<float>(r.y + r.h * 74 / 100 + sub_px / 4);
        c.draw_text(static_cast<float>(tx), t_y, t, fonts,
                    render::FontFamily::Sans, render::FontStyle::Regular,
                    static_cast<float>(title_px), pal.ink);
        c.draw_text(static_cast<float>(tx), s_y, sub, fonts,
                    render::FontFamily::Sans, render::FontStyle::Regular,
                    static_cast<float>(sub_px), pal.muted);
    }
}

}  // namespace tome::ui
