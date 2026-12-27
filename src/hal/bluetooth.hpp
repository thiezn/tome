#pragma once

#include "hal/gesture.hpp"
#include "hal/input.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <sstream>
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
        case 46:  /* KEY_C (8BitDo Micro K-mode) */
            return Bt8BitDoButton::Up;
        case 108: /* KEY_DOWN */
        case 114: /* KEY_VOLUMEDOWN */
        case 32:  /* KEY_D (8BitDo Micro K-mode) */
            return Bt8BitDoButton::Down;
        case 105: /* KEY_LEFT */
        case 104: /* KEY_PAGEUP */
        case 18:  /* KEY_E (8BitDo Micro K-mode) */
            return Bt8BitDoButton::Left;
        case 106: /* KEY_RIGHT */
        case 109: /* KEY_PAGEDOWN */
        case 33:  /* KEY_F (8BitDo Micro K-mode) */
            return Bt8BitDoButton::Right;
        case 304: /* BTN_SOUTH / BTN_A */
        case 30:  /* KEY_A (K-mode) */
        case 34:  /* KEY_G (8BitDo Micro K-mode) */
            return Bt8BitDoButton::A;
        case 305: /* BTN_EAST / BTN_B */
        case 48:  /* KEY_B (K-mode) */
        case 36:  /* KEY_J (8BitDo Micro K-mode) */
            return Bt8BitDoButton::B;
        case 307: /* BTN_NORTH / BTN_X */
        case 45:  /* KEY_X */
        case 35:  /* KEY_H (8BitDo Micro K-mode) */
            return Bt8BitDoButton::X;
        case 308: /* BTN_WEST / BTN_Y */
        case 21:  /* KEY_Y */
        case 23:  /* KEY_I (8BitDo Micro K-mode) */
            return Bt8BitDoButton::Y;
        case 310: /* BTN_TL */
        case 37:  /* KEY_K (8BitDo Micro K-mode) */
            return Bt8BitDoButton::L;
        case 312: /* BTN_TL2 */
        case 16:  /* KEY_Q */
        case 49:  /* KEY_N (8BitDo Micro K-mode) */
        case 15:  /* KEY_TAB */
            return Bt8BitDoButton::L2;
        case 311: /* BTN_TR */
        case 19:  /* KEY_R */
        case 50:  /* KEY_M (8BitDo Micro K-mode) */
            return Bt8BitDoButton::R;
        case 313: /* BTN_TR2 */
        case 24:  /* KEY_O (8BitDo Micro K-mode) */
        case 14:  /* KEY_BACKSPACE */
            return Bt8BitDoButton::R2;
        case 314: /* BTN_SELECT */
        case 12:  /* KEY_MINUS */
        case 38:  /* KEY_L (8BitDo Micro K-mode) */
        case 1:   /* KEY_ESC */
            return Bt8BitDoButton::Minus;
        case 315: /* BTN_START */
        case 13:  /* KEY_EQUAL */
        case 139: /* KEY_MENU */
        case 31:  /* KEY_S (8BitDo Micro K-mode) */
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

// Parse `dbus-send --system --print-reply --dest=com.kobo.mtk.bluedroid /
// org.freedesktop.DBus.ObjectManager.GetManagedObjects` output into BtDevice entries.
inline std::vector<BtDevice> parse_mtk_bluedroid_objects(const std::string& dbus_output) {
    std::vector<BtDevice> devices;
    if (dbus_output.empty()) return devices;

    bool have_dev = false;
    BtDevice current{};
    std::string last_prop;

    auto flush_current = [&]() {
        if (!have_dev) return;
        const bool had_name = !current.name.empty();
        if (!had_name && !current.paired && !current.connected) {
            current = BtDevice{};
            have_dev = false;
            last_prop.clear();
            return;
        }
        if (!had_name) current.name = current.mac;
        std::string lower = current.name;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        current.is_8bitdo = (lower.find("8bitdo") != std::string::npos);
        if (!current.mac.empty()) {
            devices.push_back(std::move(current));
        }
        current = BtDevice{};
        have_dev = false;
        last_prop.clear();
    };

    auto extract_quoted = [](const std::string& line, const std::string& marker,
                             std::string& out) -> bool {
        auto pos = line.find(marker);
        if (pos == std::string::npos) return false;
        pos += marker.size();
        auto q1 = line.find('"', pos);
        if (q1 == std::string::npos) return false;
        auto q2 = line.find('"', q1 + 1);
        if (q2 == std::string::npos) return false;
        out = line.substr(q1 + 1, q2 - q1 - 1);
        return true;
    };

    auto parse_bool_variant = [](const std::string& line, bool& out) -> bool {
        auto pos = line.find("variant");
        if (pos == std::string::npos) return false;
        pos = line.find("boolean", pos);
        if (pos == std::string::npos) return false;
        pos += 7;
        while (pos < line.size() && std::isspace(static_cast<unsigned char>(line[pos]))) ++pos;
        if (line.compare(pos, 4, "true") == 0) {
            out = true;
            return true;
        }
        if (line.compare(pos, 5, "false") == 0) {
            out = false;
            return true;
        }
        return false;
    };

    std::istringstream iss(dbus_output);
    std::string line;
    while (std::getline(iss, line)) {
        std::string obj_path;
        if (extract_quoted(line, "object path", obj_path)) {
            const std::string prefix = "/org/bluez/hci0/dev_";
            if (obj_path.rfind(prefix, 0) == 0) {
                flush_current();
                std::string mac = obj_path.substr(prefix.size());
                // Only accept device root path, not child GATT service/characteristic paths.
                if (mac.find('/') == std::string::npos) {
                    std::replace(mac.begin(), mac.end(), '_', ':');
                    current.mac = mac;
                    have_dev = true;
                }
            }
            continue;
        }
        if (!have_dev) continue;

        if (line.find("string \"Address\"") != std::string::npos) {
            last_prop = "Address";
        } else if (line.find("string \"Name\"") != std::string::npos) {
            last_prop = "Name";
        } else if (line.find("string \"Paired\"") != std::string::npos) {
            last_prop = "Paired";
        } else if (line.find("string \"Connected\"") != std::string::npos) {
            last_prop = "Connected";
        } else if (line.find("string \"") != std::string::npos &&
                   line.find("variant") == std::string::npos) {
            last_prop.clear();
        }

        if (last_prop == "Address") {
            std::string val;
            if (line.find("variant") != std::string::npos &&
                extract_quoted(line, "string", val) && !val.empty()) {
                current.mac = val;
                last_prop.clear();
            }
        } else if (last_prop == "Name") {
            std::string val;
            if (line.find("variant") != std::string::npos &&
                extract_quoted(line, "string", val)) {
                current.name = val;
                last_prop.clear();
            }
        } else if (last_prop == "Paired") {
            bool b = false;
            if (parse_bool_variant(line, b)) {
                current.paired = b;
                last_prop.clear();
            }
        } else if (last_prop == "Connected") {
            bool b = false;
            if (parse_bool_variant(line, b)) {
                current.connected = b;
                last_prop.clear();
            }
        }
    }
    flush_current();
    return devices;
}

class BluetoothHAL {
public:
    virtual ~BluetoothHAL() = default;

    virtual bool is_powered() const = 0;
    virtual bool set_powered(bool on) = 0;
    virtual std::vector<BtDevice> scan(int timeout_sec = 5) = 0;
    virtual bool pair_and_connect(const std::string& mac) = 0;
    virtual bool disconnect(const std::string& mac) = 0;
    virtual bool remove_device(const std::string& mac) = 0;
    virtual std::vector<BtDevice> known_devices() const = 0;

    // Default Linux evdev code mapping for 8BitDo Micro (Keyboard & Gamepad modes).
    static KeyCode map_8bitdo_keycode(uint16_t linux_code) {
        // Common Linux <linux/input-event-codes.h> values kept inline for portability.
        switch (linux_code) {
            case 106: /* KEY_RIGHT */
            case 109: /* KEY_PAGEDOWN */
            case 304: /* BTN_SOUTH / BTN_A */
            case 311: /* BTN_TR */
            case 33:  /* KEY_F (K-mode Right) */
            case 34:  /* KEY_G (K-mode A) */
            case 50:  /* KEY_M (K-mode R) */
                return KeyCode::BtNext;
            case 105: /* KEY_LEFT */
            case 104: /* KEY_PAGEUP */
            case 305: /* BTN_EAST / BTN_B */
            case 310: /* BTN_TL */
            case 18:  /* KEY_E (K-mode Left) */
            case 36:  /* KEY_J (K-mode B) */
            case 37:  /* KEY_K (K-mode L) */
                return KeyCode::BtPrev;
            case 103: /* KEY_UP */
            case 115: /* KEY_VOLUMEUP */
            case 46:  /* KEY_C (K-mode Up) */
                return KeyCode::BtBrightUp;
            case 108: /* KEY_DOWN */
            case 114: /* KEY_VOLUMEDOWN */
            case 32:  /* KEY_D (K-mode Down) */
                return KeyCode::BtBrightDown;
            case 35:  /* KEY_H (K-mode X) */
                return KeyCode::BtDarkMode;
            case 139: /* KEY_MENU */
            case 315: /* BTN_START */
            case 314: /* BTN_SELECT */
            case 38:  /* KEY_L (K-mode Minus) */
            case 31:  /* KEY_S (K-mode Plus) */
                return KeyCode::BtMenu;
            default:
                return KeyCode::Unknown;
        }
    }
};

}  // namespace tome::hal
