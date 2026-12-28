#pragma once

#include "hal/types.hpp"
#include "render/canvas.hpp"
#include "render/font_manager.hpp"

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace tome::ui {

// High-contrast e-ink palette tuned for Kobo Libra Colour (Kaleido 3).
// Crisp black/white primary chrome with restrained semantic colors.
struct Palette {
    uint32_t paper        = 0x00FFFFFFu;
    uint32_t surface      = 0x00F2F2F2u;
    uint32_t ink          = 0x00141414u;
    uint32_t muted        = 0x00555555u;
    uint32_t disabled     = 0x00999999u;
    uint32_t border       = 0x00141414u;
    uint32_t border_light = 0x00AAAAAAu;

    // Kaleido 3 semantic accents
    uint32_t accent  = 0x001B4F9Cu;  // Cobalt blue (selected / info / links)
    uint32_t success = 0x001D6F42u;  // Forest green (connected / running / saved)
    uint32_t warning = 0x00B45309u;  // Warm amber (warmth / caution)
    uint32_t danger  = 0x00B91C1Cu;  // Crimson (destructive / forget / power off / error)
    uint32_t info    = 0x000F766Eu;  // Teal (active highlight / controller test)
};

// Simple scale helper so widgets stay crisp at both 1264x1680 and smaller test displays (600x800).
inline float ui_scale(int w, int h) {
    float sx = static_cast<float>(w) / 1264.0f;
    float sy = static_cast<float>(h) / 1680.0f;
    float s = sx < sy ? sx : sy;
    if (s < 0.45f) s = 0.45f;
    if (s > 1.25f) s = 1.25f;
    return s;
}

inline int scaled_px(float s, int base) {
    int v = static_cast<int>(s * static_cast<float>(base) + 0.5f);
    return v < 1 ? 1 : v;
}

class HitRegistry {
public:
    struct Entry {
        hal::Rect rect;
        std::function<void()> callback;
        std::string tag;
    };

    void clear() { entries_.clear(); }

    void add(const hal::Rect& r, std::function<void()> cb, std::string tag = {}) {
        if (r.empty() || !cb) return;
        entries_.push_back({r, std::move(cb), std::move(tag)});
    }

    // Reverse iteration so overlays/modals registered last take precedence.
    bool dispatch(int x, int y) const {
        for (auto it = entries_.rbegin(); it != entries_.rend(); ++it) {
            const auto& r = it->rect;
            if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) {
                if (it->callback) it->callback();
                return true;
            }
        }
        return false;
    }

    const hal::Rect* find_tag(const std::string& tag) const {
        for (auto it = entries_.rbegin(); it != entries_.rend(); ++it) {
            if (it->tag == tag) return &it->rect;
        }
        return nullptr;
    }

    const std::vector<Entry>& entries() const { return entries_; }

private:
    std::vector<Entry> entries_;
};

enum class IconKind {
    BackArrow,
    Display,
    Connectivity,
    Gestures,
    Wifi,
    Bluetooth,
    ChevronRight,
    Lock,
    Refresh,
    Check,
    Warning,
    Sync,
    Terminal,
    Sliders,
    Bookmark,
    Search,
    Book,
    Download,
    Star,
    Globe
};

void draw_icon(render::Canvas& c, IconKind kind, const hal::Rect& box, uint32_t color,
               int thickness = 2);

enum class ButtonStyle {
    Outline,
    Solid,
    Accent,
    Danger,
    Disabled
};

void draw_button(render::Canvas& c, render::FontManager& fonts, const Palette& pal,
                 HitRegistry& hits, const hal::Rect& r, const std::string& label,
                 ButtonStyle style, int font_px, std::function<void()> on_tap,
                 const std::string& tag = {}, int border_px = 2);

void draw_toggle_pill(render::Canvas& c, render::FontManager& fonts, const Palette& pal,
                      HitRegistry& hits, const hal::Rect& r, const std::string& label,
                      bool is_on, int font_px, std::function<void()> on_tap,
                      const std::string& tag = {}, IconKind icon = IconKind::Wifi,
                      bool show_icon = false);

void draw_segmented_control(render::Canvas& c, render::FontManager& fonts, const Palette& pal,
                            HitRegistry& hits, const hal::Rect& r,
                            const std::vector<std::string>& options, int selected_idx,
                            int font_px, std::function<void(int)> on_select,
                            const std::string& tag_prefix = {},
                            uint32_t active_color = 0x00141414u);

// Discrete [-] [■■■■□□□□□□] [+] stepper with segmented progress blocks (no drag sliders!).
void draw_stepper_bar(render::Canvas& c, render::FontManager& fonts, const Palette& pal,
                      HitRegistry& hits, const hal::Rect& r, int value_pct, int steps,
                      uint32_t fill_color, int font_px, std::function<void()> on_minus,
                      std::function<void()> on_plus, const std::string& tag_prefix = {});

// Discrete [-]   18 pt   [+] value stepper.
void draw_stepper_value(render::Canvas& c, render::FontManager& fonts, const Palette& pal,
                        HitRegistry& hits, const hal::Rect& r, const std::string& value_text,
                        int font_px, std::function<void()> on_minus,
                        std::function<void()> on_plus, const std::string& tag_prefix = {});

struct MenuCardSpec {
    std::string title;
    std::string subtitle;
    std::string badge_text;
    uint32_t badge_color = 0x00555555u;
    bool show_chevron = true;
    bool selected = false;
    bool destructive = false;
    IconKind icon = IconKind::Sliders;
    bool show_icon = false;
    std::string tag;
};

void draw_menu_card(render::Canvas& c, render::FontManager& fonts, const Palette& pal,
                    HitRegistry& hits, const hal::Rect& r, const MenuCardSpec& spec,
                    float scale, std::function<void()> on_tap);

void draw_breadcrumb_bar(render::Canvas& c, render::FontManager& fonts, const Palette& pal,
                         HitRegistry& hits, const hal::Rect& r,
                         const std::vector<std::string>& labels, int font_px,
                         std::function<void(std::size_t)> on_tap_crumb);

void draw_pagination_bar(render::Canvas& c, render::FontManager& fonts, const Palette& pal,
                         HitRegistry& hits, const hal::Rect& r, int current_page,
                         int total_pages, int font_px,
                         std::function<void()> on_prev, std::function<void()> on_next,
                         const std::string& tag_prefix = "page");

// Horizontal row of selectable filter chips/pills (Books/Articles, EPUB/PDF/TXT, sort order).
void draw_chip_bar(render::Canvas& c, render::FontManager& fonts, const Palette& pal,
                   HitRegistry& hits, const hal::Rect& r,
                   const std::vector<std::string>& labels, int selected_idx,
                   int font_px, std::function<void(int)> on_select,
                   const std::string& tag_prefix = "chip");

// Bordered e-ink status banner with left semantic accent bar and optional action button.
void draw_status_banner(render::Canvas& c, render::FontManager& fonts, const Palette& pal,
                        HitRegistry& hits, const hal::Rect& r,
                        uint32_t accent_color, const std::string& title,
                        const std::string& subtitle, float scale,
                        const std::string& action_label = {},
                        std::function<void()> on_action = {},
                        const std::string& action_tag = {});

// Reusable crisp on-screen keyboard modal for Wi-Fi passwords, URLs, hostnames, API keys.
struct KeyboardState {
    bool open = false;
    std::string title;
    std::string text;
    bool masked = false;
    bool shift = false;
    bool symbols = false;
    std::function<void(const std::string&)> on_submit;
    std::function<void()> on_cancel;

    void show(std::string modal_title, std::string initial_text, bool is_masked,
              std::function<void(const std::string&)> submit_cb,
              std::function<void()> cancel_cb = {}) {
        open = true;
        title = std::move(modal_title);
        text = std::move(initial_text);
        masked = is_masked;
        shift = false;
        symbols = false;
        on_submit = std::move(submit_cb);
        on_cancel = std::move(cancel_cb);
    }

    void close() {
        open = false;
        on_submit = nullptr;
        on_cancel = nullptr;
    }
};

void draw_keyboard_modal(render::Canvas& c, render::FontManager& fonts, const Palette& pal,
                         HitRegistry& hits, const hal::Rect& bounds, KeyboardState& kb,
                         float scale);

}  // namespace tome::ui
