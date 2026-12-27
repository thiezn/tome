#pragma once

#include "hal/gesture.hpp"
#include "hal/input.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace tome::hal {

enum class Bt8BitDoButton {
    Up = 0,
    Down,
    Left,
    Right,
    A,
    B,
    X,
    Y,
    L,
    L2,
    R,
    R2,
    Minus,
    Plus,
    Star,
    Home,
    Count
};

inline const char* bt8bitdo_button_name(Bt8BitDoButton btn) {
    switch (btn) {
        case Bt8BitDoButton::Up:    return "D-Pad Up";
        case Bt8BitDoButton::Down:  return "D-Pad Down";
        case Bt8BitDoButton::Left:  return "D-Pad Left";
        case Bt8BitDoButton::Right: return "D-Pad Right";
        case Bt8BitDoButton::A:     return "A";
        case Bt8BitDoButton::B:     return "B";
        case Bt8BitDoButton::X:     return "X";
        case Bt8BitDoButton::Y:     return "Y";
        case Bt8BitDoButton::L:     return "L";
        case Bt8BitDoButton::L2:    return "L2";
        case Bt8BitDoButton::R:     return "R";
        case Bt8BitDoButton::R2:    return "R2";
        case Bt8BitDoButton::Minus: return "- (Select)";
        case Bt8BitDoButton::Plus:  return "+ (Start)";
        case Bt8BitDoButton::Star:  return "Star";
        case Bt8BitDoButton::Home:  return "Home";
        case Bt8BitDoButton::Count: break;
    }
    return "Unknown";
}

inline const char* bt8bitdo_button_id(Bt8BitDoButton btn) {
    switch (btn) {
        case Bt8BitDoButton::Up:    return "up";
        case Bt8BitDoButton::Down:  return "down";
        case Bt8BitDoButton::Left:  return "left";
        case Bt8BitDoButton::Right: return "right";
        case Bt8BitDoButton::A:     return "a";
        case Bt8BitDoButton::B:     return "b";
        case Bt8BitDoButton::X:     return "x";
        case Bt8BitDoButton::Y:     return "y";
        case Bt8BitDoButton::L:     return "l";
        case Bt8BitDoButton::L2:    return "l2";
        case Bt8BitDoButton::R:     return "r";
        case Bt8BitDoButton::R2:    return "r2";
        case Bt8BitDoButton::Minus: return "minus";
        case Bt8BitDoButton::Plus:  return "plus";
        case Bt8BitDoButton::Star:  return "star";
        case Bt8BitDoButton::Home:  return "home";
        case Bt8BitDoButton::Count: break;
    }
    return "unknown";
}

inline CornerAction bt8bitdo_default_action(Bt8BitDoButton btn) {
    switch (btn) {
        case Bt8BitDoButton::Right:
        case Bt8BitDoButton::A:
        case Bt8BitDoButton::R:
            return CornerAction::NextPage;
        case Bt8BitDoButton::Left:
        case Bt8BitDoButton::B:
        case Bt8BitDoButton::L:
            return CornerAction::PrevPage;
        case Bt8BitDoButton::Up:
            return CornerAction::BrightnessUp;
        case Bt8BitDoButton::Down:
            return CornerAction::BrightnessDown;
        case Bt8BitDoButton::X:
            return CornerAction::ToggleDarkMode;
        case Bt8BitDoButton::Y:
            return CornerAction::BookmarkPage;
        case Bt8BitDoButton::L2:
            return CornerAction::OpenToc;
        case Bt8BitDoButton::R2:
            return CornerAction::FullRefresh;
        case Bt8BitDoButton::Star:
            return CornerAction::ToggleFrontlight;
        case Bt8BitDoButton::Minus:
        case Bt8BitDoButton::Plus:
        case Bt8BitDoButton::Home:
            return CornerAction::OpenMenu;
        case Bt8BitDoButton::Count:
            break;
    }
    return CornerAction::None;
}

inline Bt8BitDoButton bt8bitdo_from_raw_code(uint16_t linux_code) {
    switch (linux_code) {
        case 103: /* KEY_UP */
        case 115: /* KEY_VOLUMEUP */
            return Bt8BitDoButton::Up;
        case 108: /* KEY_DOWN */
        case 114: /* KEY_VOLUMEDOWN */
            return Bt8BitDoButton::Down;
        case 105: /* KEY_LEFT */
        case 104: /* KEY_PAGEUP */
            return Bt8BitDoButton::Left;
        case 106: /* KEY_RIGHT */
        case 109: /* KEY_PAGEDOWN */
            return Bt8BitDoButton::Right;
        case 304: /* BTN_SOUTH / BTN_A */
        case 30:  /* KEY_A (K-mode) */
            return Bt8BitDoButton::A;
        case 305: /* BTN_EAST / BTN_B */
        case 48:  /* KEY_B (K-mode) */
            return Bt8BitDoButton::B;
        case 307: /* BTN_NORTH / BTN_X */
        case 45:  /* KEY_X */
        case 32:  /* KEY_D */
            return Bt8BitDoButton::X;
        case 308: /* BTN_WEST / BTN_Y */
        case 21:  /* KEY_Y */
            return Bt8BitDoButton::Y;
        case 310: /* BTN_TL */
        case 38:  /* KEY_L */
            return Bt8BitDoButton::L;
        case 312: /* BTN_TL2 */
        case 16:  /* KEY_Q */
            return Bt8BitDoButton::L2;
        case 311: /* BTN_TR */
        case 19:  /* KEY_R */
            return Bt8BitDoButton::R;
        case 313: /* BTN_TR2 */
        case 18:  /* KEY_E */
            return Bt8BitDoButton::R2;
        case 314: /* BTN_SELECT */
        case 12:  /* KEY_MINUS */
            return Bt8BitDoButton::Minus;
        case 315: /* BTN_START */
        case 13:  /* KEY_EQUAL */
        case 50:  /* KEY_M */
        case 139: /* KEY_MENU */
            return Bt8BitDoButton::Plus;
        case 316: /* BTN_MODE */
        case 172: /* KEY_HOMEPAGE */
            return Bt8BitDoButton::Home;
        case 317: /* BTN_THUMBL */
        case 318: /* BTN_THUMBR */
        case 28:  /* KEY_ENTER */
        case 57:  /* KEY_SPACE */
            return Bt8BitDoButton::Star;
        default:
            return Bt8BitDoButton::Count;
    }
}

struct BtDevice {
    std::string mac;
    std::string name;
    bool paired = false;
    bool connected = false;
    bool is_8bitdo = false;
};

class BluetoothHAL {
public:
    virtual ~BluetoothHAL() = default;

    virtual bool is_powered() const = 0;
    virtual bool set_powered(bool on) = 0;
    virtual std::vector<BtDevice> scan(int timeout_sec = 5) = 0;
    virtual bool pair_and_connect(const std::string& mac) = 0;
    virtual bool disconnect(const std::string& mac) = 0;
    virtual std::vector<BtDevice> known_devices() const = 0;

    // Default Linux evdev code mapping for 8BitDo Micro (Keyboard & Gamepad modes).
    static KeyCode map_8bitdo_keycode(uint16_t linux_code) {
        // Common Linux <linux/input-event-codes.h> values kept inline for portability.
        switch (linux_code) {
            case 106: /* KEY_RIGHT */
            case 109: /* KEY_PAGEDOWN */
            case 304: /* BTN_SOUTH / BTN_A */
            case 311: /* BTN_TR */
            case 32:  /* KEY_D -> Wait: keep letters distinct */
                return (linux_code == 32) ? KeyCode::BtDarkMode : KeyCode::BtNext;
            case 105: /* KEY_LEFT */
            case 104: /* KEY_PAGEUP */
            case 305: /* BTN_EAST / BTN_B */
            case 310: /* BTN_TL */
                return KeyCode::BtPrev;
            case 103: /* KEY_UP */
            case 115: /* KEY_VOLUMEUP */
                return KeyCode::BtBrightUp;
            case 108: /* KEY_DOWN */
            case 114: /* KEY_VOLUMEDOWN */
                return KeyCode::BtBrightDown;
            case 50:  /* KEY_M */
            case 139: /* KEY_MENU */
            case 315: /* BTN_START */
            case 314: /* BTN_SELECT */
                return KeyCode::BtMenu;
            default:
                return KeyCode::Unknown;
        }
    }
};

}  // namespace tome::hal
