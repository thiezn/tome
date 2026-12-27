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
    StylusDown,
    StylusMove,
    StylusUp,
    KeyPress,
    KeyRelease,
    BluetoothHidKey,
    OrientationChanged,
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
    int pressure = 0;
    bool is_eraser = false;
    int orientation_deg = 0;
};

// Pure palm-rejection state machine for Kobo Stylus 2 + capacitive touchscreen.
// Suppresses MT_TOOL_FINGER events while BTN_TOOL_PEN / BTN_TOOL_RUBBER is active
// or during a short post-lift cooldown window, and always suppresses MT_TOOL_PALM (2).
struct PalmRejectionFilter {
    bool pen_in_range = false;
    uint64_t last_pen_ms = 0;
    uint64_t cooldown_ms = 250;

    void on_pen_event(uint64_t now_ms, bool in_range) {
        pen_in_range = in_range;
        last_pen_ms = now_ms;
    }

    bool should_suppress_finger(uint64_t now_ms, int mt_tool_type = 0) const {
        if (mt_tool_type == 2) return true;  // MT_TOOL_PALM
        if (pen_in_range) return true;
        if (last_pen_ms > 0 && now_ms >= last_pen_ms && (now_ms - last_pen_ms) < cooldown_ms) {
            return true;
        }
        return false;
    }

    void reset() {
        pen_in_range = false;
        last_pen_ms = 0;
    }
};

class InputHAL {
public:
    virtual ~InputHAL() = default;

    // Wait up to timeout_ms for next event. Returns true if an event was written.
    virtual bool poll_event(InputEvent& out, int timeout_ms) = 0;

    // Rescan /dev/input or hotplugged Bluetooth HID devices.
    virtual void rescan_devices() = 0;

    // Discard any queued input events accumulated while the UI was busy/blocked.
    virtual void drain_events() {
        InputEvent junk;
        while (poll_event(junk, 0)) {}
    }

    virtual void set_rotation(int degrees) { (void)degrees; }
    virtual void set_fb_rotate(int fb_rotate) { (void)fb_rotate; }
};

// Shared logical -> physical framebuffer coordinate mapping for Kobo displays.
// Used by KoboDisplay and CTest to algebraically verify touch/display bijection.
inline void map_logical_to_physical_coords(int lx, int ly,
                                           int phys_w, int phys_h,
                                           int app_rotation,
                                           int& px, int& py) {
    int r = ((app_rotation % 360) + 360) % 360;
    switch (r) {
        case 90:
            px = ly;
            py = phys_h - 1 - lx;
            break;
        case 180:
            px = phys_w - 1 - lx;
            py = phys_h - 1 - ly;
            break;
        case 270:
            px = phys_w - 1 - ly;
            py = lx;
            break;
        default:
            px = lx;
            py = ly;
            break;
    }
}

// Shared accelerometer EV_MSC:MSC_RAW orientation mapping for Kobo (kx122 / mma8x5x).
// Values match Linux drivers/input/touchscreen/kx122.c and drivers/hwmon/mma8x5x.c.
inline bool map_kobo_accel_msc_raw(int value, int& out_deg) {
    switch (value) {
        case 0x18:  // MSC_RAW_GSENSOR_PORTRAIT_UP
            out_deg = 0;
            return true;
        case 0x19:  // MSC_RAW_GSENSOR_LANDSCAPE_RIGHT
            out_deg = 90;
            return true;
        case 0x17:  // MSC_RAW_GSENSOR_PORTRAIT_DOWN
            out_deg = 180;
            return true;
        case 0x1a:  // MSC_RAW_GSENSOR_LANDSCAPE_LEFT
            out_deg = 270;
            return true;
        default:
            return false;
    }
}

// Shared touch coordinate transform for Kobo Libra Colour (Elan Touchscreen, raw x=[0..1680], y=[0..1264]).
// KoboMonza has touch_switch_xy=true, touch_mirrored_x=false, touch_mirrored_y=true (det=+1).
// Verified against KOReader device.lua (adjustABS_SwitchAxesAndMirrorY) and real tome.log taps for
// both fb_rotate=1 (21:21:56) and fb_rotate=3 (22:12:48).
// First maps raw sensor coordinates -> physical framebuffer coordinates (phys_w x phys_h) using kernel
// vinfo.rotate (fb_rotate: 0,1,2,3), then applies Tome's software app_rotation as the exact inverse of
// map_logical_to_physical_coords().
inline void transform_kobo_monza_touch(int raw_x, int raw_y,
                                       int min_x, int max_x,
                                       int min_y, int max_y,
                                       int width, int height,
                                       int app_rotation,
                                       int& out_x, int& out_y,
                                       int fb_rotate = 1) {
    const int rx_span = (max_x > min_x) ? (max_x - min_x) : 1;
    const int ry_span = (max_y > min_y) ? (max_y - min_y) : 1;
    auto clamp_i = [](int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); };

    int ar = ((app_rotation % 360) + 360) % 360;
    int phys_w = (ar == 90 || ar == 270) ? height : width;
    int phys_h = (ar == 90 || ar == 270) ? width : height;

    int nx = 0;
    int ny = 0;
    switch (fb_rotate & 3) {
        case 0: {
            // Landscape 0° (phys_w=1680, phys_h=1264)
            int sx = clamp_i(((raw_x - min_x) * (phys_w - 1)) / rx_span, 0, phys_w - 1);
            int sy = clamp_i(((raw_y - min_y) * (phys_h - 1)) / ry_span, 0, phys_h - 1);
            nx = (phys_w - 1) - sx;
            ny = (phys_h - 1) - sy;
            break;
        }
        case 2: {
            // Landscape 180° (phys_w=1680, phys_h=1264)
            int sx = clamp_i(((raw_x - min_x) * (phys_w - 1)) / rx_span, 0, phys_w - 1);
            int sy = clamp_i(((raw_y - min_y) * (phys_h - 1)) / ry_span, 0, phys_h - 1);
            nx = sx;
            ny = sy;
            break;
        }
        case 3: {
            // Portrait CCW (180° opposite of fb_rotate=1, verified against 22:12:48 tome.log)
            int sx = clamp_i(((raw_x - min_x) * (phys_h - 1)) / rx_span, 0, phys_h - 1);
            int sy = clamp_i(((raw_y - min_y) * (phys_w - 1)) / ry_span, 0, phys_w - 1);
            nx = (phys_w - 1) - sy;
            ny = sx;
            break;
        }
        case 1:
        default: {
            // Portrait CW (verified against 21:21:56 tome.log & KOReader KoboMonza)
            int sx = clamp_i(((raw_x - min_x) * (phys_h - 1)) / rx_span, 0, phys_h - 1);
            int sy = clamp_i(((raw_y - min_y) * (phys_w - 1)) / ry_span, 0, phys_w - 1);
            nx = sy;
            ny = (phys_h - 1) - sx;
            break;
        }
    }

    // Apply exact inverse of map_logical_to_physical_coords().
    switch (ar) {
        case 90:
            out_x = (phys_h - 1) - ny;
            out_y = nx;
            break;
        case 180:
            out_x = (phys_w - 1) - nx;
            out_y = (phys_h - 1) - ny;
            break;
        case 270:
            out_x = ny;
            out_y = (phys_w - 1) - nx;
            break;
        default:
            out_x = nx;
            out_y = ny;
            break;
    }
}

// Shared physical button mapping for Kobo Libra Colour across screen rotations.
// Linux keycodes: KEY_F23=193 (top button), KEY_F24=194 (bottom button),
// KEY_PAGEUP=104, KEY_PAGEDOWN=109, KEY_LEFT=105, KEY_RIGHT=106,
// KEY_HOME=102, KEY_POWER=116, KEY_MENU=139, KEY_BACK=158,
// KEY_VOLUMEUP=115, KEY_VOLUMEDOWN=114.
inline KeyCode map_kobo_physical_key(uint16_t code, int rotation, int fb_rotate = 1) {
    int fb_deg = (((fb_rotate & 3) - 1 + 4) % 4) * 90;
    int r = (fb_deg + ((rotation % 360) + 360) % 360) % 360;
    bool swap_page_buttons = (r == 90 || r == 180);
    switch (code) {
        case 194:  // KEY_F24: Kobo Libra Colour bottom button (RPgFwd / Next at 0/270)
            return swap_page_buttons ? KeyCode::PagePrev : KeyCode::PageNext;
        case 193:  // KEY_F23: Kobo Libra Colour top button (RPgBack / Prev at 0/270)
            return swap_page_buttons ? KeyCode::PageNext : KeyCode::PagePrev;
        case 109:  // KEY_PAGEDOWN
        case 106:  // KEY_RIGHT
            return KeyCode::PageNext;
        case 104:  // KEY_PAGEUP
        case 105:  // KEY_LEFT
            return KeyCode::PagePrev;
        case 116:  // KEY_POWER
            return KeyCode::Power;
        case 102:  // KEY_HOME
            return KeyCode::Home;
        case 158:  // KEY_BACK
            return KeyCode::Back;
        case 139:  // KEY_MENU
            return KeyCode::Menu;
        case 115:  // KEY_VOLUMEUP
            return KeyCode::VolumeUp;
        case 114:  // KEY_VOLUMEDOWN
            return KeyCode::VolumeDown;
        default:
            return KeyCode::Unknown;
    }
}

}  // namespace tome::hal
