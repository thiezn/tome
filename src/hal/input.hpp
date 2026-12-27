#pragma once

#include <cstdint>

namespace tome::hal {

enum class KeyCode {
    Unknown = 0,
    PageNext,
    PagePrev,
    Power,
    Home,
    Back,
    Menu,
    VolumeUp,
    VolumeDown,
    BtNext,
    BtPrev,
    BtDarkMode,
    BtBrightUp,
    BtBrightDown,
    BtMenu
};

enum class InputEventType {
    None = 0,
    TouchDown,
    TouchMove,
    TouchUp,
    KeyPress,
    KeyRelease,
    BluetoothHidKey,
    Quit
};

struct InputEvent {
    InputEventType type = InputEventType::None;
    int x = 0;
    int y = 0;
    int pointer_id = 0;
    KeyCode key = KeyCode::Unknown;
    uint16_t raw_code = 0;
    uint64_t timestamp_ms = 0;
};

class InputHAL {
public:
    virtual ~InputHAL() = default;

    // Wait up to timeout_ms for next event. Returns true if an event was written.
    virtual bool poll_event(InputEvent& out, int timeout_ms) = 0;

    // Rescan /dev/input or hotplugged Bluetooth HID devices.
    virtual void rescan_devices() = 0;

    virtual void set_rotation(int degrees) { (void)degrees; }
};

// Shared portrait touch coordinate transform for Kobo Libra Colour (Elan Touchscreen, rotate=1).
// Verified against real tome.log taps: raw_x in [0..1680] runs bottom->top, raw_y in [0..1264] runs right->left.
inline void transform_kobo_monza_touch(int raw_x, int raw_y,
                                       int min_x, int max_x,
                                       int min_y, int max_y,
                                       int width, int height,
                                       int rotation,
                                       int& out_x, int& out_y) {
    const int rx_span = (max_x > min_x) ? (max_x - min_x) : 1;
    const int ry_span = (max_y > min_y) ? (max_y - min_y) : 1;
    auto clamp_i = [](int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); };
    int scaled_x = clamp_i(((raw_x - min_x) * (height - 1)) / rx_span, 0, height - 1);
    int scaled_y = clamp_i(((raw_y - min_y) * (width - 1)) / ry_span, 0, width - 1);

    int nx = (width - 1) - scaled_y;
    int ny = (height - 1) - scaled_x;

    switch (rotation % 360) {
        case 90:
            out_x = height - 1 - ny;
            out_y = nx;
            break;
        case 180:
            out_x = width - 1 - nx;
            out_y = height - 1 - ny;
            break;
        case 270:
            out_x = ny;
            out_y = width - 1 - nx;
            break;
        default:
            out_x = nx;
            out_y = ny;
            break;
    }
}

}  // namespace tome::hal
