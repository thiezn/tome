#pragma once

#include "hal/bluetooth.hpp"
#include "hal/display.hpp"
#include "hal/frontlight.hpp"
#include "hal/input.hpp"
#include "hal/power_wifi.hpp"
#include "hal/ssh_service.hpp"

#include <deque>
#include <string>
#include <vector>

namespace tome::hal::mock {

class MockDisplay : public DisplayHAL {
public:
    MockDisplay(int w = kKoboLibraColourWidth, int h = kKoboLibraColourHeight,
                int dpi = kKoboLibraColourDpi);

    int width() const override { return width_; }
    int height() const override { return height_; }
    int dpi() const override { return dpi_; }

    uint32_t* framebuffer() override { return buffer_.data(); }
    const uint32_t* framebuffer() const override { return buffer_.data(); }

    bool dark_mode() const override { return dark_mode_; }
    void set_dark_mode(bool enabled) override;

    int rotation() const override { return rotation_; }
    void set_rotation(int degrees) override;

    int full_refresh_interval() const override { return full_refresh_interval_; }
    void set_full_refresh_interval(int turns) override {
        full_refresh_interval_ = turns > 0 ? turns : 1;
    }

    void clear(uint8_t gray) override;
    void flush(const Rect& region, RefreshMode mode) override;
    void draw_stylus_segment(int x0, int y0, int x1, int y1,
                             int thickness, uint32_t color) override;
    void on_resume() override {
        ++resume_count_;
        presented_valid_ = false;
    }
    int resume_count() const { return resume_count_; }

    RefreshStats refresh_stats() const override { return stats_; }

    // Presented pixels after dark-mode LUT inversion (matches physical panel).
    uint32_t presented_pixel(int x, int y) const;
    bool save_ppm(const std::string& path) const;
    bool save_pgm(const std::string& path) const;

protected:
    int phys_width_;
    int phys_height_;
    int width_;
    int height_;
    int dpi_;
    bool dark_mode_ = false;
    int rotation_ = 0;
    int full_refresh_interval_ = 8;
    int resume_count_ = 0;
    std::vector<uint32_t> buffer_;
    std::vector<uint32_t> presented_;
    bool presented_valid_ = false;
    RefreshStats stats_{};
};

class MockInput : public InputHAL {
public:
    void push_event(const InputEvent& ev);
    void push_tap(int x, int y, uint64_t down_ms = 0, uint64_t duration_ms = 40);
    void push_swipe(int x0, int y0, int x1, int y1, uint64_t start_ms = 0);
    void push_key(KeyCode key, bool bluetooth = false, uint16_t raw_code = 0);

    bool poll_event(InputEvent& out, int timeout_ms) override;
    void rescan_devices() override { ++rescan_count_; }
    void drain_events() override;
    int rescan_count() const { return rescan_count_; }
    int drain_count() const { return drain_count_; }
    std::size_t queued_count() const { return queue_.size(); }

private:
    std::deque<InputEvent> queue_;
    int rescan_count_ = 0;
    int drain_count_ = 0;
};

class MockFrontlight : public FrontlightHAL {
public:
    int brightness() const override { return brightness_; }
    void set_brightness(int pct) override;

    int warmth() const override { return warmth_; }
    void set_warmth(int pct) override;

    int brightness_pwm(int max_pwm = 255) const { return perceptual_pwm(brightness_, max_pwm); }
    int warmth_pwm(int max_pwm = 255) const { return perceptual_pwm(warmth_, max_pwm); }

private:
    int brightness_ = 40;
    int warmth_ = 30;
};

class MockPowerWifi : public PowerWifiHAL {
public:
    explicit MockPowerWifi(int idle_timeout_sec = 60);

    bool acquire_wifi() override;
    void release_wifi() override;
    int wifi_refcount() const override { return refcount_; }
    void force_wifi_off() override;

    int idle_timeout_sec() const override { return idle_timeout_sec_; }
    void set_idle_timeout_sec(int seconds) override {
        idle_timeout_sec_ = seconds > 0 ? seconds : 1;
    }

    void tick(uint64_t now_ms) override;
    void set_now_ms(uint64_t now_ms) { last_now_ms_ = now_ms; }

    WifiState wifi_state() const override { return state_; }
    std::string ip_address() const override {
        return (state_ == WifiState::Connected) ? "192.168.1.42" : "";
    }
    std::string connected_ssid() const override { return connected_ssid_; }
    std::vector<WifiNetwork> scan_networks() override;
    bool connect(const std::string& ssid, const std::string& psk) override;

    int battery_percent() const override { return battery_; }
    bool is_charging() const override { return charging_; }
    void set_battery(int pct, bool charging) {
        battery_ = pct;
        charging_ = charging;
    }

    bool enter_usbms(const std::string& device_node, const std::string& mount_point) override;
    bool exit_usbms() override;
    bool is_usbms_active() const override { return usbms_active_; }
    std::string usb_mode_label() const override { return usb_mode_; }

    void request_exit_to_nickel() override { exit_to_nickel_ = true; }
    void request_reboot() override { reboot_ = true; }
    void request_power_off() override { power_off_ = true; }
    bool should_exit_to_nickel() const override { return exit_to_nickel_; }
    bool should_reboot() const override { return reboot_; }
    bool should_power_off() const override { return power_off_; }
    void set_simulate_hw_suspend(bool on) { simulate_hw_suspend_ = on; }
    bool suspend_to_ram() override {
        ++suspend_count_;
        return simulate_hw_suspend_;
    }

    int suspend_count() const { return suspend_count_; }
    int wifi_enable_count() const { return enable_count_; }
    int wifi_disable_count() const { return disable_count_; }

private:
    WifiState state_ = WifiState::Off;
    int refcount_ = 0;
    int idle_timeout_sec_ = 60;
    uint64_t last_now_ms_ = 0;
    uint64_t idle_since_ms_ = 0;
    bool idle_timer_running_ = false;
    int enable_count_ = 0;
    int disable_count_ = 0;
    std::string connected_ssid_;

    int battery_ = 84;
    bool charging_ = false;

    bool usbms_active_ = false;
    std::string usb_mode_ = "Off";
    bool exit_to_nickel_ = false;
    bool reboot_ = false;
    bool power_off_ = false;
    bool simulate_hw_suspend_ = false;
    int suspend_count_ = 0;
};

class MockBluetooth : public BluetoothHAL {
public:
    MockBluetooth();

    bool is_powered() const override { return powered_; }
    bool set_powered(bool on) override;
    std::vector<BtDevice> scan(int timeout_sec = 5) override;
    bool pair_and_connect(const std::string& mac) override;
    bool disconnect(const std::string& mac) override;
    bool remove_device(const std::string& mac) override;
    std::vector<BtDevice> known_devices() const override { return devices_; }

private:
    bool powered_ = false;
    std::vector<BtDevice> devices_;
};

class MockSshService : public SshServiceHAL {
public:
    bool is_running() const override { return running_; }
    bool start() override {
        if (auth_mode_ == SshAuthMode::PasswordOnly && password_.empty()) return false;
        running_ = true;
        return true;
    }
    bool stop() override { running_ = false; return true; }

    int port() const override { return port_; }
    void set_port(int port) override { port_ = (port > 0 && port < 65536) ? port : 2222; }

    SshAuthMode auth_mode() const override { return auth_mode_; }
    void set_auth_mode(SshAuthMode mode) override { auth_mode_ = mode; }

    std::string password() const override { return password_; }
    void set_password(const std::string& password) override { password_ = password; }

    std::string local_ip() const override { return running_ ? "192.168.1.42" : ""; }
    int authorized_keys_count() const override { return auth_keys_; }
    void set_authorized_keys_count(int n) { auth_keys_ = n; }
    std::string status_detail() const override {
        return running_ ? ("dropbear running on :" + std::to_string(port_)) : "Stopped";
    }

private:
    bool running_ = false;
    int port_ = 2222;
    SshAuthMode auth_mode_ = SshAuthMode::KeyOnly;
    std::string password_;
    int auth_keys_ = 1;
};

}  // namespace tome::hal::mock
