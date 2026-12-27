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
};

}  // namespace tome::hal
