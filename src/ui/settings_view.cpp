#include "ui/settings_view.hpp"
#include "net/books_api_client.hpp"

#include <algorithm>
#include <chrono>
#include <array>
#include <cmath>
#include <string>

namespace tome::ui {
namespace {

constexpr std::array<int, 5> kWifiTimeoutStepsSec = {60, 120, 300, 600, 0};

const char* corner_slot_title(hal::CornerSlot slot) {
    switch (slot) {
        case hal::CornerSlot::TopLeft:     return "Top-Left Corner";
        case hal::CornerSlot::TopRight:    return "Top-Right Corner";
        case hal::CornerSlot::BottomLeft:  return "Bottom-Left Corner";
        case hal::CornerSlot::BottomRight: return "Bottom-Right Corner";
    }
    return "Corner";
}

const char* corner_slot_short(hal::CornerSlot slot) {
    switch (slot) {
        case hal::CornerSlot::TopLeft:     return "Top-Left";
        case hal::CornerSlot::TopRight:    return "Top-Right";
        case hal::CornerSlot::BottomLeft:  return "Bottom-Left";
        case hal::CornerSlot::BottomRight: return "Bottom-Right";
    }
    return "Corner";
}

std::string timeout_label(int sec) {
    if (sec <= 0) return "Never";
    if (sec < 60) return std::to_string(sec) + "s";
    return std::to_string(sec / 60) + " min";
}

std::string signal_bars(int dbm) {
    if (dbm >= -55) return "[||||]";
    if (dbm >= -67) return "[||| ]";
    if (dbm >= -78) return "[||  ]";
    return "[|   ]";
}

}  // namespace

const std::vector<hal::CornerAction>& SettingsView::selectable_actions() {
    static const std::vector<hal::CornerAction> kActions = {
        hal::CornerAction::None,
        hal::CornerAction::NextPage,
        hal::CornerAction::PrevPage,
        hal::CornerAction::ToggleFrontlight,
        hal::CornerAction::ToggleDarkMode,
        hal::CornerAction::BookmarkPage,
        hal::CornerAction::OpenToc,
        hal::CornerAction::ToggleWifi,
        hal::CornerAction::FullRefresh,
        hal::CornerAction::ToggleTouchLock,
        hal::CornerAction::BrightnessUp,
        hal::CornerAction::BrightnessDown,
    };
    return kActions;
}

SettingsView::SettingsView(hal::DisplayHAL& display, hal::FrontlightHAL& frontlight,
                           hal::PowerWifiHAL& power_wifi, hal::BluetoothHAL& bluetooth,
                           hal::SshServiceHAL& ssh_service, hal::GestureRecognizer& gestures,
                           library::Database& db, render::FontManager& fonts)
    : display_(display),
      frontlight_(frontlight),
      power_wifi_(power_wifi),
      bluetooth_(bluetooth),
      ssh_service_(ssh_service),
      gestures_(gestures),
      db_(db),
      fonts_(fonts) {
    init_default_bindings();
    open(SettingsTab::Display);
}

void SettingsView::init_default_bindings() {
    const std::size_t count = static_cast<std::size_t>(hal::Bt8BitDoButton::Count);
    for (std::size_t i = 0; i < count; ++i) {
        state_.bt8bitdo_map[i] = hal::bt8bitdo_default_action(static_cast<hal::Bt8BitDoButton>(i));
    }
}

void SettingsView::open(SettingsTab tab) {
    keyboard_.close();
    switch_tab(tab);
}

void SettingsView::switch_tab(SettingsTab tab) {
    active_tab_ = tab;
    nav_stack_.clear();
    switch (tab) {
        case SettingsTab::Display:
            nav_stack_.push_back({SettingsRoute::Display, "Display", 0, 0, 0});
            break;
        case SettingsTab::Connectivity:
            nav_stack_.push_back({SettingsRoute::Connectivity, "Connectivity", 0, 0, 0});
            break;
        case SettingsTab::Interface:
            nav_stack_.push_back({SettingsRoute::Interface, "Interface", 0, 0, 0});
            break;
    }
}

void SettingsView::push_route(SettingsRoute route, const std::string& label, int param, int param2) {
    nav_stack_.push_back({route, label, 0, param, param2});
    if (route == SettingsRoute::Wifi) refresh_wifi_list();
    if (route == SettingsRoute::Bluetooth) refresh_bt_list();
}

void SettingsView::pop_to_crumb(std::size_t index) {
    if (index < nav_stack_.size()) {
        nav_stack_.resize(index + 1);
    }
}

SettingsRoute SettingsView::current_route() const {
    return nav_stack_.empty() ? SettingsRoute::Display : nav_stack_.back().route;
}

int SettingsView::current_page() const {
    return nav_stack_.empty() ? 0 : nav_stack_.back().current_page;
}

void SettingsView::set_current_page(int page) {
    if (!nav_stack_.empty()) {
        nav_stack_.back().current_page = std::max(0, page);
    }
}

void SettingsView::refresh_wifi_list() {
    if (power_wifi_.wifi_state() != hal::WifiState::Off) {
        scanned_wifi_ = power_wifi_.scan_networks();
    } else {
        scanned_wifi_.clear();
    }
}

void SettingsView::refresh_bt_list(bool do_scan) {
    bt_devices_ = bluetooth_.known_devices();
    if (do_scan && bluetooth_.is_powered()) {
        auto scanned = bluetooth_.scan(6);
        for (const auto& s : scanned) {
            bool found = false;
            for (auto& d : bt_devices_) {
                if (d.mac == s.mac) {
                    found = true;
                    break;
                }
            }
            if (!found) bt_devices_.push_back(s);
        }
    }
    std::sort(bt_devices_.begin(), bt_devices_.end(),
              [](const hal::BtDevice& a, const hal::BtDevice& b) {
                  if (a.connected != b.connected) return a.connected;
                  if (a.paired != b.paired) return a.paired;
                  if (a.is_8bitdo != b.is_8bitdo) return a.is_8bitdo;
                  return a.name < b.name;
              });
}

int SettingsView::timeout_step_index() const {
    for (int i = 0; i < static_cast<int>(kWifiTimeoutStepsSec.size()); ++i) {
        if (kWifiTimeoutStepsSec[static_cast<std::size_t>(i)] == state_.wifi_idle_timeout_sec) {
            return i;
        }
    }
    return 0;
}

void SettingsView::set_timeout_from_step(int idx) {
    int safe = std::clamp(idx, 0, static_cast<int>(kWifiTimeoutStepsSec.size()) - 1);
    state_.wifi_idle_timeout_sec = kWifiTimeoutStepsSec[static_cast<std::size_t>(safe)];
    power_wifi_.set_idle_timeout_sec(
        state_.wifi_idle_timeout_sec > 0 ? state_.wifi_idle_timeout_sec : 86400);
    notify_changed();
}

void SettingsView::notify_changed() {
    if (cbs_.on_settings_changed) cbs_.on_settings_changed();
}

void SettingsView::toast(const std::string& msg) {
    if (cbs_.on_toast) cbs_.on_toast(msg);
}

bool SettingsView::handle_bt_hid_event(uint16_t raw_code, hal::KeyCode /*mapped_key*/) {
    if (!bt_test_mode_) return false;
    last_bt_raw_code_ = raw_code;
    auto btn = hal::bt8bitdo_from_raw_code(raw_code);
    if (btn != hal::Bt8BitDoButton::Count) {
        last_bt_btn_ = btn;
        selected_bt_btn_ = btn;
        auto act = state_.bt8bitdo_map[static_cast<std::size_t>(btn)];
        last_bt_label_ = std::string(hal::bt8bitdo_button_name(btn)) + " (code " +
                         std::to_string(raw_code) + ") -> " + hal::corner_action_label(act);
    } else {
        last_bt_btn_ = hal::Bt8BitDoButton::Count;
        last_bt_label_ = "Raw HID code " + std::to_string(raw_code) + " (unmapped)";
    }
    return true;
}

bool SettingsView::handle_tap(int x, int y, int /*screen_w*/, int screen_h) {
    int ov_h = overlay_height(screen_h);
    if (overlay_mode_ && !keyboard_.open && y >= ov_h) {
        if (cbs_.on_dismiss) cbs_.on_dismiss();
        return true;
    }
    return hits_.dispatch(x, y);
}

void SettingsView::render(render::Canvas& c, int screen_w, int screen_h) {
    hits_.clear();
    const float s = ui_scale(screen_w, screen_h);
    const int ov_h = overlay_height(screen_h);

    hal::Rect panel{0, 0, screen_w, ov_h};
    c.fill_rect(panel, pal_.paper);

    // Exposed reading area divider when in overlay mode
    if (overlay_mode_) {
        c.draw_hline(0, ov_h - 4, screen_w, pal_.ink, 4);
    }

    int top_h = scaled_px(s, 112);
    hal::Rect top_bar{0, 0, screen_w, top_h};
    render_top_bar(c, top_bar, s);

    int cur_y = top_h;
    // Stateful breadcrumb bar for all views & sub-menus
    int crumb_h = scaled_px(s, 64);
    std::vector<std::string> labels;
    labels.push_back("Settings");
    for (const auto& entry : nav_stack_) {
        labels.push_back(entry.label);
    }
    draw_breadcrumb_bar(c, fonts_, pal_, hits_, {0, cur_y, screen_w, crumb_h}, labels,
                        scaled_px(s, 25), [this](std::size_t idx) {
                            if (idx == 0) {
                                switch_tab(active_tab_);
                            } else {
                                pop_to_crumb(idx - 1);
                            }
                        });
    cur_y += crumb_h;

    int content_h = (overlay_mode_ ? ov_h - 4 : screen_h) - cur_y;
    hal::Rect body{0, cur_y, screen_w, std::max(100, content_h)};
    render_content(c, body, s);

    // On-screen keyboard modal overlays the panel cleanly with zero animation.
    if (keyboard_.open) {
        int pad = scaled_px(s, 24);
        int kh = std::min(screen_h - pad * 2, scaled_px(s, 820));
        hal::Rect kb_box{pad, std::max(pad, (ov_h - kh) / 2), screen_w - pad * 2, kh};
        draw_keyboard_modal(c, fonts_, pal_, hits_, kb_box, keyboard_, s);
    }
}

void SettingsView::render_top_bar(render::Canvas& c, const hal::Rect& bar, float scale) {
    c.fill_rect(bar, pal_.paper);
    c.draw_hline(bar.x, bar.y + bar.h - 2, bar.w, pal_.ink, 2);

    int pad_x = scaled_px(scale, 20);
    int pad_y = scaled_px(scale, 16);
    int bh = bar.h - pad_y * 2;
    int gap = scaled_px(scale, 12);
    int font_px = scaled_px(scale, 24);

    // Leading: [ <- Library ]
    int lib_w = std::max(scaled_px(scale, 170), bar.w * 16 / 100);
    hal::Rect lib_r{bar.x + pad_x, bar.y + pad_y, lib_w, bh};
    c.fill_rect(lib_r, pal_.paper);
    c.draw_rect(lib_r, pal_.border, 2);
    int ic = std::max(14, bh - scaled_px(scale, 30));
    draw_icon(c, IconKind::BackArrow, {lib_r.x + 8, lib_r.y + (bh - ic) / 2, ic, ic}, pal_.ink, 2);
    c.draw_text_centered({lib_r.x + ic + 6, lib_r.y, lib_r.w - ic - 12, bh}, "Library",
                         fonts_, render::FontFamily::Sans, render::FontStyle::Regular,
                         font_px, pal_.ink);
    hits_.add(lib_r, [this]() {
        if (cbs_.on_exit_to_library) cbs_.on_exit_to_library();
    }, "topbar_library");

    // Trailing: [ Wi-Fi ] and [ BT ] quick toggles (inverted black when ON)
    int q_w = std::max(scaled_px(scale, 120), bar.w * 11 / 100);
    hal::Rect bt_r{bar.x + bar.w - pad_x - q_w, bar.y + pad_y, q_w, bh};
    hal::Rect wifi_r{bt_r.x - gap - q_w, bar.y + pad_y, q_w, bh};

    bool wifi_on = (power_wifi_.wifi_state() != hal::WifiState::Off);
    bool bt_on = bluetooth_.is_powered();
    draw_toggle_pill(c, fonts_, pal_, hits_, wifi_r, "Wi-Fi", wifi_on,
                     scaled_px(scale, 22), [this]() {
                         if (cbs_.on_toggle_wifi_quick) cbs_.on_toggle_wifi_quick();
                     }, "topbar_wifi", IconKind::Wifi, false);
    draw_toggle_pill(c, fonts_, pal_, hits_, bt_r, "BT", bt_on,
                     scaled_px(scale, 22), [this]() {
                         if (cbs_.on_toggle_bt_quick) cbs_.on_toggle_bt_quick();
                     }, "topbar_bt", IconKind::Bluetooth, false);

    // Center: 3 Category Tabs (Display, Connectivity, Interface)
    int center_x = lib_r.x + lib_r.w + gap * 2;
    int center_w = wifi_r.x - gap * 2 - center_x;
    int tab_w = (center_w - gap * 2) / 3;

    struct TabDef { SettingsTab tab; const char* lbl; IconKind icon; const char* tag; };
    const TabDef tabs[3] = {
        {SettingsTab::Display, "Display", IconKind::Display, "tab_display"},
        {SettingsTab::Connectivity, "Connect", IconKind::Connectivity, "tab_connectivity"},
        {SettingsTab::Interface, "Gestures", IconKind::Gestures, "tab_interface"},
    };
    for (int i = 0; i < 3; ++i) {
        hal::Rect tr{center_x + i * (tab_w + gap), bar.y + pad_y, tab_w, bh};
        bool active = (active_tab_ == tabs[i].tab);
        uint32_t bg = active ? pal_.ink : pal_.paper;
        uint32_t fg = active ? pal_.paper : pal_.ink;
        c.fill_rect(tr, bg);
        c.draw_rect(tr, pal_.border, 2);
        if (tr.w >= scaled_px(scale, 130)) {
            int tic = std::max(14, bh - scaled_px(scale, 34));
            draw_icon(c, tabs[i].icon, {tr.x + 10, tr.y + (bh - tic) / 2, tic, tic}, fg, 2);
            c.draw_text_centered({tr.x + tic + 8, tr.y, tr.w - tic - 14, bh}, tabs[i].lbl,
                                 fonts_, render::FontFamily::Sans, render::FontStyle::Regular,
                                 scaled_px(scale, 22), fg);
        } else {
            int tic = std::max(16, bh - scaled_px(scale, 26));
            draw_icon(c, tabs[i].icon, {tr.x + (tr.w - tic) / 2, tr.y + (bh - tic) / 2, tic, tic},
                      fg, 2);
        }
        SettingsTab target = tabs[i].tab;
        hits_.add(tr, [this, target]() { switch_tab(target); }, tabs[i].tag);
    }
}

void SettingsView::render_content(render::Canvas& c, const hal::Rect& body, float scale) {
    switch (current_route()) {
        case SettingsRoute::Display:             render_display_tab(c, body, scale); break;
        case SettingsRoute::Connectivity:        render_connectivity_tab(c, body, scale); break;
        case SettingsRoute::Wifi:                render_wifi_submenu(c, body, scale); break;
        case SettingsRoute::Bluetooth:           render_bluetooth_submenu(c, body, scale); break;
        case SettingsRoute::BluetoothController: render_8bitdo_submenu(c, body, scale); break;
        case SettingsRoute::BooksApi:            render_books_api_submenu(c, body, scale); break;
        case SettingsRoute::BooksApiDomains:     render_books_api_domains_submenu(c, body, scale); break;
        case SettingsRoute::SshDaemon:           render_ssh_submenu(c, body, scale); break;
        case SettingsRoute::NetworkAdvanced:     render_network_advanced_submenu(c, body, scale); break;
        case SettingsRoute::Interface:           render_interface_tab(c, body, scale); break;
        case SettingsRoute::CornerConfig:        render_corner_config(c, body, scale); break;
        case SettingsRoute::CornerActionPicker:  render_corner_action_picker(c, body, scale); break;
    }
}

void SettingsView::render_display_tab(render::Canvas& c, const hal::Rect& body, float scale) {
    const int pag_h = scaled_px(scale, 94);
    const int total_pages = 2;
    int page = std::clamp(current_page(), 0, total_pages - 1);
    set_current_page(page);

    int pad_x = scaled_px(scale, 36);
    int inner_w = body.w - pad_x * 2;
    int y = body.y + scaled_px(scale, 28);
    int label_px = scaled_px(scale, 28);
    int ctrl_h = scaled_px(scale, 76);
    int gap = scaled_px(scale, 28);

    if (page == 0) {
        // Brightness stepper bar
        int bright = frontlight_.brightness();
        c.draw_text(static_cast<float>(body.x + pad_x), static_cast<float>(y + label_px),
                    "Brightness: " + std::to_string(bright) + "%",
                    fonts_, render::FontFamily::Sans, render::FontStyle::Regular,
                    label_px, pal_.ink);
        y += label_px + scaled_px(scale, 14);
        draw_stepper_bar(c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, ctrl_h},
                         bright, 10, pal_.ink, scaled_px(scale, 26),
                         [this]() { if (cbs_.on_step_brightness) cbs_.on_step_brightness(-10); },
                         [this]() { if (cbs_.on_step_brightness) cbs_.on_step_brightness(+10); },
                         "disp_bright");
        y += ctrl_h + gap;

        // Warmth stepper bar (Amber semantic fill)
        int warmth = frontlight_.warmth();
        c.draw_text(static_cast<float>(body.x + pad_x), static_cast<float>(y + label_px),
                    "Warmth (Color Temp): " + std::to_string(warmth) + "%",
                    fonts_, render::FontFamily::Sans, render::FontStyle::Regular,
                    label_px, pal_.ink);
        y += label_px + scaled_px(scale, 14);
        draw_stepper_bar(c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, ctrl_h},
                         warmth, 10, pal_.warning, scaled_px(scale, 26),
                         [this]() { if (cbs_.on_step_warmth) cbs_.on_step_warmth(-10); },
                         [this]() { if (cbs_.on_step_warmth) cbs_.on_step_warmth(+10); },
                         "disp_warmth");
        y += ctrl_h + gap;

        // Font Family selector (cycles all loaded custom + built-in fonts)
        render::FontFamily fam = cbs_.get_font_family ? cbs_.get_font_family()
                                                      : render::FontFamily::Serif;
        std::vector<std::string> families = fonts_.available_families();
        std::string cur_font = cbs_.get_font_name ? cbs_.get_font_name() : "";
        if (cur_font.empty()) cur_font = render::FontManager::family_name(fam);
        int cur_idx = 0;
        for (std::size_t i = 0; i < families.size(); ++i) {
            if (families[i] == cur_font) {
                cur_idx = static_cast<int>(i);
                break;
            }
        }
        c.draw_text(static_cast<float>(body.x + pad_x), static_cast<float>(y + label_px),
                    "Font Family", fonts_, render::FontFamily::Sans, render::FontStyle::Regular,
                    label_px, pal_.ink);
        y += label_px + scaled_px(scale, 14);
        draw_stepper_value(
            c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, ctrl_h},
            cur_font, scaled_px(scale, 28),
            [this, families, cur_idx]() {
                if (families.empty()) return;
                int next = (cur_idx - 1 + static_cast<int>(families.size())) %
                           static_cast<int>(families.size());
                if (cbs_.on_set_font_name) cbs_.on_set_font_name(families[static_cast<std::size_t>(next)]);
            },
            [this, families, cur_idx]() {
                if (families.empty()) return;
                int next = (cur_idx + 1) % static_cast<int>(families.size());
                if (cbs_.on_set_font_name) cbs_.on_set_font_name(families[static_cast<std::size_t>(next)]);
            },
            "disp_font_fam");
        y += ctrl_h + gap;

        // Font Size stepper + live preview
        float pt = cbs_.get_font_size_pt ? cbs_.get_font_size_pt() : 14.0f;
        c.draw_text(static_cast<float>(body.x + pad_x), static_cast<float>(y + label_px),
                    "Font Size", fonts_, render::FontFamily::Sans, render::FontStyle::Regular,
                    label_px, pal_.ink);
        y += label_px + scaled_px(scale, 14);
        draw_stepper_value(
            c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, ctrl_h},
            std::to_string(static_cast<int>(std::lround(pt))) + " pt", scaled_px(scale, 28),
            [this, pt]() { if (cbs_.on_set_font_size) cbs_.on_set_font_size(pt - 2.0f); },
            [this, pt]() { if (cbs_.on_set_font_size) cbs_.on_set_font_size(pt + 2.0f); },
            "disp_font_size");
        y += ctrl_h + scaled_px(scale, 18);

        // Live preview box
        int avail_prev = (body.y + body.h - pag_h - scaled_px(scale, 18)) - y;
        if (avail_prev >= scaled_px(scale, 80)) {
            int ph = std::min(avail_prev, scaled_px(scale, 150));
            hal::Rect prev_box{body.x + pad_x, y, inner_w, ph};
            c.fill_rect(prev_box, pal_.surface);
            c.draw_rect(prev_box, pal_.border, 2);
            int preview_px = std::clamp(render::FontManager::pt_to_px(pt, display_.dpi()),
                                        scaled_px(scale, 22), ph - scaled_px(scale, 24));
            std::string preview_fam = fonts_.has_family(cur_font) ? cur_font : "";
            c.draw_text_centered(prev_box, "The quick brown fox jumps over the lazy dog.",
                                 fonts_, fam, render::FontStyle::Regular, preview_px, pal_.ink,
                                 preview_fam);
        }
    } else {
        // Page 2: Screen Mode, Orientation Lock, Screen Rotation
        c.draw_text(static_cast<float>(body.x + pad_x), static_cast<float>(y + label_px),
                    "Screen Mode", fonts_, render::FontFamily::Sans, render::FontStyle::Regular,
                    label_px, pal_.ink);
        y += label_px + scaled_px(scale, 14);
        draw_segmented_control(
            c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, ctrl_h},
            {"Light", "Dark"}, display_.dark_mode() ? 1 : 0, scaled_px(scale, 28),
            [this](int idx) { if (cbs_.on_set_dark_mode) cbs_.on_set_dark_mode(idx == 1); },
            "disp_mode");
        y += ctrl_h + gap;

        hal::OrientationLock olock = cbs_.get_orientation_lock
                                         ? cbs_.get_orientation_lock()
                                         : hal::OrientationLock::Unlocked;
        int lock_idx = 2;
        if (olock == hal::OrientationLock::Portrait) lock_idx = 0;
        else if (olock == hal::OrientationLock::Landscape) lock_idx = 1;
        c.draw_text(static_cast<float>(body.x + pad_x), static_cast<float>(y + label_px),
                    "Orientation Lock", fonts_, render::FontFamily::Sans,
                    render::FontStyle::Regular, label_px, pal_.ink);
        y += label_px + scaled_px(scale, 14);
        draw_segmented_control(
            c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, ctrl_h},
            {"Portrait", "Landscape", "Unlocked"}, lock_idx, scaled_px(scale, 25),
            [this](int idx) {
                if (!cbs_.on_set_orientation_lock) return;
                hal::OrientationLock nl = hal::OrientationLock::Unlocked;
                if (idx == 0) nl = hal::OrientationLock::Portrait;
                else if (idx == 1) nl = hal::OrientationLock::Landscape;
                cbs_.on_set_orientation_lock(nl);
            },
            "disp_orient");
        y += ctrl_h + gap;

        bool auto_rot = cbs_.get_auto_rotation ? cbs_.get_auto_rotation() : false;
        int rot_deg = cbs_.get_rotation_deg ? cbs_.get_rotation_deg() : 0;
        int rot_idx = 4;
        if (!auto_rot) {
            if (rot_deg == 0) rot_idx = 0;
            else if (rot_deg == 90) rot_idx = 1;
            else if (rot_deg == 180) rot_idx = 2;
            else if (rot_deg == 270) rot_idx = 3;
        }
        c.draw_text(static_cast<float>(body.x + pad_x), static_cast<float>(y + label_px),
                    "Screen Rotation", fonts_, render::FontFamily::Sans,
                    render::FontStyle::Regular, label_px, pal_.ink);
        y += label_px + scaled_px(scale, 14);
        draw_segmented_control(
            c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, ctrl_h},
            {"0 deg", "90 deg", "180 deg", "270 deg", "Auto"}, rot_idx, scaled_px(scale, 22),
            [this](int idx) {
                if (!cbs_.on_set_rotation) return;
                if (idx == 4) cbs_.on_set_rotation(0, true);
                else cbs_.on_set_rotation(idx * 90, false);
            },
            "disp_rot");
        y += ctrl_h + gap;

        // Quick full E Ink refresh button
        draw_button(c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, ctrl_h},
                    "Force Full E Ink Refresh", ButtonStyle::Outline, scaled_px(scale, 26),
                    [this]() { if (cbs_.on_full_refresh) cbs_.on_full_refresh(); },
                    "disp_refresh");
    }

    draw_pagination_bar(c, fonts_, pal_, hits_, {body.x, body.y + body.h - pag_h, body.w, pag_h},
                        page, total_pages, scaled_px(scale, 25),
                        [this, page]() { set_current_page(page - 1); },
                        [this, page]() { set_current_page(page + 1); }, "disp_page");
}

void SettingsView::render_connectivity_tab(render::Canvas& c, const hal::Rect& body, float scale) {
    const int pag_h = scaled_px(scale, 94);
    const int pad_x = scaled_px(scale, 36);
    const int inner_w = body.w - pad_x * 2;
    const int card_h = scaled_px(scale, 128);
    const int card_gap = scaled_px(scale, 18);
    const int avail_h = body.h - pag_h - scaled_px(scale, 40);
    const int per_page = std::max(1, avail_h / (card_h + card_gap));

    struct Item {
        MenuCardSpec spec;
        SettingsRoute route;
        std::string label;
    };

    bool wifi_on = (power_wifi_.wifi_state() != hal::WifiState::Off);
    bool bt_on = bluetooth_.is_powered();
    bool ssh_on = ssh_service_.is_running();

    std::vector<Item> items;
    items.push_back({
        {"Wi-Fi Settings",
         wifi_on ? ("IP: " + (power_wifi_.ip_address().empty() ? "Acquiring..." : power_wifi_.ip_address()))
                 : ("Off  |  Idle timer: " + timeout_label(state_.wifi_idle_timeout_sec)),
         wifi_on ? "Connected" : "Off",
         wifi_on ? pal_.success : pal_.muted,
         true, false, false, IconKind::Wifi, true, "conn_wifi"},
        SettingsRoute::Wifi, "Wi-Fi"
    });
    items.push_back({
        {"Bluetooth Settings",
         "Page-turners, audio & 8BitDo Micro mapping",
         bt_on ? "On" : "Off",
         bt_on ? pal_.accent : pal_.muted,
         true, false, false, IconKind::Bluetooth, true, "conn_bt"},
        SettingsRoute::Bluetooth, "Bluetooth"
    });
    bool signed_in = !state_.books_api_user_id.empty() && !state_.books_api_user_key.empty();
    std::string active_host = net::BooksApiClient::extract_host(state_.books_api_base_url);
    if (active_host.empty()) active_host = state_.books_api_base_url;
    items.push_back({
        {"Books API",
         active_host.empty() ? "Configure server domain & account" : ("Server: " + active_host),
         signed_in ? "Signed In" : "Not Signed In",
         signed_in ? pal_.success : pal_.warning,
         true, false, false, IconKind::Book, true, "conn_books_api"},
        SettingsRoute::BooksApi, "Books API"
    });
    items.push_back({
        {"SSH Daemon",
         ssh_on ? ("ssh root@" + ssh_service_.local_ip() + " -p " + std::to_string(ssh_service_.port()))
                : "Remote agent logs, deploy & restart",
         ssh_on ? "Running" : "Off",
         ssh_on ? pal_.success : pal_.muted,
         true, false, false, IconKind::Terminal, true, "conn_ssh"},
        SettingsRoute::SshDaemon, "SSH Daemon"
    });
    items.push_back({
        {"Network Advanced",
         "Hostname, Static IP, DNS & HTTP Proxy",
         state_.net_static_ip_enabled ? "Static" : "DHCP",
         pal_.info,
         true, false, false, IconKind::Sliders, true, "conn_net"},
        SettingsRoute::NetworkAdvanced, "Network Advanced"
    });

    int total_pages = std::max(1, (static_cast<int>(items.size()) + per_page - 1) / per_page);
    int page = std::clamp(current_page(), 0, total_pages - 1);
    set_current_page(page);

    int start = page * per_page;
    int end = std::min(static_cast<int>(items.size()), start + per_page);
    int y = body.y + scaled_px(scale, 24);

    for (int i = start; i < end; ++i) {
        const auto& it = items[static_cast<std::size_t>(i)];
        draw_menu_card(c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, card_h},
                       it.spec, scale, [this, it]() {
                           push_route(it.route, it.label);
                       });
        y += card_h + card_gap;
    }

    draw_pagination_bar(c, fonts_, pal_, hits_, {body.x, body.y + body.h - pag_h, body.w, pag_h},
                        page, total_pages, scaled_px(scale, 25),
                        [this, page]() { set_current_page(page - 1); },
                        [this, page]() { set_current_page(page + 1); }, "conn_page");
}

void SettingsView::render_wifi_submenu(render::Canvas& c, const hal::Rect& body, float scale) {
    const int pag_h = scaled_px(scale, 94);
    const int pad_x = scaled_px(scale, 36);
    const int inner_w = body.w - pad_x * 2;
    int y = body.y + scaled_px(scale, 20);
    int ctrl_h = scaled_px(scale, 68);
    int gap = scaled_px(scale, 14);
    bool wifi_on = (power_wifi_.wifi_state() != hal::WifiState::Off);

    // Top row: Power toggle + Scan button
    int half_w = (inner_w - gap) / 2;
    draw_toggle_pill(c, fonts_, pal_, hits_, {body.x + pad_x, y, half_w, ctrl_h},
                     wifi_on ? "Wi-Fi: ON" : "Wi-Fi: OFF", wifi_on, scaled_px(scale, 24),
                     [this, wifi_on]() {
                         if (cbs_.on_busy_begin) {
                             cbs_.on_busy_begin(wifi_on ? "Disabling Wi-Fi..." : "Enabling Wi-Fi...");
                         }
                         if (cbs_.on_toggle_wifi_quick) cbs_.on_toggle_wifi_quick();
                         refresh_wifi_list();
                         if (cbs_.on_busy_end) cbs_.on_busy_end();
                     }, "wifi_power");
    draw_button(c, fonts_, pal_, hits_, {body.x + pad_x + half_w + gap, y, half_w, ctrl_h},
                "Scan Networks", wifi_on ? ButtonStyle::Outline : ButtonStyle::Disabled,
                scaled_px(scale, 24), [this]() {
                    if (cbs_.on_busy_begin) cbs_.on_busy_begin("Scanning Wi-Fi...");
                    refresh_wifi_list();
                    if (cbs_.on_busy_end) cbs_.on_busy_end();
                    toast("Wi-Fi scanned");
                }, "wifi_scan");
    y += ctrl_h + gap;

    // Status strip
    std::string ip = power_wifi_.ip_address();
    std::string cur_ssid = power_wifi_.connected_ssid();
    std::string status = wifi_on
                             ? ("Connected: " + (cur_ssid.empty() ? "Ready" : cur_ssid) +
                                "   |   IP: " + (ip.empty() ? "DHCP..." : ip))
                             : "Wi-Fi is powered off to conserve battery.";
    c.fill_rect({body.x + pad_x, y, inner_w, scaled_px(scale, 48)}, pal_.surface);
    c.draw_rect({body.x + pad_x, y, inner_w, scaled_px(scale, 48)}, pal_.border_light, 2);
    c.draw_text_elided(static_cast<float>(body.x + pad_x + 16),
                       static_cast<float>(y + scaled_px(scale, 33)),
                       static_cast<float>(inner_w - 32), status, fonts_,
                       render::FontFamily::Mono, render::FontStyle::Regular,
                       scaled_px(scale, 22), pal_.ink);
    y += scaled_px(scale, 48) + gap;

    // Auto-disconnect battery saver timer stepper
    int t_idx = timeout_step_index();
    draw_stepper_value(c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, scaled_px(scale, 62)},
                       "Idle off: " + timeout_label(state_.wifi_idle_timeout_sec),
                       scaled_px(scale, 23),
                       [this, t_idx]() { set_timeout_from_step(t_idx - 1); },
                       [this, t_idx]() { set_timeout_from_step(t_idx + 1); }, "wifi_timer");
    y += scaled_px(scale, 62) + gap;

    // Merge saved + scanned SSIDs
    struct NetRow {
        std::string ssid;
        std::string subtitle;
        std::string badge;
        uint32_t badge_color;
        bool saved = false;
        bool secured = true;
    };
    std::vector<NetRow> rows;
    auto saved_list = db_.list_saved_wifi();
    for (const auto& s : saved_list) {
        bool connected = (wifi_on && cur_ssid == s.ssid);
        rows.push_back({s.ssid, connected ? "Active connection" : "Remembered network",
                        connected ? "Connected" : "Saved",
                        connected ? pal_.success : pal_.accent, true, !s.psk.empty()});
    }
    for (const auto& n : scanned_wifi_) {
        bool dup = false;
        for (const auto& r : rows) {
            if (r.ssid == n.ssid) { dup = true; break; }
        }
        if (!dup) {
            rows.push_back({n.ssid,
                            (n.secured ? "Secured  " : "Open  ") + signal_bars(n.signal_dbm),
                            n.secured ? "WPA" : "Open",
                            n.secured ? pal_.muted : pal_.info, false, n.secured});
        }
    }

    int card_h = scaled_px(scale, 100);
    int avail_h = (body.y + body.h - pag_h - scaled_px(scale, 14)) - y;
    int per_page = std::max(1, avail_h / (card_h + gap));
    int total_pages = std::max(1, (static_cast<int>(rows.size()) + per_page - 1) / per_page);
    int page = std::clamp(current_page(), 0, total_pages - 1);
    set_current_page(page);

    if (rows.empty()) {
        c.draw_text(static_cast<float>(body.x + pad_x), static_cast<float>(y + 44),
                    "Turn on Wi-Fi and tap Scan Networks.",
                    fonts_, render::FontFamily::Sans, render::FontStyle::Regular,
                    scaled_px(scale, 26), pal_.muted);
    } else {
        int start = page * per_page;
        int end = std::min(static_cast<int>(rows.size()), start + per_page);
        for (int i = start; i < end; ++i) {
            const auto& r = rows[static_cast<std::size_t>(i)];
            int forget_w = r.saved ? scaled_px(scale, 128) : 0;
            int main_w = r.saved ? (inner_w - forget_w - gap) : inner_w;
            MenuCardSpec spec;
            spec.title = r.ssid;
            spec.subtitle = r.subtitle;
            spec.badge_text = r.badge;
            spec.badge_color = r.badge_color;
            spec.show_chevron = false;
            spec.tag = "wifi_net_" + std::to_string(i);
            draw_menu_card(c, fonts_, pal_, hits_, {body.x + pad_x, y, main_w, card_h}, spec, scale,
                           [this, r, wifi_on]() {
                               if (!wifi_on) {
                                   toast("Turn on Wi-Fi first");
                                   return;
                               }
                               std::string psk;
                               if (db_.get_wifi_psk(r.ssid, psk)) {
                                   if (cbs_.on_busy_begin) cbs_.on_busy_begin("Connecting to Wi-Fi...");
                                   bool ok = power_wifi_.connect(r.ssid, psk);
                                   if (cbs_.on_busy_end) cbs_.on_busy_end();
                                   if (ok) {
                                       db_.save_wifi_network(r.ssid, psk);
                                       toast("Connected: " + r.ssid);
                                   }
                                   return;
                               }
                               if (!r.secured) {
                                   if (cbs_.on_busy_begin) cbs_.on_busy_begin("Connecting to Wi-Fi...");
                                   bool ok = power_wifi_.connect(r.ssid, "");
                                   if (cbs_.on_busy_end) cbs_.on_busy_end();
                                   if (ok) {
                                       db_.save_wifi_network(r.ssid, "");
                                       toast("Connected: " + r.ssid);
                                   }
                                   return;
                               }
                               keyboard_.show("Password for " + r.ssid, "", true,
                                              [this, ssid = r.ssid](const std::string& pass) {
                                                  if (cbs_.on_busy_begin) {
                                                      cbs_.on_busy_begin("Connecting to Wi-Fi...");
                                                  }
                                                  bool ok = power_wifi_.connect(ssid, pass);
                                                  if (cbs_.on_busy_end) cbs_.on_busy_end();
                                                  if (ok) {
                                                      db_.save_wifi_network(ssid, pass);
                                                      toast("Connected: " + ssid);
                                                  } else {
                                                      toast("Connection failed");
                                                  }
                                              });
                           });
            if (r.saved) {
                draw_button(c, fonts_, pal_, hits_,
                            {body.x + pad_x + main_w + gap, y, forget_w, card_h},
                            "Forget", ButtonStyle::Danger, scaled_px(scale, 22),
                            [this, ssid = r.ssid]() {
                                db_.forget_wifi_network(ssid);
                                toast("Forgot " + ssid);
                            }, "wifi_forget_" + std::to_string(i));
            }
            y += card_h + gap;
        }
    }

    draw_pagination_bar(c, fonts_, pal_, hits_, {body.x, body.y + body.h - pag_h, body.w, pag_h},
                        page, total_pages, scaled_px(scale, 25),
                        [this, page]() { set_current_page(page - 1); },
                        [this, page]() { set_current_page(page + 1); }, "wifi_page");
}

void SettingsView::render_bluetooth_submenu(render::Canvas& c, const hal::Rect& body, float scale) {
    const int pag_h = scaled_px(scale, 94);
    const int pad_x = scaled_px(scale, 36);
    const int inner_w = body.w - pad_x * 2;
    int y = body.y + scaled_px(scale, 20);
    int ctrl_h = scaled_px(scale, 68);
    int gap = scaled_px(scale, 14);
    bool bt_on = bluetooth_.is_powered();

    // Row 1: Power + Scan
    int half_w = (inner_w - gap) / 2;
    draw_toggle_pill(c, fonts_, pal_, hits_, {body.x + pad_x, y, half_w, ctrl_h},
                     bt_on ? "Bluetooth: ON" : "Bluetooth: OFF", bt_on, scaled_px(scale, 24),
                     [this, bt_on]() {
                         if (cbs_.on_busy_begin) {
                             cbs_.on_busy_begin(bt_on ? "Disabling Bluetooth..." : "Enabling Bluetooth...");
                         }
                         if (cbs_.on_toggle_bt_quick) cbs_.on_toggle_bt_quick();
                         refresh_bt_list();
                         if (cbs_.on_busy_end) cbs_.on_busy_end();
                     }, "bt_power");
    draw_button(c, fonts_, pal_, hits_, {body.x + pad_x + half_w + gap, y, half_w, ctrl_h},
                "Scan Devices", bt_on ? ButtonStyle::Outline : ButtonStyle::Disabled,
                scaled_px(scale, 24), [this]() {
                    if (cbs_.on_busy_begin) cbs_.on_busy_begin("Scanning Bluetooth (6s)...");
                    refresh_bt_list(true);
                    if (cbs_.on_busy_end) cbs_.on_busy_end();
                    toast("Bluetooth scanned");
                }, "bt_scan");
    y += ctrl_h + gap;

    // Row 2: Test Mode toggle + 8BitDo Micro Configurator trigger
    draw_toggle_pill(c, fonts_, pal_, hits_, {body.x + pad_x, y, half_w, ctrl_h},
                     bt_test_mode_ ? "Test Mode: ON" : "Test Mode: OFF", bt_test_mode_,
                     scaled_px(scale, 24), [this]() {
                         bt_test_mode_ = !bt_test_mode_;
                         if (bt_test_mode_) {
                             last_bt_label_ = "Press any button on your 8BitDo Micro...";
                         }
                     }, "bt_test_mode");
    draw_button(c, fonts_, pal_, hits_, {body.x + pad_x + half_w + gap, y, half_w, ctrl_h},
                "8BitDo Micro Map", ButtonStyle::Accent, scaled_px(scale, 24),
                [this]() {
                    push_route(SettingsRoute::BluetoothController, "8BitDo Micro");
                }, "bt_8bitdo_open");
    y += ctrl_h + gap;

    // Live Test Mode banner when enabled
    if (bt_test_mode_) {
        int bh = scaled_px(scale, 62);
        hal::Rect banner{body.x + pad_x, y, inner_w, bh};
        c.fill_rect(banner, pal_.info);
        c.draw_rect(banner, pal_.ink, 2);
        c.draw_text_elided(static_cast<float>(banner.x + 18),
                           static_cast<float>(banner.y + bh * 64 / 100),
                           static_cast<float>(banner.w - 36), last_bt_label_,
                           fonts_, render::FontFamily::Mono, render::FontStyle::Regular,
                           scaled_px(scale, 22), pal_.paper);
        y += bh + gap;
    }

    // Paginated device list
    int card_h = scaled_px(scale, 108);
    int avail_h = (body.y + body.h - pag_h - scaled_px(scale, 14)) - y;
    int per_page = std::max(1, avail_h / (card_h + gap));
    int total_pages = std::max(1, (static_cast<int>(bt_devices_.size()) + per_page - 1) / per_page);
    int page = std::clamp(current_page(), 0, total_pages - 1);
    set_current_page(page);

    if (bt_devices_.empty()) {
        c.draw_text(static_cast<float>(body.x + pad_x), static_cast<float>(y + 44),
                    bt_on ? "No devices found. Tap Scan Devices."
                          : "Turn on Bluetooth and tap Scan Devices.",
                    fonts_, render::FontFamily::Sans, render::FontStyle::Regular,
                    scaled_px(scale, 26), pal_.muted);
    }

    int start = page * per_page;
    int end = std::min(static_cast<int>(bt_devices_.size()), start + per_page);
    int forget_w = scaled_px(scale, 150);
    for (int i = start; i < end; ++i) {
        const auto& d = bt_devices_[static_cast<std::size_t>(i)];
        bool can_forget = (d.paired || d.connected);
        int row_w = can_forget ? (inner_w - forget_w - gap) : inner_w;
        MenuCardSpec spec;
        spec.title = d.name;
        spec.subtitle = d.mac + (d.is_8bitdo ? "  (Page-turner / Gamepad)" : "");
        spec.badge_text = d.connected ? "Connected" : (d.paired ? "Paired" : "Tap to Pair");
        spec.badge_color = d.connected ? pal_.success : (d.paired ? pal_.accent : pal_.muted);
        spec.show_chevron = false;
        spec.tag = "bt_dev_" + std::to_string(i);
        draw_menu_card(c, fonts_, pal_, hits_, {body.x + pad_x, y, row_w, card_h}, spec, scale,
                       [this, d, bt_on]() {
                           if (!bt_on) {
                               toast("Turn on Bluetooth first");
                               return;
                           }
                           if (d.connected) {
                               if (cbs_.on_busy_begin) cbs_.on_busy_begin("Disconnecting...");
                               bluetooth_.disconnect(d.mac);
                               refresh_bt_list();
                               if (cbs_.on_busy_end) cbs_.on_busy_end();
                               toast("Disconnected " + d.name);
                           } else {
                               if (cbs_.on_busy_begin) cbs_.on_busy_begin("Pairing device...");
                               bool ok = bluetooth_.pair_and_connect(d.mac);
                               if (ok && cbs_.on_bt_device_connected) cbs_.on_bt_device_connected();
                               refresh_bt_list();
                               if (cbs_.on_busy_end) cbs_.on_busy_end();
                               toast(ok ? ("Connected " + d.name) : "Connect failed");
                           }
                       });
        if (can_forget) {
            draw_button(c, fonts_, pal_, hits_,
                        {body.x + pad_x + row_w + gap, y, forget_w, card_h},
                        "Forget", ButtonStyle::Danger, scaled_px(scale, 23),
                        [this, d, bt_on]() {
                            if (!bt_on) {
                                toast("Turn on Bluetooth first");
                                return;
                            }
                            if (cbs_.on_busy_begin) cbs_.on_busy_begin("Forgetting device...");
                            bool ok = bluetooth_.remove_device(d.mac);
                            bt_devices_ = bluetooth_.known_devices();
                            if (cbs_.on_busy_end) cbs_.on_busy_end();
                            toast(ok ? ("Forgot " + d.name) : "Forget failed");
                        },
                        "bt_forget_" + std::to_string(i));
        }
        y += card_h + gap;
    }

    draw_pagination_bar(c, fonts_, pal_, hits_, {body.x, body.y + body.h - pag_h, body.w, pag_h},
                        page, total_pages, scaled_px(scale, 25),
                        [this, page]() { set_current_page(page - 1); },
                        [this, page]() { set_current_page(page + 1); }, "bt_page");
}

void SettingsView::render_8bitdo_submenu(render::Canvas& c, const hal::Rect& body, float scale) {
    const int pag_h = scaled_px(scale, 94);
    const int pad_x = scaled_px(scale, 36);
    const int inner_w = body.w - pad_x * 2;
    int y = body.y + scaled_px(scale, 18);

    // Inline test mode banner toggle
    int hdr_h = scaled_px(scale, 56);
    int test_w = scaled_px(scale, 220);
    c.draw_text(static_cast<float>(body.x + pad_x), static_cast<float>(y + scaled_px(scale, 36)),
                "Tap any button to assign:", fonts_, render::FontFamily::Sans,
                render::FontStyle::Regular, scaled_px(scale, 26), pal_.ink);
    draw_toggle_pill(c, fonts_, pal_, hits_,
                     {body.x + body.w - pad_x - test_w, y, test_w, hdr_h},
                     bt_test_mode_ ? "Test: ON" : "Test: OFF", bt_test_mode_,
                     scaled_px(scale, 22), [this]() { bt_test_mode_ = !bt_test_mode_; },
                     "bt8_test_mode");
    y += hdr_h + scaled_px(scale, 18);

    // Crisp vector diagram of the 8BitDo Micro controller
    int diag_w = std::min(inner_w, scaled_px(scale, 960));
    int diag_h = std::min(scaled_px(scale, 430), body.h * 42 / 100);
    int diag_x = body.x + (body.w - diag_w) / 2;
    int sh_h = scaled_px(scale, 48);
    int sh_gap = scaled_px(scale, 14);
    int body_y = y + sh_h + scaled_px(scale, 10);
    int body_h = diag_h - sh_h - scaled_px(scale, 10);

    auto draw_ctrl_btn = [&](hal::Bt8BitDoButton btn, const hal::Rect& r, const char* lbl,
                             bool circle = false) {
        bool sel = (selected_bt_btn_ == btn);
        bool live = (bt_test_mode_ && last_bt_btn_ == btn);
        uint32_t bg = live ? pal_.info : (sel ? pal_.ink : pal_.paper);
        uint32_t fg = (live || sel) ? pal_.paper : pal_.ink;
        if (circle) {
            int cx = r.x + r.w / 2;
            int cy = r.y + r.h / 2;
            int rad = std::min(r.w, r.h) / 2;
            c.fill_circle(cx, cy, rad, bg);
            c.draw_circle(cx, cy, rad, pal_.ink, 2);
        } else {
            c.fill_rounded_rect(r, 8, bg);
            c.draw_rounded_rect(r, 8, pal_.ink, 2);
        }
        c.draw_text_centered(r, lbl, fonts_, render::FontFamily::Sans,
                             render::FontStyle::Regular, scaled_px(scale, 20), fg);
        hits_.add(r, [this, btn]() {
            selected_bt_btn_ = btn;
            auto current = state_.bt8bitdo_map[static_cast<std::size_t>(btn)];
            const auto& acts = selectable_actions();
            for (std::size_t i = 0; i < acts.size(); ++i) {
                if (acts[i] == current) {
                    bt_action_page_ = static_cast<int>(i) / 4;
                    break;
                }
            }
        }, std::string("bt8_btn_") + hal::bt8bitdo_button_id(btn));
    };

    // Top shoulder buttons: L2, L, R, R2
    int sh_w = (diag_w - sh_gap * 5) / 5;
    draw_ctrl_btn(hal::Bt8BitDoButton::L2, {diag_x + sh_gap, y, sh_w, sh_h}, "L2");
    draw_ctrl_btn(hal::Bt8BitDoButton::L, {diag_x + sh_w + sh_gap * 2, y, sh_w, sh_h}, "L");
    draw_ctrl_btn(hal::Bt8BitDoButton::R, {diag_x + diag_w - sh_w * 2 - sh_gap * 2, y, sh_w, sh_h}, "R");
    draw_ctrl_btn(hal::Bt8BitDoButton::R2, {diag_x + diag_w - sh_w - sh_gap, y, sh_w, sh_h}, "R2");

    // Controller pill shell
    hal::Rect shell{diag_x, body_y, diag_w, body_h};
    c.fill_rounded_rect(shell, std::min(body_h / 2, scaled_px(scale, 130)), pal_.surface);
    c.draw_rounded_rect(shell, std::min(body_h / 2, scaled_px(scale, 130)), pal_.ink, 3);

    // Left: D-Pad cross
    int d_cx = shell.x + shell.w * 21 / 100;
    int d_cy = shell.y + shell.h / 2;
    int d_sz = std::max(28, std::min(shell.w / 11, shell.h / 4)) & ~1;
    int d_gap = 2;
    draw_ctrl_btn(hal::Bt8BitDoButton::Up, {d_cx - d_sz / 2, d_cy - d_sz * 3 / 2 - d_gap, d_sz, d_sz}, "U");
    draw_ctrl_btn(hal::Bt8BitDoButton::Down, {d_cx - d_sz / 2, d_cy + d_sz / 2 + d_gap, d_sz, d_sz}, "D");
    draw_ctrl_btn(hal::Bt8BitDoButton::Left, {d_cx - d_sz * 3 / 2 - d_gap, d_cy - d_sz / 2, d_sz, d_sz}, "L");
    draw_ctrl_btn(hal::Bt8BitDoButton::Right, {d_cx + d_sz / 2 + d_gap, d_cy - d_sz / 2, d_sz, d_sz}, "R");

    // Center: -, +, Star, Home
    int c_cx = shell.x + shell.w / 2;
    int m_w = std::max(44, shell.w / 11);
    int m_h = std::max(28, shell.h / 7);
    draw_ctrl_btn(hal::Bt8BitDoButton::Minus, {c_cx - m_w - 8, shell.y + shell.h * 30 / 100, m_w, m_h}, "-");
    draw_ctrl_btn(hal::Bt8BitDoButton::Plus, {c_cx + 8, shell.y + shell.h * 30 / 100, m_w, m_h}, "+");
    draw_ctrl_btn(hal::Bt8BitDoButton::Star, {c_cx - m_w - 8, shell.y + shell.h * 58 / 100, m_w, m_h}, "*");
    draw_ctrl_btn(hal::Bt8BitDoButton::Home, {c_cx + 8, shell.y + shell.h * 58 / 100, m_w, m_h}, "H");

    // Right: X/Y/A/B diamond
    int f_cx = shell.x + shell.w * 79 / 100;
    int f_cy = shell.y + shell.h / 2;
    int f_sz = std::max(30, std::min(shell.w / 11, shell.h / 4)) & ~1;
    int f_gap = 2;
    draw_ctrl_btn(hal::Bt8BitDoButton::X, {f_cx - f_sz / 2, f_cy - f_sz * 3 / 2 - f_gap, f_sz, f_sz}, "X", true);
    draw_ctrl_btn(hal::Bt8BitDoButton::B, {f_cx - f_sz / 2, f_cy + f_sz / 2 + f_gap, f_sz, f_sz}, "B", true);
    draw_ctrl_btn(hal::Bt8BitDoButton::Y, {f_cx - f_sz * 3 / 2 - f_gap, f_cy - f_sz / 2, f_sz, f_sz}, "Y", true);
    draw_ctrl_btn(hal::Bt8BitDoButton::A, {f_cx + f_sz / 2 + f_gap, f_cy - f_sz / 2, f_sz, f_sz}, "A", true);

    y = body_y + body_h + scaled_px(scale, 24);

    // Selected button assignment panel (paginated action buttons, 2x2 grid per page)
    auto cur_action = state_.bt8bitdo_map[static_cast<std::size_t>(selected_bt_btn_)];
    std::string assign_hdr = std::string("Selected: ") + hal::bt8bitdo_button_name(selected_bt_btn_) +
                             "  ->  " + hal::corner_action_label(cur_action);
    c.draw_text(static_cast<float>(body.x + pad_x), static_cast<float>(y + scaled_px(scale, 26)),
                assign_hdr, fonts_, render::FontFamily::Sans, render::FontStyle::Regular,
                scaled_px(scale, 26), pal_.accent);
    y += scaled_px(scale, 44);

    const auto& acts = selectable_actions();
    const int per_page = 4;
    const int total_pages = std::max(1, (static_cast<int>(acts.size()) + per_page - 1) / per_page);
    bt_action_page_ = std::clamp(bt_action_page_, 0, total_pages - 1);

    int cell_gap = scaled_px(scale, 14);
    int cell_w = (inner_w - cell_gap) / 2;
    int cell_h = std::max(scaled_px(scale, 64),
                          ((body.y + body.h - pag_h - scaled_px(scale, 18)) - y - cell_gap) / 2);
    cell_h = std::min(cell_h, scaled_px(scale, 84));

    int start = bt_action_page_ * per_page;
    for (int i = 0; i < per_page && (start + i) < static_cast<int>(acts.size()); ++i) {
        auto act = acts[static_cast<std::size_t>(start + i)];
        int col = i % 2;
        int row = i / 2;
        hal::Rect cr{body.x + pad_x + col * (cell_w + cell_gap),
                     y + row * (cell_h + cell_gap), cell_w, cell_h};
        bool active = (act == cur_action);
        draw_button(c, fonts_, pal_, hits_, cr, hal::corner_action_label(act),
                    active ? ButtonStyle::Solid : ButtonStyle::Outline,
                    scaled_px(scale, 23), [this, act]() {
                        state_.bt8bitdo_map[static_cast<std::size_t>(selected_bt_btn_)] = act;
                        notify_changed();
                        toast(std::string(hal::bt8bitdo_button_name(selected_bt_btn_)) + " = " +
                              hal::corner_action_label(act));
                    }, "bt8_act_" + std::to_string(start + i));
    }

    draw_pagination_bar(c, fonts_, pal_, hits_, {body.x, body.y + body.h - pag_h, body.w, pag_h},
                        bt_action_page_, total_pages, scaled_px(scale, 25),
                        [this]() { if (bt_action_page_ > 0) --bt_action_page_; },
                        [this, total_pages]() {
                            if (bt_action_page_ + 1 < total_pages) ++bt_action_page_;
                        }, "bt8_page");
}

void SettingsView::render_books_api_submenu(render::Canvas& c, const hal::Rect& body, float scale) {
    const int pag_h = scaled_px(scale, 94);
    const int pad_x = scaled_px(scale, 36);
    const int inner_w = body.w - pad_x * 2;
    const int card_h = scaled_px(scale, 108);
    const int ctrl_h = scaled_px(scale, 72);
    const int gap = scaled_px(scale, 14);
    const int total_pages = 2;
    int page = std::clamp(current_page(), 0, total_pages - 1);
    set_current_page(page);

    bool signed_in = !state_.books_api_user_id.empty() && !state_.books_api_user_key.empty();
    int y = body.y + scaled_px(scale, 20);

    if (page == 0) {
        std::string dom_sub = state_.books_api_base_url.empty()
                                  ? "Tap to select or add a domain"
                                  : state_.books_api_base_url;
        draw_menu_card(c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, card_h},
                       {"API Domain", dom_sub, "Manage", pal_.accent, true, false, false,
                        IconKind::Globe, true, "bapi_domain"}, scale,
                       [this]() {
                           push_route(SettingsRoute::BooksApiDomains, "API Domains");
                       });
        y += card_h + gap;

        draw_menu_card(c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, card_h},
                       {"Account Email",
                        state_.books_api_email.empty() ? "Tap to enter email" : state_.books_api_email,
                        state_.books_api_email.empty() ? "Not Set" : "Edit",
                        state_.books_api_email.empty() ? pal_.warning : pal_.accent,
                        false, false, false, IconKind::Connectivity, false, "bapi_email"}, scale,
                       [this]() {
                           keyboard_.show("Books API Email", state_.books_api_email, false,
                                          [this](const std::string& v) {
                                              state_.books_api_email = v;
                                              notify_changed();
                                          });
                       });
        y += card_h + gap;

        bool has_pw = !state_.books_api_password.empty();
        draw_menu_card(c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, card_h},
                       {"Password",
                        has_pw ? "Stored locally on device" : "Tap to enter password",
                        has_pw ? "Configured" : "Not Set",
                        has_pw ? pal_.success : pal_.warning,
                        false, false, false, IconKind::Lock, false, "bapi_password"}, scale,
                       [this]() {
                           keyboard_.show("Books API Password", state_.books_api_password, true,
                                          [this](const std::string& v) {
                                              state_.books_api_password = v;
                                              notify_changed();
                                          });
                       });
        y += card_h + gap;

        int third_w = (inner_w - gap * 2) / 3;
        draw_button(c, fonts_, pal_, hits_, {body.x + pad_x, y, third_w, ctrl_h},
                    signed_in ? "Sign Out" : "Sign In",
                    signed_in ? ButtonStyle::Outline : ButtonStyle::Accent,
                    scaled_px(scale, 23),
                    [this, signed_in]() {
                        if (signed_in) {
                            if (cbs_.on_books_api_logout) {
                                cbs_.on_books_api_logout();
                            } else {
                                state_.books_api_user_id.clear();
                                state_.books_api_user_key.clear();
                                state_.books_api_status_text = "Signed out";
                                notify_changed();
                            }
                        } else {
                            if (cbs_.on_books_api_login) cbs_.on_books_api_login();
                            else toast("Sign-in handler unavailable");
                        }
                    }, "bapi_auth");
        draw_button(c, fonts_, pal_, hits_, {body.x + pad_x + third_w + gap, y, third_w, ctrl_h},
                    "Test", ButtonStyle::Outline, scaled_px(scale, 23),
                    [this]() {
                        if (cbs_.on_books_api_test_connection) cbs_.on_books_api_test_connection();
                        else toast("Test unavailable");
                    }, "bapi_test");
        draw_button(c, fonts_, pal_, hits_,
                    {body.x + pad_x + (third_w + gap) * 2, y, inner_w - (third_w + gap) * 2, ctrl_h},
                    "Browse", ButtonStyle::Solid, scaled_px(scale, 23),
                    [this]() {
                        if (cbs_.on_open_online_books) cbs_.on_open_online_books();
                    }, "bapi_browse");
    } else {
        int banner_h = scaled_px(scale, 108);
        std::string status_title = signed_in
                                       ? ("Signed in (ID: " + state_.books_api_user_id + ")")
                                       : "Not signed in";
        std::string status_sub = state_.books_api_status_text;
        if (!state_.books_api_quota_text.empty()) {
            status_sub += "  |  " + state_.books_api_quota_text;
        }
        draw_status_banner(c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, banner_h},
                           signed_in ? pal_.success : pal_.warning,
                           status_title, status_sub, scale,
                           "Check", [this]() {
                               if (cbs_.on_books_api_test_connection) cbs_.on_books_api_test_connection();
                           }, "bapi_check");
        y += banner_h + gap;

        draw_menu_card(c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, card_h},
                       {"Download Folder",
                        state_.books_api_download_dir.empty() ? "Library/Downloads" : state_.books_api_download_dir,
                        "Edit", pal_.accent, false, false, false,
                        IconKind::Download, true, "bapi_dl_dir"}, scale,
                       [this]() {
                           keyboard_.show("Download Folder Path", state_.books_api_download_dir, false,
                                          [this](const std::string& v) {
                                              state_.books_api_download_dir = v;
                                              notify_changed();
                                          });
                       });
        y += card_h + gap;

        int half_w = (inner_w - gap) / 2;
        draw_button(c, fonts_, pal_, hits_, {body.x + pad_x, y, half_w, ctrl_h},
                    "Online Library", ButtonStyle::Accent, scaled_px(scale, 24),
                    [this]() {
                        if (cbs_.on_open_online_books) cbs_.on_open_online_books();
                    }, "bapi_open_online");
        draw_button(c, fonts_, pal_, hits_, {body.x + pad_x + half_w + gap, y, inner_w - half_w - gap, ctrl_h},
                    "OPDS Catalogs", ButtonStyle::Outline, scaled_px(scale, 24),
                    [this]() {
                        if (cbs_.on_open_opds) cbs_.on_open_opds();
                    }, "bapi_opds");
    }

    draw_pagination_bar(c, fonts_, pal_, hits_, {body.x, body.y + body.h - pag_h, body.w, pag_h},
                        page, total_pages, scaled_px(scale, 25),
                        [this, page]() { set_current_page(page - 1); },
                        [this, page]() { set_current_page(page + 1); }, "bapi_page");
}

void SettingsView::render_books_api_domains_submenu(render::Canvas& c, const hal::Rect& body, float scale) {
    const int pag_h = scaled_px(scale, 94);
    const int pad_x = scaled_px(scale, 36);
    const int inner_w = body.w - pad_x * 2;
    const int ctrl_h = scaled_px(scale, 66);
    const int gap = scaled_px(scale, 12);
    const int card_h = scaled_px(scale, 102);

    int y = body.y + scaled_px(scale, 18);
    int half_w = (inner_w - gap) / 2;

    // Row 1: [+ Add Domain] [Auto-Discover]
    draw_button(c, fonts_, pal_, hits_, {body.x + pad_x, y, half_w, ctrl_h},
                "+ Add Domain", ButtonStyle::Accent, scaled_px(scale, 22),
                [this]() {
                    keyboard_.show("Add API Domain or URL", "", false,
                                   [this](const std::string& raw) {
                                       std::string norm = net::BooksApiClient::normalize_base_url(raw);
                                       if (norm.empty()) return;
                                       std::string store_dom = raw;
                                       while (!store_dom.empty() && store_dom.back() == '/') store_dom.pop_back();
                                       if (store_dom.find("://") != std::string::npos) {
                                           store_dom = norm;
                                       }
                                       db_.upsert_api_domain({store_dom, true, false, true, 0});
                                       state_.books_api_base_url = norm;
                                       notify_changed();
                                       toast("Added domain");
                                   });
                }, "bapi_dom_add");
    draw_button(c, fonts_, pal_, hits_, {body.x + pad_x + half_w + gap, y, inner_w - half_w - gap, ctrl_h},
                "Auto-Discover", ButtonStyle::Outline, scaled_px(scale, 22),
                [this]() {
                    if (cbs_.on_books_api_discover_domain) cbs_.on_books_api_discover_domain();
                    else toast("Discovery unavailable");
                }, "bapi_dom_discover");
    y += ctrl_h + gap;

    auto domains = db_.list_api_domains();
    std::string active_norm = net::BooksApiClient::normalize_base_url(state_.books_api_base_url);
    int64_t now_sec = static_cast<int64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());

    bool active_is_custom = false;
    std::string active_db_key;
    for (const auto& d : domains) {
        if (net::BooksApiClient::normalize_base_url(d.domain) == active_norm) {
            active_is_custom = d.is_custom;
            active_db_key = d.domain;
            break;
        }
    }

    // Row 2: [Remove Active] [Reset Defaults]
    draw_button(c, fonts_, pal_, hits_, {body.x + pad_x, y, half_w, ctrl_h},
                "Remove Custom",
                active_is_custom ? ButtonStyle::Danger : ButtonStyle::Disabled,
                scaled_px(scale, 22),
                active_is_custom
                    ? std::function<void()>([this, active_db_key]() {
                          db_.delete_api_domain(active_db_key);
                          auto rem = db_.list_api_domains();
                          state_.books_api_base_url = rem.empty()
                                                          ? ""
                                                          : net::BooksApiClient::normalize_base_url(rem.front().domain);
                          notify_changed();
                          toast("Removed custom domain");
                      })
                    : std::function<void()>(),
                "bapi_dom_remove");
    draw_button(c, fonts_, pal_, hits_, {body.x + pad_x + half_w + gap, y, inner_w - half_w - gap, ctrl_h},
                "Reset Defaults", ButtonStyle::Outline, scaled_px(scale, 22),
                [this]() {
                    db_.reset_api_domains_to_defaults();
                    auto defs = db_.list_api_domains();
                    if (!defs.empty()) {
                        state_.books_api_base_url = net::BooksApiClient::normalize_base_url(defs.front().domain);
                    }
                    set_current_page(0);
                    notify_changed();
                    toast("Reset to embedded domains");
                }, "bapi_dom_reset");
    y += ctrl_h + gap;

    int avail_h = (body.y + body.h - pag_h - scaled_px(scale, 12)) - y;
    int per_page = std::max(1, avail_h / (card_h + gap));
    int total_pages = std::max(1, (static_cast<int>(domains.size()) + per_page - 1) / per_page);
    int page = std::clamp(current_page(), 0, total_pages - 1);
    set_current_page(page);

    int start = page * per_page;
    int end = std::min(static_cast<int>(domains.size()), start + per_page);
    for (int i = start; i < end; ++i) {
        const auto& d = domains[static_cast<std::size_t>(i)];
        std::string norm = net::BooksApiClient::normalize_base_url(d.domain);
        bool is_active = (norm == active_norm);
        bool is_blocked = (d.blocked_until > now_sec);
        std::string badge = is_active ? "Active" : (is_blocked ? "Blocked" : (d.is_custom ? "Custom" : "Embedded"));
        uint32_t bcol = is_active ? pal_.success : (is_blocked ? pal_.danger : (d.is_custom ? pal_.info : pal_.muted));
        std::string sub = d.is_custom ? "User-configured domain" : "Embedded default domain";
        if (d.is_redirector) sub += " (redirector)";
        if (!d.content_available) sub += " (no content)";

        draw_menu_card(c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, card_h},
                       {d.domain, sub, badge, bcol, false, is_active, false,
                        IconKind::Globe, true, "bapi_dom_" + std::to_string(i)}, scale,
                       [this, norm]() {
                           state_.books_api_base_url = norm;
                           notify_changed();
                           toast("Selected " + norm);
                       });
        y += card_h + gap;
    }

    draw_pagination_bar(c, fonts_, pal_, hits_, {body.x, body.y + body.h - pag_h, body.w, pag_h},
                        page, total_pages, scaled_px(scale, 25),
                        [this, page]() { set_current_page(page - 1); },
                        [this, page]() { set_current_page(page + 1); }, "bapi_dom_page");
}

void SettingsView::render_ssh_submenu(render::Canvas& c, const hal::Rect& body, float scale) {
    const int pag_h = scaled_px(scale, 94);
    const int pad_x = scaled_px(scale, 36);
    const int inner_w = body.w - pad_x * 2;
    const int ctrl_h = scaled_px(scale, 68);
    const int gap = scaled_px(scale, 14);
    int y = body.y + scaled_px(scale, 18);
    bool running = ssh_service_.is_running();

    // Server toggle (automatically keeps Wi-Fi awake while running)
    draw_toggle_pill(c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, ctrl_h},
                     running ? "SSH Daemon: RUNNING" : "SSH Daemon: OFF",
                     running, scaled_px(scale, 25), [this, running]() {
                         if (running) {
                             if (cbs_.on_busy_begin) cbs_.on_busy_begin("Stopping SSH...");
                             ssh_service_.stop();
                             power_wifi_.release_wifi();
                             if (cbs_.on_busy_end) cbs_.on_busy_end();
                             toast("SSH stopped");
                         } else {
                             if (ssh_service_.auth_mode() == hal::SshAuthMode::PasswordOnly &&
                                 ssh_service_.password().empty()) {
                                 toast("Set an SSH password first");
                                 return;
                             }
                             if (cbs_.on_busy_begin) cbs_.on_busy_begin("Starting SSH...");
                             power_wifi_.acquire_wifi();
                             bool ok = ssh_service_.start();
                             if (!ok) power_wifi_.release_wifi();
                             if (cbs_.on_busy_end) cbs_.on_busy_end();
                             if (ok) {
                                 toast("SSH running on :" + std::to_string(ssh_service_.port()));
                             } else {
                                 toast("SSH start failed");
                             }
                         }
                         notify_changed();
                     }, "ssh_toggle");
    y += ctrl_h + gap;

    // Status & endpoint info box
    int box_h = scaled_px(scale, 132);
    hal::Rect info_box{body.x + pad_x, y, inner_w, box_h};
    c.fill_rect(info_box, pal_.surface);
    c.draw_rect(info_box, running ? pal_.success : pal_.border, 2);
    std::string ip = ssh_service_.local_ip();
    if (ip.empty()) ip = power_wifi_.ip_address();
    if (ip.empty()) ip = "<no-ip>";
    c.draw_text(static_cast<float>(info_box.x + 22), static_cast<float>(info_box.y + scaled_px(scale, 42)),
                "Status: " + ssh_service_.status_detail(),
                fonts_, render::FontFamily::Sans, render::FontStyle::Regular,
                scaled_px(scale, 25), running ? pal_.success : pal_.muted);
    c.draw_text(static_cast<float>(info_box.x + 22), static_cast<float>(info_box.y + scaled_px(scale, 80)),
                "Connect: ssh root@" + ip + " -p " + std::to_string(ssh_service_.port()),
                fonts_, render::FontFamily::Mono, render::FontStyle::Regular,
                scaled_px(scale, 23), pal_.ink);
    c.draw_text(static_cast<float>(info_box.x + 22), static_cast<float>(info_box.y + scaled_px(scale, 114)),
                "Authorized keys: " + std::to_string(ssh_service_.authorized_keys_count()),
                fonts_, render::FontFamily::Sans, render::FontStyle::Regular,
                scaled_px(scale, 21), pal_.muted);
    y += box_h + gap;

    // Auth Mode toggle
    c.draw_text(static_cast<float>(body.x + pad_x), static_cast<float>(y + scaled_px(scale, 24)),
                "Authentication Mode", fonts_, render::FontFamily::Sans,
                render::FontStyle::Regular, scaled_px(scale, 25), pal_.ink);
    y += scaled_px(scale, 34);
    int auth_idx = 0;
    if (ssh_service_.auth_mode() == hal::SshAuthMode::PasswordAndKey) auth_idx = 1;
    else if (ssh_service_.auth_mode() == hal::SshAuthMode::PasswordOnly) auth_idx = 2;
    draw_segmented_control(
        c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, ctrl_h},
        {"Key Only", "Password + Key", "Password Only"}, auth_idx, scaled_px(scale, 23),
        [this](int idx) {
            hal::SshAuthMode next = hal::SshAuthMode::KeyOnly;
            if (idx == 1) next = hal::SshAuthMode::PasswordAndKey;
            else if (idx == 2) next = hal::SshAuthMode::PasswordOnly;
            ssh_service_.set_auth_mode(next);
            notify_changed();
            if (ssh_service_.is_running()) {
                ssh_service_.stop();
                if (next == hal::SshAuthMode::PasswordOnly && ssh_service_.password().empty()) {
                    power_wifi_.release_wifi();
                    toast("Set an SSH password first");
                } else if (!ssh_service_.start()) {
                    power_wifi_.release_wifi();
                    toast("SSH restart failed");
                }
            }
        }, "ssh_auth");
    y += ctrl_h + gap;

    // SSH Password config card
    int pwd_h = scaled_px(scale, 94);
    bool has_pwd = !ssh_service_.password().empty();
    MenuCardSpec pwd_spec;
    pwd_spec.title = "SSH Password";
    pwd_spec.subtitle = has_pwd ? "Configured (tap to change)" : "Not set (tap to configure)";
    pwd_spec.badge_text = has_pwd ? "Set" : "Empty";
    pwd_spec.badge_color = has_pwd ? pal_.success : pal_.muted;
    pwd_spec.show_chevron = true;
    pwd_spec.tag = "ssh_password";
    draw_menu_card(c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, pwd_h}, pwd_spec, scale,
                   [this]() {
                       keyboard_.show(
                           "SSH Password", ssh_service_.password(), true,
                           [this](const std::string& val) {
                               ssh_service_.set_password(val);
                               notify_changed();
                               if (ssh_service_.is_running()) {
                                   ssh_service_.stop();
                                   if (ssh_service_.auth_mode() == hal::SshAuthMode::PasswordOnly &&
                                       val.empty()) {
                                       power_wifi_.release_wifi();
                                       toast("Set an SSH password first");
                                   } else if (!ssh_service_.start()) {
                                       power_wifi_.release_wifi();
                                       toast("SSH restart failed");
                                   } else {
                                       toast("SSH password updated");
                                   }
                               } else {
                                   toast(val.empty() ? "SSH password cleared" : "SSH password saved");
                               }
                           });
                   });
    y += pwd_h + gap;

    // Port selector
    c.draw_text(static_cast<float>(body.x + pad_x), static_cast<float>(y + scaled_px(scale, 24)),
                "SSH Port", fonts_, render::FontFamily::Sans,
                render::FontStyle::Regular, scaled_px(scale, 25), pal_.ink);
    y += scaled_px(scale, 34);
    int port_idx = (ssh_service_.port() == 22) ? 1 : 0;
    draw_segmented_control(
        c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, ctrl_h},
        {"Port 2222 (Recommended)", "Port 22"}, port_idx, scaled_px(scale, 24),
        [this](int idx) {
            ssh_service_.set_port(idx == 1 ? 22 : 2222);
            notify_changed();
            if (ssh_service_.is_running()) {
                ssh_service_.stop();
                if (!ssh_service_.start()) {
                    power_wifi_.release_wifi();
                    toast("SSH restart failed");
                }
            }
        }, "ssh_port");

    draw_pagination_bar(c, fonts_, pal_, hits_, {body.x, body.y + body.h - pag_h, body.w, pag_h},
                        0, 1, scaled_px(scale, 25), []() {}, []() {}, "ssh_page");
}

void SettingsView::render_network_advanced_submenu(render::Canvas& c, const hal::Rect& body,
                                                   float scale) {
    const int pag_h = scaled_px(scale, 94);
    const int pad_x = scaled_px(scale, 36);
    const int inner_w = body.w - pad_x * 2;
    const int card_h = scaled_px(scale, 110);
    const int gap = scaled_px(scale, 16);
    const int avail_h = body.h - pag_h - scaled_px(scale, 36);
    const int per_page = std::max(1, avail_h / (card_h + gap));

    struct AdvRow {
        MenuCardSpec spec;
        std::function<void()> on_tap;
    };
    std::vector<AdvRow> rows;

    rows.push_back({
        {"Hostname", state_.net_hostname, "Edit", pal_.accent, false, false, false,
         IconKind::Sliders, false, "net_hostname"},
        [this]() {
            keyboard_.show("Device Hostname", state_.net_hostname, false,
                           [this](const std::string& v) {
                               state_.net_hostname = v;
                               notify_changed();
                           });
        }
    });
    rows.push_back({
        {"IP Configuration", state_.net_static_ip_enabled ? "Static IPv4" : "Automatic (DHCP)",
         state_.net_static_ip_enabled ? "Static" : "DHCP", pal_.info, false, false, false,
         IconKind::Sliders, false, "net_ip_mode"},
        [this]() {
            state_.net_static_ip_enabled = !state_.net_static_ip_enabled;
            notify_changed();
        }
    });
    rows.push_back({
        {"Static IP Address", state_.net_static_ip, "Edit", pal_.accent, false, false, false,
         IconKind::Sliders, false, "net_static_ip"},
        [this]() {
            keyboard_.show("Static IPv4", state_.net_static_ip, false,
                           [this](const std::string& v) {
                               state_.net_static_ip = v;
                               notify_changed();
                           });
        }
    });
    rows.push_back({
        {"Gateway", state_.net_gateway, "Edit", pal_.accent, false, false, false,
         IconKind::Sliders, false, "net_gateway"},
        [this]() {
            keyboard_.show("Default Gateway", state_.net_gateway, false,
                           [this](const std::string& v) {
                               state_.net_gateway = v;
                               notify_changed();
                           });
        }
    });
    rows.push_back({
        {"DNS Server", state_.net_dns, "Edit", pal_.accent, false, false, false,
         IconKind::Sliders, false, "net_dns"},
        [this]() {
            keyboard_.show("DNS Server", state_.net_dns, false,
                           [this](const std::string& v) {
                               state_.net_dns = v;
                               notify_changed();
                           });
        }
    });
    rows.push_back({
        {"HTTP Proxy", state_.net_proxy_enabled ? "Enabled" : "Disabled",
         state_.net_proxy_enabled ? "ON" : "OFF",
         state_.net_proxy_enabled ? pal_.success : pal_.muted, false, false, false,
         IconKind::Sliders, false, "net_proxy_toggle"},
        [this]() {
            state_.net_proxy_enabled = !state_.net_proxy_enabled;
            notify_changed();
        }
    });
    rows.push_back({
        {"Proxy URL", state_.net_proxy_url, "Edit", pal_.accent, false, false, false,
         IconKind::Sliders, false, "net_proxy_url"},
        [this]() {
            keyboard_.show("HTTP Proxy URL", state_.net_proxy_url, false,
                           [this](const std::string& v) {
                               state_.net_proxy_url = v;
                               notify_changed();
                           });
        }
    });

    int total_pages = std::max(1, (static_cast<int>(rows.size()) + per_page - 1) / per_page);
    int page = std::clamp(current_page(), 0, total_pages - 1);
    set_current_page(page);

    int start = page * per_page;
    int end = std::min(static_cast<int>(rows.size()), start + per_page);
    int y = body.y + scaled_px(scale, 22);
    for (int i = start; i < end; ++i) {
        draw_menu_card(c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, card_h},
                       rows[static_cast<std::size_t>(i)].spec, scale,
                       rows[static_cast<std::size_t>(i)].on_tap);
        y += card_h + gap;
    }

    draw_pagination_bar(c, fonts_, pal_, hits_, {body.x, body.y + body.h - pag_h, body.w, pag_h},
                        page, total_pages, scaled_px(scale, 25),
                        [this, page]() { set_current_page(page - 1); },
                        [this, page]() { set_current_page(page + 1); }, "net_page");
}

void SettingsView::render_interface_tab(render::Canvas& c, const hal::Rect& body, float scale) {
    const int pag_h = scaled_px(scale, 94);
    const int total_pages = 2;
    int page = std::clamp(current_page(), 0, total_pages - 1);
    set_current_page(page);

    const int pad_x = scaled_px(scale, 36);
    const int inner_w = body.w - pad_x * 2;
    int y = body.y + scaled_px(scale, 24);

    if (page == 0) {
        c.draw_text(static_cast<float>(body.x + pad_x), static_cast<float>(y + scaled_px(scale, 28)),
                    "Corner Hotspot Configurator — tap a corner to assign Tap & Hold actions",
                    fonts_, render::FontFamily::Sans, render::FontStyle::Regular,
                    scaled_px(scale, 25), pal_.ink);
        y += scaled_px(scale, 48);

        int diag_h = std::max(scaled_px(scale, 240),
                              (body.y + body.h - pag_h - scaled_px(scale, 36)) - y);
        hal::Rect frame{body.x + pad_x, y, inner_w, diag_h};
        c.fill_rect(frame, pal_.surface);
        c.draw_rect(frame, pal_.ink, 3);

        // Center reading hint label
        c.draw_text_centered(frame, "Top 15% opens Settings  |  Tap sides to turn page",
                             fonts_, render::FontFamily::Serif, render::FontStyle::Italic,
                             scaled_px(scale, 24), pal_.muted);

        int cw = (frame.w - scaled_px(scale, 80)) / 2;
        int ch = std::min((frame.h - scaled_px(scale, 100)) / 2, scaled_px(scale, 220));
        int inset = scaled_px(scale, 24);

        const std::array<std::pair<hal::CornerSlot, hal::Rect>, 4> corners = {{
            {hal::CornerSlot::TopLeft, {frame.x + inset, frame.y + inset, cw, ch}},
            {hal::CornerSlot::TopRight, {frame.x + frame.w - inset - cw, frame.y + inset, cw, ch}},
            {hal::CornerSlot::BottomLeft, {frame.x + inset, frame.y + frame.h - inset - ch, cw, ch}},
            {hal::CornerSlot::BottomRight,
             {frame.x + frame.w - inset - cw, frame.y + frame.h - inset - ch, cw, ch}},
        }};

        for (const auto& entry : corners) {
            const hal::CornerSlot slot = entry.first;
            const hal::Rect& r = entry.second;
            c.fill_rect(r, pal_.paper);
            c.draw_rect(r, pal_.ink, 2);
            c.draw_text(static_cast<float>(r.x + 18), static_cast<float>(r.y + scaled_px(scale, 40)),
                        corner_slot_short(slot), fonts_, render::FontFamily::Sans,
                        render::FontStyle::Regular, scaled_px(scale, 28), pal_.ink);
            std::string tap_lbl = std::string("Tap: ") +
                                  hal::corner_action_label(gestures_.corner_action(slot));
            std::string hold_lbl = std::string("Hold: ") +
                                   hal::corner_action_label(gestures_.corner_hold_action(slot));
            c.draw_text_elided(static_cast<float>(r.x + 18),
                               static_cast<float>(r.y + scaled_px(scale, 82)),
                               static_cast<float>(r.w - 36), tap_lbl, fonts_,
                               render::FontFamily::Sans, render::FontStyle::Regular,
                               scaled_px(scale, 22), pal_.accent);
            c.draw_text_elided(static_cast<float>(r.x + 18),
                               static_cast<float>(r.y + scaled_px(scale, 118)),
                               static_cast<float>(r.w - 36), hold_lbl, fonts_,
                               render::FontFamily::Sans, render::FontStyle::Regular,
                               scaled_px(scale, 22), pal_.muted);
            hits_.add(r, [this, slot]() {
                push_route(SettingsRoute::CornerConfig, corner_slot_title(slot),
                           static_cast<int>(slot), 0);
            }, std::string("corner_card_") + std::to_string(static_cast<int>(slot)));
        }
    } else {
        // Page 2: Device & System controls (Crimson for destructive actions)
        const int card_h = scaled_px(scale, 112);
        const int gap = scaled_px(scale, 16);
        draw_menu_card(c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, card_h},
                       {"Force Full E Ink Refresh", "Clear ghosting across the entire panel", "",
                        pal_.muted, false, false, false, IconKind::Refresh, true, "sys_refresh"},
                       scale, [this]() { if (cbs_.on_full_refresh) cbs_.on_full_refresh(); });
        y += card_h + gap;

        draw_menu_card(c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, card_h},
                       {"USB Mass Storage", "Safely mount onboard storage over USB",
                        power_wifi_.usb_mode_label(),
                        power_wifi_.is_usbms_active() ? pal_.success : pal_.muted,
                        false, false, false, IconKind::Sliders, true, "sys_usbms"},
                       scale, [this]() { if (cbs_.on_toggle_usbms) cbs_.on_toggle_usbms(); });
        y += card_h + gap;

        draw_menu_card(c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, card_h},
                       {"Exit to Nickel", "Close Tome and return to stock Kobo UI", "",
                        pal_.muted, false, false, false, IconKind::BackArrow, true, "sys_exit"},
                       scale, [this]() { if (cbs_.on_exit_to_nickel) cbs_.on_exit_to_nickel(); });
        y += card_h + gap;

        draw_menu_card(c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, card_h},
                       {"Reboot to Nickel", "Restart the Kobo Libra Colour", "Reboot",
                        pal_.danger, false, false, true, IconKind::Warning, true, "sys_reboot"},
                       scale, [this]() { if (cbs_.on_reboot_to_nickel) cbs_.on_reboot_to_nickel(); });
        y += card_h + gap;

        draw_menu_card(c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, card_h},
                       {"Power Off", "Shut down device completely", "Power Off",
                        pal_.danger, false, false, true, IconKind::Warning, true, "sys_poweroff"},
                       scale, [this]() { if (cbs_.on_power_off) cbs_.on_power_off(); });
    }

    draw_pagination_bar(c, fonts_, pal_, hits_, {body.x, body.y + body.h - pag_h, body.w, pag_h},
                        page, total_pages, scaled_px(scale, 25),
                        [this, page]() { set_current_page(page - 1); },
                        [this, page]() { set_current_page(page + 1); }, "iface_page");
}

void SettingsView::render_corner_config(render::Canvas& c, const hal::Rect& body, float scale) {
    const int pag_h = scaled_px(scale, 94);
    const int pad_x = scaled_px(scale, 36);
    const int inner_w = body.w - pad_x * 2;
    const int card_h = scaled_px(scale, 136);
    const int gap = scaled_px(scale, 24);
    int y = body.y + scaled_px(scale, 32);

    auto slot = static_cast<hal::CornerSlot>(std::clamp(nav_stack_.back().param, 0, 3));

    draw_menu_card(c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, card_h},
                   {"Single Tap Action",
                    "Triggered by a quick tap in this corner",
                    hal::corner_action_label(gestures_.corner_action(slot)),
                    pal_.accent, true, false, false, IconKind::Gestures, true, "corner_tap_cfg"},
                   scale, [this, slot]() {
                       push_route(SettingsRoute::CornerActionPicker, "Single Tap",
                                  static_cast<int>(slot), 0);
                   });
    y += card_h + gap;

    draw_menu_card(c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, card_h},
                   {"Tap & Hold Action",
                    "Triggered by holding for 500 ms or longer",
                    hal::corner_action_label(gestures_.corner_hold_action(slot)),
                    pal_.info, true, false, false, IconKind::Lock, true, "corner_hold_cfg"},
                   scale, [this, slot]() {
                       push_route(SettingsRoute::CornerActionPicker, "Tap & Hold",
                                  static_cast<int>(slot), 1);
                   });

    draw_pagination_bar(c, fonts_, pal_, hits_, {body.x, body.y + body.h - pag_h, body.w, pag_h},
                        0, 1, scaled_px(scale, 25), []() {}, []() {}, "ccfg_page");
}

void SettingsView::render_corner_action_picker(render::Canvas& c, const hal::Rect& body,
                                               float scale) {
    const int pag_h = scaled_px(scale, 94);
    const int pad_x = scaled_px(scale, 36);
    const int inner_w = body.w - pad_x * 2;
    const int card_h = scaled_px(scale, 102);
    const int gap = scaled_px(scale, 14);
    const int avail_h = body.h - pag_h - scaled_px(scale, 36);
    const int per_page = std::max(1, avail_h / (card_h + gap));

    auto slot = static_cast<hal::CornerSlot>(std::clamp(nav_stack_.back().param, 0, 3));
    bool is_hold = (nav_stack_.back().param2 == 1);
    auto current = is_hold ? gestures_.corner_hold_action(slot) : gestures_.corner_action(slot);

    const auto& acts = selectable_actions();
    int total_pages = std::max(1, (static_cast<int>(acts.size()) + per_page - 1) / per_page);
    int page = std::clamp(current_page(), 0, total_pages - 1);
    set_current_page(page);

    int start = page * per_page;
    int end = std::min(static_cast<int>(acts.size()), start + per_page);
    int y = body.y + scaled_px(scale, 20);
    for (int i = start; i < end; ++i) {
        auto act = acts[static_cast<std::size_t>(i)];
        bool sel = (act == current);
        draw_menu_card(c, fonts_, pal_, hits_, {body.x + pad_x, y, inner_w, card_h},
                       {hal::corner_action_label(act), "", sel ? "Active" : "",
                        pal_.success, false, sel, false, IconKind::Check, sel,
                        "pick_act_" + std::to_string(i)},
                       scale, [this, slot, is_hold, act]() {
                           if (is_hold) gestures_.set_corner_hold_action(slot, act);
                           else gestures_.set_corner_action(slot, act);
                           notify_changed();
                           toast(hal::corner_action_label(act));
                       });
        y += card_h + gap;
    }

    draw_pagination_bar(c, fonts_, pal_, hits_, {body.x, body.y + body.h - pag_h, body.w, pag_h},
                        page, total_pages, scaled_px(scale, 25),
                        [this, page]() { set_current_page(page - 1); },
                        [this, page]() { set_current_page(page + 1); }, "pick_page");
}

}  // namespace tome::ui
