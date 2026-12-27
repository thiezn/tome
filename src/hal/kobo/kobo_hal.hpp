#pragma once

#ifdef TOME_HAS_KOBO_HAL

#include "hal/bluetooth.hpp"
#include "hal/display.hpp"
#include "hal/frontlight.hpp"
#include "hal/input.hpp"
#include "hal/power_wifi.hpp"
#include "hal/ssh_service.hpp"

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace tome::hal::kobo {

class KoboDisplay : public DisplayHAL {
public:
    KoboDisplay(const std::string& fb_path = "/dev/fb0", int full_refresh_interval = 8);
    ~KoboDisplay() override;

    bool init();

    int width() const override { return width_; }
    int height() const override { return height_; }
    int dpi() const override { return dpi_; }

    uint32_t* framebuffer() override { return canvas_.data(); }
    const uint32_t* framebuffer() const override { return canvas_.data(); }

    bool dark_mode() const override { return dark_mode_; }
    void set_dark_mode(bool enabled) override;

    int rotation() const override { return rotation_; }
    void set_rotation(int degrees) override;
    int fb_rotate() const override { return fb_rotate_; }
    void on_resume() override;

    int full_refresh_interval() const override { return full_refresh_interval_; }
    void set_full_refresh_interval(int turns) override {
        full_refresh_interval_ = turns > 0 ? turns : 1;
    }

    void clear(uint8_t gray) override;
    void flush(const Rect& region, RefreshMode mode) override;
    void draw_stylus_segment(int x0, int y0, int x1, int y1,
                             int thickness, uint32_t color) override;
    RefreshStats refresh_stats() const override { return stats_; }

private:
    uint32_t next_marker();
    void map_logical_to_physical(int lx, int ly, int& px, int& py) const;
    Rect logical_rect_to_physical(const Rect& r) const;
    void blit_region_to_fb(const Rect& r);
    void write_fb_pixel_raw(int lx, int ly, uint32_t eff_rgb);
    void send_epd_update(const Rect& r, RefreshMode mode);

    std::string fb_path_;
    int fd_ = -1;
    uint8_t* fb_map_ = nullptr;
    std::size_t fb_size_ = 0;
    uint32_t line_length_ = 0;
    uint32_t bpp_ = 32;
    uint32_t yoffset_ = 0;
    bool is_hwtcon_ = false;
    bool ioctl_error_logged_ = false;
    int phys_width_ = kKoboLibraColourWidth;
    int phys_height_ = kKoboLibraColourHeight;
    int width_ = kKoboLibraColourWidth;
    int height_ = kKoboLibraColourHeight;
    int dpi_ = kKoboLibraColourDpi;
    bool dark_mode_ = false;
    int rotation_ = 0;
    int fb_rotate_ = 1;
    int full_refresh_interval_ = 8;
    uint32_t update_marker_ = 1;
    uint32_t last_submitted_marker_ = 0;
    std::vector<uint32_t> canvas_;
    std::vector<uint32_t> prev_presented_;
    bool prev_valid_ = false;
    RefreshStats stats_{};
};

class KoboInput : public InputHAL {
public:
    KoboInput(int width = kKoboLibraColourWidth, int height = kKoboLibraColourHeight,
              int rotation = 0);
    ~KoboInput() override;

    bool init();
    bool poll_event(InputEvent& out, int timeout_ms) override;
    void rescan_devices() override;
    void drain_events() override;
    void set_rotation(int degrees) override {
        int r = ((degrees % 360) + 360) % 360;
        rotation_ = (r == 90 || r == 180 || r == 270) ? r : 0;
    }
    void set_fb_rotate(int fb_rotate) override { fb_rotate_ = fb_rotate & 3; }

private:
    struct InputDevice {
        int fd = -1;
        std::string path;
        std::string name;
        bool grabbed = false;
        bool is_touch = false;
        bool is_stylus = false;
        bool is_bt_hid = false;
        bool is_accel = false;
        bool uses_tracking_id = false;
        bool uses_btn_touch = false;
        int current_slot = 0;
        int mt_tool_type = 0;  // 0=finger, 1=pen, 2=palm
        int min_x = 0;
        int max_x = 1264;
        int min_y = 0;
        int max_y = 1680;
        int max_pressure = 1024;
        int cur_x = 0;
        int cur_y = 0;
        int cur_pressure = 0;
        bool pen_in_range = false;
        bool pen_is_eraser = false;
        bool touch_down = false;
        bool pending_down = false;
        bool pending_up = false;
        bool pending_move = false;
        bool saw_contact_in_frame = false;
        bool saw_mt_sync = false;
        bool saw_position_in_frame = false;
        int debug_events_logged = 0;
    };

    void close_all();
    void close_device_at(std::size_t idx);
    void open_device(const std::string& path);
    void transform_touch(int raw_x, int raw_y, const InputDevice& dev, int& out_x, int& out_y) const;
    KeyCode map_physical_key(uint16_t code) const;

    int width_;
    int height_;
    int rotation_;
    int fb_rotate_ = 1;
    int epoll_fd_ = -1;
    int inotify_fd_ = -1;
    PalmRejectionFilter palm_filter_{};
    std::vector<InputDevice> devices_;
    std::deque<InputEvent> pending_events_;
};

class KoboFrontlight : public FrontlightHAL {
public:
    KoboFrontlight();
    bool init();

    int brightness() const override { return brightness_; }
    void set_brightness(int pct) override;

    int warmth() const override { return warmth_; }
    void set_warmth(int pct) override;

private:
    bool write_sysfs_int(const std::string& path, int value);
    int read_sysfs_int(const std::string& path, int fallback);

    std::string bright_path_;
    std::string bright_max_path_;
    std::string warm_path_;
    std::string warm_max_path_;
    int bright_max_ = 255;
    int warm_max_ = 255;
    bool bright_direct_ = false;
    bool warm_inverted_ = false;
    int brightness_ = 35;
    int warmth_ = 20;
};

class KoboPowerWifi : public PowerWifiHAL {
public:
    explicit KoboPowerWifi(int idle_timeout_sec = 60);

    bool acquire_wifi() override;
    void release_wifi() override;
    int wifi_refcount() const override { return refcount_; }
    void force_wifi_off() override;

    int idle_timeout_sec() const override { return idle_timeout_sec_; }
    void set_idle_timeout_sec(int seconds) override {
        idle_timeout_sec_ = seconds > 0 ? seconds : 1;
    }

    void tick(uint64_t now_ms) override;

    WifiState wifi_state() const override { return state_; }
    std::string ip_address() const override;
    std::string connected_ssid() const override;
    std::vector<WifiNetwork> scan_networks() override;
    bool connect(const std::string& ssid, const std::string& psk) override;

    int battery_percent() const override;
    bool is_charging() const override;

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
    bool suspend_to_ram() override;

private:
    bool enable_wifi_hw();
    void disable_wifi_hw();
    std::string detect_wifi_iface() const;

    WifiState state_ = WifiState::Off;
    int refcount_ = 0;
    int idle_timeout_sec_ = 60;
    uint64_t last_now_ms_ = 0;
    uint64_t idle_since_ms_ = 0;
    bool idle_timer_running_ = false;
    std::string wifi_iface_;
    std::string connected_ssid_;

    bool usbms_active_ = false;
    std::string usb_device_node_;
    std::string usb_mount_point_;
    std::string usb_mode_ = "Off";

    bool exit_to_nickel_ = false;
    bool reboot_ = false;
    bool power_off_ = false;
};

class KoboBluetooth : public BluetoothHAL {
public:
    bool is_powered() const override;
    bool set_powered(bool on) override;
    std::vector<BtDevice> scan(int timeout_sec = 5) override;
    bool pair_and_connect(const std::string& mac) override;
    bool disconnect(const std::string& mac) override;
    bool remove_device(const std::string& mac) override;
    std::vector<BtDevice> known_devices() const override;

private:
    mutable bool cached_powered_ = false;
    mutable uint64_t cached_powered_ms_ = 0;
};

class KoboSshService : public SshServiceHAL {
public:
    bool is_running() const override;
    bool start() override;
    bool stop() override;

    int port() const override { return port_; }
    void set_port(int port) override { port_ = (port > 0 && port < 65536) ? port : 2222; }

    SshAuthMode auth_mode() const override { return auth_mode_; }
    void set_auth_mode(SshAuthMode mode) override { auth_mode_ = mode; }

    std::string password() const override { return password_; }
    void set_password(const std::string& password) override { password_ = password; }

    std::string local_ip() const override;
    int authorized_keys_count() const override;
    std::string status_detail() const override;

private:
    std::string find_dropbear_binary() const;
    bool ensure_host_key() const;
    bool apply_password(const std::string& password) const;

    int port_ = 2222;
    SshAuthMode auth_mode_ = SshAuthMode::KeyOnly;
    std::string password_;
    int daemon_pid_ = -1;
};

}  // namespace tome::hal::kobo

#endif  // TOME_HAS_KOBO_HAL
