#include "hal/mock/mock_hal.hpp"

#include <algorithm>
#include <fstream>

namespace tome::hal::mock {

MockDisplay::MockDisplay(int w, int h, int dpi)
    : phys_width_(w),
      phys_height_(h),
      width_(w),
      height_(h),
      dpi_(dpi),
      buffer_(static_cast<std::size_t>(w) * h, 0x00FFFFFFu),
      presented_(static_cast<std::size_t>(w) * h, 0x00FFFFFFu) {}

void MockDisplay::set_rotation(int degrees) {
    int r = ((degrees % 360) + 360) % 360;
    rotation_ = (r == 90 || r == 180 || r == 270) ? r : 0;
    int new_w = (rotation_ == 90 || rotation_ == 270) ? phys_height_ : phys_width_;
    int new_h = (rotation_ == 90 || rotation_ == 270) ? phys_width_ : phys_height_;
    if (new_w != width_ || new_h != height_) {
        width_ = new_w;
        height_ = new_h;
        buffer_.assign(static_cast<std::size_t>(width_) * height_, 0x00FFFFFFu);
        presented_.assign(static_cast<std::size_t>(width_) * height_, 0x00FFFFFFu);
    }
}

void MockDisplay::set_dark_mode(bool enabled) {
    if (dark_mode_ == enabled) return;
    dark_mode_ = enabled;
    flush_full(RefreshMode::FullCleanup);
}

void MockDisplay::clear(uint8_t gray) {
    uint32_t px = (static_cast<uint32_t>(gray) << 16) |
                  (static_cast<uint32_t>(gray) << 8) |
                  static_cast<uint32_t>(gray);
    std::fill(buffer_.begin(), buffer_.end(), px);
}

void MockDisplay::flush(const Rect& region, RefreshMode mode) {
    Rect clipped = region.intersected({0, 0, width_, height_});
    if (clipped.empty()) return;

    RefreshMode effective = mode;
    if (mode == RefreshMode::StandardText) {
        if (stats_.turns_since_full + 1 >= static_cast<uint64_t>(full_refresh_interval_)) {
            effective = RefreshMode::FullCleanup;
        }
    }

    for (int y = clipped.y; y < clipped.y + clipped.h; ++y) {
        const std::size_t row = static_cast<std::size_t>(y) * width_;
        for (int x = clipped.x; x < clipped.x + clipped.w; ++x) {
            uint32_t px = buffer_[row + x] & 0x00FFFFFFu;
            if (dark_mode_) {
                px = (~px) & 0x00FFFFFFu;
            }
            presented_[row + x] = px;
        }
    }

    if (effective == RefreshMode::FullCleanup) {
        ++stats_.full_refreshes;
        stats_.turns_since_full = 0;
    } else if (effective == RefreshMode::FastMono) {
        ++stats_.fast_refreshes;
        ++stats_.partial_refreshes;
    } else {
        ++stats_.partial_refreshes;
        ++stats_.turns_since_full;
    }
    stats_.last_mode = effective;
    stats_.last_region = clipped;
}

uint32_t MockDisplay::presented_pixel(int x, int y) const {
    if (x < 0 || y < 0 || x >= width_ || y >= height_) return 0;
    return presented_[static_cast<std::size_t>(y) * width_ + x];
}

bool MockDisplay::save_ppm(const std::string& path) const {
    std::ofstream out(path, std::ios::binary);
    if (!out) return false;
    out << "P6\n" << width_ << " " << height_ << "\n255\n";
    for (uint32_t px : presented_) {
        char rgb[3] = {
            static_cast<char>((px >> 16) & 0xFFu),
            static_cast<char>((px >> 8) & 0xFFu),
            static_cast<char>(px & 0xFFu),
        };
        out.write(rgb, 3);
    }
    return static_cast<bool>(out);
}

bool MockDisplay::save_pgm(const std::string& path) const {
    std::ofstream out(path, std::ios::binary);
    if (!out) return false;
    out << "P5\n" << width_ << " " << height_ << "\n255\n";
    for (uint32_t px : presented_) {
        uint8_t r = static_cast<uint8_t>((px >> 16) & 0xFFu);
        uint8_t g = static_cast<uint8_t>((px >> 8) & 0xFFu);
        uint8_t b = static_cast<uint8_t>(px & 0xFFu);
        uint8_t gray = static_cast<uint8_t>((r * 77u + g * 150u + b * 29u) >> 8);
        out.put(static_cast<char>(gray));
    }
    return static_cast<bool>(out);
}

void MockInput::push_event(const InputEvent& ev) { queue_.push_back(ev); }

void MockInput::push_tap(int x, int y, uint64_t down_ms, uint64_t duration_ms) {
    InputEvent down;
    down.type = InputEventType::TouchDown;
    down.x = x;
    down.y = y;
    down.timestamp_ms = down_ms;
    queue_.push_back(down);

    InputEvent up;
    up.type = InputEventType::TouchUp;
    up.x = x;
    up.y = y;
    up.timestamp_ms = down_ms + duration_ms;
    queue_.push_back(up);
}

void MockInput::push_swipe(int x0, int y0, int x1, int y1, uint64_t start_ms) {
    InputEvent down;
    down.type = InputEventType::TouchDown;
    down.x = x0;
    down.y = y0;
    down.timestamp_ms = start_ms;
    queue_.push_back(down);

    InputEvent move;
    move.type = InputEventType::TouchMove;
    move.x = (x0 + x1) / 2;
    move.y = (y0 + y1) / 2;
    move.timestamp_ms = start_ms + 60;
    queue_.push_back(move);

    InputEvent up;
    up.type = InputEventType::TouchUp;
    up.x = x1;
    up.y = y1;
    up.timestamp_ms = start_ms + 120;
    queue_.push_back(up);
}

void MockInput::push_key(KeyCode key, bool bluetooth, uint16_t raw_code) {
    InputEvent ev;
    ev.type = bluetooth ? InputEventType::BluetoothHidKey : InputEventType::KeyPress;
    ev.key = key;
    ev.raw_code = raw_code;
    queue_.push_back(ev);
}

bool MockInput::poll_event(InputEvent& out, int /*timeout_ms*/) {
    if (queue_.empty()) return false;
    out = queue_.front();
    queue_.pop_front();
    return true;
}

void MockInput::drain_events() {
    ++drain_count_;
    std::deque<InputEvent> kept;
    for (const auto& ev : queue_) {
        if (ev.type == InputEventType::Quit) kept.push_back(ev);
    }
    queue_.swap(kept);
}

void MockFrontlight::set_brightness(int pct) { brightness_ = std::clamp(pct, 0, 100); }

void MockFrontlight::set_warmth(int pct) { warmth_ = std::clamp(pct, 0, 100); }

MockPowerWifi::MockPowerWifi(int idle_timeout_sec)
    : idle_timeout_sec_(idle_timeout_sec > 0 ? idle_timeout_sec : 1) {}

bool MockPowerWifi::acquire_wifi() {
    ++refcount_;
    idle_timer_running_ = false;
    if (state_ == WifiState::Off) {
        state_ = WifiState::Connected;
        ++enable_count_;
    }
    return true;
}

void MockPowerWifi::release_wifi() {
    if (refcount_ > 0) --refcount_;
    if (refcount_ == 0 && state_ != WifiState::Off) {
        idle_since_ms_ = last_now_ms_;
        idle_timer_running_ = true;
    }
}

void MockPowerWifi::force_wifi_off() {
    refcount_ = 0;
    idle_timer_running_ = false;
    if (state_ != WifiState::Off) {
        state_ = WifiState::Off;
        connected_ssid_.clear();
        ++disable_count_;
    }
}

void MockPowerWifi::tick(uint64_t now_ms) {
    last_now_ms_ = now_ms;
    if (refcount_ == 0 && idle_timer_running_ && state_ != WifiState::Off) {
        if (now_ms >= idle_since_ms_ &&
            (now_ms - idle_since_ms_) >= static_cast<uint64_t>(idle_timeout_sec_) * 1000ULL) {
            state_ = WifiState::Off;
            idle_timer_running_ = false;
            connected_ssid_.clear();
            ++disable_count_;
        }
    }
}

std::vector<WifiNetwork> MockPowerWifi::scan_networks() {
    if (state_ == WifiState::Off) return {};
    return {
        {"HomeNetwork-5G", -48, true},
        {"LibraryGuest", -66, false},
        {"StudioMesh-2.4G", -55, true},
        {"CafeEspresso", -71, true},
        {"NeighborWiFi", -78, true},
        {"KoboLab-Dev", -60, true},
        {"AirportFree", -83, false},
    };
}

bool MockPowerWifi::connect(const std::string& ssid, const std::string& /*psk*/) {
    if (state_ == WifiState::Off) return false;
    connected_ssid_ = ssid;
    state_ = WifiState::Connected;
    return true;
}

bool MockPowerWifi::enter_usbms(const std::string& device_node, const std::string& mount_point) {
    if (device_node.empty() || mount_point.empty()) return false;
    usbms_active_ = true;
    usb_mode_ = "USBMS";
    return true;
}

bool MockPowerWifi::exit_usbms() {
    if (!usbms_active_) return true;
    usbms_active_ = false;
    usb_mode_ = "Off";
    return true;
}

MockBluetooth::MockBluetooth() {
    devices_.push_back({"E4:17:D8:11:22:33", "8BitDo Micro gamepad", false, false, true});
}

bool MockBluetooth::set_powered(bool on) {
    powered_ = on;
    if (!on) {
        for (auto& d : devices_) d.connected = false;
    }
    return true;
}

std::vector<BtDevice> MockBluetooth::scan(int /*timeout_sec*/) {
    if (!powered_) return {};
    return devices_;
}

bool MockBluetooth::pair_and_connect(const std::string& mac) {
    if (!powered_) return false;
    for (auto& d : devices_) {
        if (d.mac == mac) {
            d.paired = true;
            d.connected = true;
            return true;
        }
    }
    return false;
}

bool MockBluetooth::disconnect(const std::string& mac) {
    for (auto& d : devices_) {
        if (d.mac == mac) {
            d.connected = false;
            return true;
        }
    }
    return false;
}

}  // namespace tome::hal::mock
