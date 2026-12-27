#include "hal/gesture.hpp"

#include <cstdlib>

namespace tome::hal {

const char* corner_action_name(CornerAction action) {
    switch (action) {
        case CornerAction::None:             return "none";
        case CornerAction::NextPage:         return "next_page";
        case CornerAction::PrevPage:         return "prev_page";
        case CornerAction::ToggleFrontlight: return "toggle_frontlight";
        case CornerAction::ToggleDarkMode:   return "toggle_dark_mode";
        case CornerAction::BookmarkPage:     return "bookmark_page";
        case CornerAction::OpenToc:          return "open_toc";
        case CornerAction::ToggleWifi:       return "toggle_wifi";
        case CornerAction::FullRefresh:      return "full_refresh";
        case CornerAction::ToggleTouchLock:  return "toggle_touch_lock";
        case CornerAction::BrightnessUp:     return "brightness_up";
        case CornerAction::BrightnessDown:   return "brightness_down";
        case CornerAction::OpenMenu:         return "open_menu";
    }
    return "none";
}

const char* corner_action_label(CornerAction action) {
    switch (action) {
        case CornerAction::None:             return "None";
        case CornerAction::NextPage:         return "Next Page";
        case CornerAction::PrevPage:         return "Previous Page";
        case CornerAction::ToggleFrontlight: return "Toggle Frontlight";
        case CornerAction::ToggleDarkMode:   return "Toggle Dark Mode";
        case CornerAction::BookmarkPage:     return "Bookmark Page";
        case CornerAction::OpenToc:          return "Open Table of Contents";
        case CornerAction::ToggleWifi:       return "Toggle Wi-Fi";
        case CornerAction::FullRefresh:      return "Force Full Refresh";
        case CornerAction::ToggleTouchLock:  return "Toggle Touch Lock";
        case CornerAction::BrightnessUp:     return "Brightness +10%";
        case CornerAction::BrightnessDown:   return "Brightness -10%";
        case CornerAction::OpenMenu:         return "Open Settings";
    }
    return "None";
}

CornerAction corner_action_from_string(const std::string& name) {
    if (name == "next_page")         return CornerAction::NextPage;
    if (name == "prev_page")         return CornerAction::PrevPage;
    if (name == "toggle_frontlight") return CornerAction::ToggleFrontlight;
    if (name == "toggle_dark_mode")  return CornerAction::ToggleDarkMode;
    if (name == "bookmark_page")     return CornerAction::BookmarkPage;
    if (name == "open_toc")          return CornerAction::OpenToc;
    if (name == "toggle_wifi")       return CornerAction::ToggleWifi;
    if (name == "full_refresh")      return CornerAction::FullRefresh;
    if (name == "toggle_touch_lock") return CornerAction::ToggleTouchLock;
    if (name == "brightness_up")     return CornerAction::BrightnessUp;
    if (name == "brightness_down")   return CornerAction::BrightnessDown;
    if (name == "open_menu")         return CornerAction::OpenMenu;
    return CornerAction::None;
}

GestureRecognizer::GestureRecognizer(GestureConfig config) : cfg_(config) {}

void GestureRecognizer::set_corner_action(CornerSlot slot, CornerAction action) {
    cfg_.corners[static_cast<std::size_t>(slot)] = action;
}

CornerAction GestureRecognizer::corner_action(CornerSlot slot) const {
    return cfg_.corners[static_cast<std::size_t>(slot)];
}

void GestureRecognizer::set_corner_hold_action(CornerSlot slot, CornerAction action) {
    cfg_.corner_holds[static_cast<std::size_t>(slot)] = action;
}

CornerAction GestureRecognizer::corner_hold_action(CornerSlot slot) const {
    return cfg_.corner_holds[static_cast<std::size_t>(slot)];
}

UiActionType GestureRecognizer::action_type_for_corner(CornerAction ca) {
    switch (ca) {
        case CornerAction::None:             return UiActionType::None;
        case CornerAction::NextPage:         return UiActionType::NextPage;
        case CornerAction::PrevPage:         return UiActionType::PrevPage;
        case CornerAction::ToggleFrontlight: return UiActionType::ToggleFrontlight;
        case CornerAction::ToggleDarkMode:   return UiActionType::ToggleDarkMode;
        case CornerAction::BookmarkPage:     return UiActionType::BookmarkPage;
        case CornerAction::OpenToc:          return UiActionType::OpenToc;
        case CornerAction::ToggleWifi:       return UiActionType::ToggleWifi;
        case CornerAction::FullRefresh:      return UiActionType::FullRefresh;
        case CornerAction::ToggleTouchLock:  return UiActionType::ToggleTouchLock;
        case CornerAction::BrightnessUp:     return UiActionType::BrightnessUp;
        case CornerAction::BrightnessDown:   return UiActionType::BrightnessDown;
        case CornerAction::OpenMenu:         return UiActionType::OpenMenu;
    }
    return UiActionType::None;
}

int GestureRecognizer::hit_test_corner(int x, int y) const {
    const int s = cfg_.corner_size;
    if (x < s && y < s) return static_cast<int>(CornerSlot::TopLeft);
    if (x >= cfg_.width - s && y < s) return static_cast<int>(CornerSlot::TopRight);
    if (x < s && y >= cfg_.height - s) return static_cast<int>(CornerSlot::BottomLeft);
    if (x >= cfg_.width - s && y >= cfg_.height - s) return static_cast<int>(CornerSlot::BottomRight);
    return -1;
}

UiAction GestureRecognizer::action_for_corner(CornerAction ca) const {
    UiAction out;
    out.from_touch = true;
    out.type = action_type_for_corner(ca);
    return out;
}

UiAction GestureRecognizer::action_for_key(KeyCode key) const {
    UiAction out;
    out.from_touch = false;
    switch (key) {
        case KeyCode::PageNext:
        case KeyCode::BtNext:
            out.type = UiActionType::NextPage;
            break;
        case KeyCode::PagePrev:
        case KeyCode::BtPrev:
            out.type = UiActionType::PrevPage;
            break;
        case KeyCode::Menu:
        case KeyCode::Home:
        case KeyCode::Back:
        case KeyCode::BtMenu:
            out.type = UiActionType::OpenMenu;
            break;
        case KeyCode::VolumeUp:
        case KeyCode::BtBrightUp:
            out.type = UiActionType::BrightnessUp;
            break;
        case KeyCode::VolumeDown:
        case KeyCode::BtBrightDown:
            out.type = UiActionType::BrightnessDown;
            break;
        case KeyCode::BtDarkMode:
            out.type = UiActionType::ToggleDarkMode;
            break;
        default:
            break;
    }
    return out;
}

UiAction GestureRecognizer::process(const InputEvent& ev) {
    UiAction out;

    switch (ev.type) {
        case InputEventType::Quit:
            out.type = UiActionType::Quit;
            return out;

        case InputEventType::KeyPress:
        case InputEventType::BluetoothHidKey:
            if (ev.key == KeyCode::Power) {
                power_down_ = true;
                power_down_ms_ = ev.timestamp_ms;
                power_long_fired_ = false;
                return out;
            }
            // Physical buttons and Bluetooth HID remain active even when touch is locked.
            return action_for_key(ev.key);

        case InputEventType::KeyRelease:
            if (ev.key == KeyCode::Power && power_down_) {
                uint64_t dur = (ev.timestamp_ms >= power_down_ms_)
                                   ? (ev.timestamp_ms - power_down_ms_)
                                   : 0;
                bool fired = power_long_fired_;
                power_down_ = false;
                power_long_fired_ = false;
                if (!fired) {
                    out.from_touch = false;
                    out.type = (dur >= static_cast<uint64_t>(cfg_.power_hold_ms))
                                   ? UiActionType::PowerOff
                                   : UiActionType::ToggleStandby;
                }
            }
            return out;

        case InputEventType::TouchDown:
            touch_active_ = true;
            down_x_ = ev.x;
            down_y_ = ev.y;
            down_time_ms_ = ev.timestamp_ms;
            down_corner_ = hit_test_corner(ev.x, ev.y);
            return out;

        case InputEventType::TouchMove:
            return out;

        case InputEventType::TouchUp: {
            if (!touch_active_) return out;
            touch_active_ = false;

            const int dx = ev.x - down_x_;
            const int dy = ev.y - down_y_;
            const uint64_t duration =
                (ev.timestamp_ms >= down_time_ms_) ? (ev.timestamp_ms - down_time_ms_) : 0;
            const int up_corner = hit_test_corner(ev.x, ev.y);

            if (touch_locked_) {
                // Allow deliberate long-press on the ToggleTouchLock corner to unlock (Reader view only).
                if (!ui_mode_ && down_corner_ >= 0 && down_corner_ == up_corner &&
                    (cfg_.corners[static_cast<std::size_t>(down_corner_)] ==
                         CornerAction::ToggleTouchLock ||
                     cfg_.corner_holds[static_cast<std::size_t>(down_corner_)] ==
                         CornerAction::ToggleTouchLock) &&
                    duration >= static_cast<uint64_t>(cfg_.unlock_long_press_ms)) {
                    out.type = UiActionType::ToggleTouchLock;
                    out.from_touch = true;
                    return out;
                }
                out.from_touch = true;
                out.suppressed_by_lock = true;
                return out;
            }

            if (ui_mode_) {
                // Non-reader UI views (Settings, Library, TOC, OPDS, USBMS) emit raw taps only:
                // corner hotspots and reader page-turn swipes are strictly disabled.
                out.from_touch = true;
                out.x = ev.x;
                out.y = ev.y;
                out.type = UiActionType::TapPoint;
                return out;
            }

            // Horizontal swipe takes precedence over tap zones while reading.
            if (std::abs(dx) >= cfg_.swipe_threshold && std::abs(dx) > std::abs(dy)) {
                out.from_touch = true;
                out.type = (dx < 0) ? UiActionType::NextPage : UiActionType::PrevPage;
                return out;
            }

            // Corner hotspot tap or tap-and-hold (Reader view only).
            if (down_corner_ >= 0 && down_corner_ == up_corner) {
                const auto idx = static_cast<std::size_t>(down_corner_);
                if (duration >= static_cast<uint64_t>(cfg_.corner_hold_ms) &&
                    cfg_.corner_holds[idx] != CornerAction::None) {
                    return action_for_corner(cfg_.corner_holds[idx]);
                }
                return action_for_corner(cfg_.corners[idx]);
            }

            // Top 15% activation zone opens Settings overlay while reading.
            out.from_touch = true;
            out.x = ev.x;
            out.y = ev.y;
            if (ev.y < (cfg_.height * 15) / 100) {
                out.type = UiActionType::OpenMenu;
                return out;
            }

            // Bottom 12% activation zone (excluding corner hotspots handled above)
            // toggles the compact reader status bar on/off.
            if (ev.y >= (cfg_.height * 88) / 100) {
                out.type = UiActionType::ToggleStatusBar;
                return out;
            }

            // Standard tap zones: left 30% prev, center 40% menu, right 30% next.
            const int left_edge = (cfg_.width * 30) / 100;
            const int right_edge = (cfg_.width * 70) / 100;
            if (ev.x < left_edge) {
                out.type = UiActionType::PrevPage;
            } else if (ev.x >= right_edge) {
                out.type = UiActionType::NextPage;
            } else if (ev.y > cfg_.height * 25 / 100 && ev.y < cfg_.height * 75 / 100) {
                out.type = UiActionType::OpenMenu;
            } else {
                out.type = UiActionType::TapPoint;
            }
            return out;
        }

        case InputEventType::StylusDown:
        case InputEventType::StylusMove:
        case InputEventType::StylusUp:
        case InputEventType::OrientationChanged:
        case InputEventType::None:
            break;
    }

    return out;
}

UiAction GestureRecognizer::check_timers(uint64_t now_ms) {
    UiAction out;
    if (power_down_ && !power_long_fired_ && now_ms >= power_down_ms_ &&
        (now_ms - power_down_ms_) >= static_cast<uint64_t>(cfg_.power_hold_ms)) {
        power_long_fired_ = true;
        out.type = UiActionType::PowerOff;
        out.from_touch = false;
    }
    return out;
}

}  // namespace tome::hal
