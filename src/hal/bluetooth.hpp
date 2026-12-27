#pragma once

#include "hal/input.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace tome::hal {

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
