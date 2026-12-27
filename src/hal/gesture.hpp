#pragma once

#include "hal/input.hpp"

#include <array>
#include <cstdint>
#include <string>

namespace tome::hal {

enum class CornerSlot {
    TopLeft = 0,
    TopRight = 1,
    BottomLeft = 2,
    BottomRight = 3
};

enum class CornerAction {
    None = 0,
    NextPage,
    PrevPage,
    ToggleFrontlight,
    ToggleDarkMode,
    BookmarkPage,
    OpenToc,
    ToggleWifi,
    FullRefresh,
    ToggleTouchLock,
    BrightnessUp,
    BrightnessDown,
    OpenMenu
};

const char* corner_action_name(CornerAction action);
const char* corner_action_label(CornerAction action);
CornerAction corner_action_from_string(const std::string& name);

struct GestureConfig {
    int width = 1264;
    int height = 1680;
    int corner_size = 140;
    int swipe_threshold = 80;
    int corner_hold_ms = 500;
    int unlock_long_press_ms = 600;
    int power_hold_ms = 2000;
    std::array<CornerAction, 4> corners = {
        CornerAction::ToggleDarkMode,   // TopLeft
        CornerAction::ToggleTouchLock,  // TopRight
        CornerAction::BrightnessDown,   // BottomLeft
        CornerAction::BrightnessUp,     // BottomRight
    };
    std::array<CornerAction, 4> corner_holds = {
        CornerAction::ToggleFrontlight,  // TopLeft
        CornerAction::ToggleTouchLock,   // TopRight
        CornerAction::BookmarkPage,      // BottomLeft
        CornerAction::FullRefresh,       // BottomRight
    };
};

enum class UiActionType {
    None = 0,
    NextPage,
    PrevPage,
    OpenMenu,
    TapPoint,
    ToggleDarkMode,
    ToggleTouchLock,
    ToggleFrontlight,
    BookmarkPage,
    OpenToc,
    ToggleWifi,
    BrightnessUp,
    BrightnessDown,
    ToggleStatusBar,
    FullRefresh,
    ToggleStandby,
    PowerOff,
    Quit
};

struct UiAction {
    UiActionType type = UiActionType::None;
    int x = 0;
    int y = 0;
    bool from_touch = false;
    bool suppressed_by_lock = false;
};

class GestureRecognizer {
public:
    explicit GestureRecognizer(GestureConfig config = {});

    GestureConfig& config() { return cfg_; }
    const GestureConfig& config() const { return cfg_; }

    bool touch_locked() const { return touch_locked_; }
    void set_touch_locked(bool locked) { touch_locked_ = locked; }

    // When ui_mode is true (Library / Settings / OPDS), taps emit TapPoint directly
    // instead of reader tap zones or corner hotspots.
    bool ui_mode() const { return ui_mode_; }
    void set_ui_mode(bool on) { ui_mode_ = on; }

    void set_corner_action(CornerSlot slot, CornerAction action);
    CornerAction corner_action(CornerSlot slot) const;
    void set_corner_hold_action(CornerSlot slot, CornerAction action);
    CornerAction corner_hold_action(CornerSlot slot) const;

    // Interpret a raw input event into a semantic UI action.
    // While touch_locked() is true:
    //  - Normal touch taps and swipes are suppressed (suppressed_by_lock = true).
    //  - Physical buttons and Bluetooth HID remain 100% active.
    //  - Long-pressing (>= unlock_long_press_ms) on the ToggleTouchLock corner unlocks touch.
    UiAction process(const InputEvent& ev);
    UiAction check_timers(uint64_t now_ms);
    bool has_active_timer() const { return power_down_ && !power_long_fired_; }
    uint64_t next_timer_deadline_ms() const {
        return power_down_ms_ + static_cast<uint64_t>(cfg_.power_hold_ms);
    }
    void reset_state() {
        touch_active_ = false;
        down_corner_ = -1;
        power_down_ = false;
        power_long_fired_ = false;
    }

    static UiActionType action_type_for_corner(CornerAction ca);

private:
    int hit_test_corner(int x, int y) const;
    UiAction action_for_corner(CornerAction ca) const;
    UiAction action_for_key(KeyCode key) const;

    GestureConfig cfg_;
    bool touch_locked_ = false;
    bool ui_mode_ = false;
    bool touch_active_ = false;
    int down_x_ = 0;
    int down_y_ = 0;
    uint64_t down_time_ms_ = 0;
    int down_corner_ = -1;
    bool power_down_ = false;
    uint64_t power_down_ms_ = 0;
    bool power_long_fired_ = false;
};

}  // namespace tome::hal
