#pragma once

#include "hal/bluetooth.hpp"
#include "hal/display.hpp"
#include "hal/frontlight.hpp"
#include "hal/gesture.hpp"
#include "hal/power_wifi.hpp"
#include "hal/ssh_service.hpp"
#include "library/database.hpp"
#include "render/font_manager.hpp"
#include "ui/components.hpp"

#include <array>
#include <functional>
#include <string>
#include <vector>

namespace tome::ui {

enum class SettingsTab {
    Display = 0,
    Connectivity = 1,
    Interface = 2
};

enum class SettingsRoute {
    Display,
    Connectivity,
    Wifi,
    Bluetooth,
    BluetoothController,
    BooksApi,
    BooksApiDomains,
    SshDaemon,
    NetworkAdvanced,
    Interface,
    CornerConfig,
    CornerActionPicker
};

struct NavEntry {
    SettingsRoute route = SettingsRoute::Display;
    std::string label;
    int current_page = 0;
    int param = 0;  // CornerSlot for CornerConfig/Picker; 0=Tap/1=Hold encoded via param2
    int param2 = 0;
};

struct SettingsCallbacks {
    std::function<void()> on_exit_to_library;
    std::function<void()> on_dismiss;
    std::function<void()> on_open_opds;
    std::function<void()> on_open_online_books;
    std::function<void()> on_books_api_login;
    std::function<void()> on_books_api_logout;
    std::function<void()> on_books_api_test_connection;
    std::function<void()> on_books_api_discover_domain;
    std::function<void(int delta)> on_step_brightness;
    std::function<void(int delta)> on_step_warmth;
    std::function<void(float pt)> on_set_font_size;
    std::function<void(render::FontFamily fam)> on_set_font_family;
    std::function<void(const std::string& name)> on_set_font_name;
    std::function<void(bool dark)> on_set_dark_mode;
    std::function<void(hal::OrientationLock lock)> on_set_orientation_lock;
    std::function<void(int deg, bool auto_rot)> on_set_rotation;
    std::function<void()> on_toggle_wifi_quick;
    std::function<void()> on_toggle_bt_quick;
    std::function<void()> on_bt_device_connected;
    std::function<void()> on_full_refresh;
    std::function<void()> on_toggle_usbms;
    std::function<void()> on_exit_to_nickel;
    std::function<void()> on_reboot_to_nickel;
    std::function<void()> on_power_off;
    std::function<void()> on_settings_changed;
    std::function<void(const std::string& msg)> on_toast;
    std::function<void(const std::string& msg)> on_busy_begin;
    std::function<void()> on_busy_end;
    std::function<float()> get_font_size_pt;
    std::function<render::FontFamily()> get_font_family;
    std::function<std::string()> get_font_name;
    std::function<hal::OrientationLock()> get_orientation_lock;
    std::function<int()> get_rotation_deg;
    std::function<bool()> get_auto_rotation;
};

struct SettingsState {
    int wifi_idle_timeout_sec = 60;
    std::string books_api_base_url = "https://thieznbooksapi.sk";
    std::string books_api_email;
    std::string books_api_password;
    std::string books_api_user_id;
    std::string books_api_user_key;
    std::string books_api_download_dir;
    std::string books_api_status_text = "Not checked (offline)";
    std::string books_api_quota_text;

    std::string net_hostname = "tome-kobo";
    bool net_static_ip_enabled = false;
    std::string net_static_ip = "192.168.1.50";
    std::string net_gateway = "192.168.1.1";
    std::string net_dns = "1.1.1.1";
    bool net_proxy_enabled = false;
    std::string net_proxy_url = "http://192.168.1.10:8080";

    std::array<hal::CornerAction, static_cast<std::size_t>(hal::Bt8BitDoButton::Count)>
        bt8bitdo_map{};
};

class SettingsView {
public:
    SettingsView(hal::DisplayHAL& display,
                 hal::FrontlightHAL& frontlight,
                 hal::PowerWifiHAL& power_wifi,
                 hal::BluetoothHAL& bluetooth,
                 hal::SshServiceHAL& ssh_service,
                 hal::GestureRecognizer& gestures,
                 library::Database& db,
                 render::FontManager& fonts);

    SettingsState& state() { return state_; }
    const SettingsState& state() const { return state_; }
    void init_default_bindings();

    void set_callbacks(SettingsCallbacks cbs) { cbs_ = std::move(cbs); }
    void set_overlay_mode(bool overlay) { overlay_mode_ = overlay; }
    bool overlay_mode() const { return overlay_mode_; }

    int overlay_height(int total_h) const {
        return overlay_mode_ ? (total_h * 82) / 100 : total_h;
    }

    void open(SettingsTab tab = SettingsTab::Display);
    void switch_tab(SettingsTab tab);
    void push_route(SettingsRoute route, const std::string& label, int param = 0, int param2 = 0);
    void pop_to_crumb(std::size_t index);

    SettingsRoute current_route() const;
    int current_page() const;
    void set_current_page(int page);
    const std::vector<NavEntry>& nav_stack() const { return nav_stack_; }
    std::size_t nav_depth() const { return nav_stack_.size(); }
    bool bt_test_mode() const { return bt_test_mode_; }
    bool keyboard_open() const { return keyboard_.open; }
    hal::Bt8BitDoButton selected_bt_button() const { return selected_bt_btn_; }
    hal::Bt8BitDoButton last_pressed_bt_button() const { return last_bt_btn_; }

    void render(render::Canvas& c, int screen_w, int screen_h);
    // Returns true if the tap was consumed (including dismiss on exposed reading area).
    bool handle_tap(int x, int y, int screen_w, int screen_h);
    // Returns true if SettingsView consumed the Bluetooth HID event (Test Mode).
    bool handle_bt_hid_event(uint16_t raw_code, hal::KeyCode mapped_key);

    // Inspection helpers for automated tests
    const hal::Rect* find_hit_tag(const std::string& tag) const { return hits_.find_tag(tag); }
    const HitRegistry& hit_registry() const { return hits_; }

    static const std::vector<hal::CornerAction>& selectable_actions();

private:
    void render_top_bar(render::Canvas& c, const hal::Rect& bar, float scale);
    void render_content(render::Canvas& c, const hal::Rect& body, float scale);

    void render_display_tab(render::Canvas& c, const hal::Rect& body, float scale);
    void render_connectivity_tab(render::Canvas& c, const hal::Rect& body, float scale);
    void render_wifi_submenu(render::Canvas& c, const hal::Rect& body, float scale);
    void render_bluetooth_submenu(render::Canvas& c, const hal::Rect& body, float scale);
    void render_8bitdo_submenu(render::Canvas& c, const hal::Rect& body, float scale);
    void render_books_api_submenu(render::Canvas& c, const hal::Rect& body, float scale);
    void render_books_api_domains_submenu(render::Canvas& c, const hal::Rect& body, float scale);
    void render_ssh_submenu(render::Canvas& c, const hal::Rect& body, float scale);
    void render_network_advanced_submenu(render::Canvas& c, const hal::Rect& body, float scale);
    void render_interface_tab(render::Canvas& c, const hal::Rect& body, float scale);
    void render_corner_config(render::Canvas& c, const hal::Rect& body, float scale);
    void render_corner_action_picker(render::Canvas& c, const hal::Rect& body, float scale);

    void refresh_wifi_list();
    void refresh_bt_list(bool do_scan = false);
    int timeout_step_index() const;
    void set_timeout_from_step(int idx);
    void notify_changed();
    void toast(const std::string& msg);

    hal::DisplayHAL& display_;
    hal::FrontlightHAL& frontlight_;
    hal::PowerWifiHAL& power_wifi_;
    hal::BluetoothHAL& bluetooth_;
    hal::SshServiceHAL& ssh_service_;
    hal::GestureRecognizer& gestures_;
    library::Database& db_;
    render::FontManager& fonts_;

    Palette pal_{};
    HitRegistry hits_{};
    SettingsCallbacks cbs_{};
    SettingsState state_{};
    KeyboardState keyboard_{};

    bool overlay_mode_ = false;
    SettingsTab active_tab_ = SettingsTab::Display;
    std::vector<NavEntry> nav_stack_;

    std::vector<hal::WifiNetwork> scanned_wifi_;
    std::vector<hal::BtDevice> bt_devices_;
    bool bt_test_mode_ = false;
    uint16_t last_bt_raw_code_ = 0;
    std::string last_bt_label_ = "Press any button on your 8BitDo Micro...";
    hal::Bt8BitDoButton selected_bt_btn_ = hal::Bt8BitDoButton::A;
    hal::Bt8BitDoButton last_bt_btn_ = hal::Bt8BitDoButton::Count;
    int bt_action_page_ = 0;
};

}  // namespace tome::ui
