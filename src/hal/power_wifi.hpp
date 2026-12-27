#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tome::hal {

enum class WifiState {
    Off = 0,
    Enabling,
    Connected,
    Disabling,
    Error
};

struct WifiNetwork {
    std::string ssid;
    int signal_dbm = -70;
    bool secured = true;
};

struct WifiGuard;

class PowerWifiHAL {
public:
    virtual ~PowerWifiHAL() = default;

    // Reference-counted on-demand Wi-Fi control (off by default).
    virtual bool acquire_wifi() = 0;
    virtual void release_wifi() = 0;
    virtual int wifi_refcount() const = 0;
    virtual void force_wifi_off() = 0;

    virtual int idle_timeout_sec() const = 0;
    virtual void set_idle_timeout_sec(int seconds) = 0;

    // Called periodically with monotonic clock ms; disables Wi-Fi once idle timeout expires.
    virtual void tick(uint64_t now_ms) = 0;

    virtual WifiState wifi_state() const = 0;
    virtual std::string ip_address() const { return ""; }
    virtual std::string connected_ssid() const { return ""; }
    virtual std::vector<WifiNetwork> scan_networks() = 0;
    virtual bool connect(const std::string& ssid, const std::string& psk) = 0;

    // Power / Battery
    virtual int battery_percent() const = 0;
    virtual bool is_charging() const = 0;

    // USB Mass Storage (with optional MTP/ADB fallback when gadget is unavailable)
    virtual bool enter_usbms(const std::string& device_node, const std::string& mount_point) = 0;
    virtual bool exit_usbms() = 0;
    virtual bool is_usbms_active() const = 0;
    virtual std::string usb_mode_label() const { return is_usbms_active() ? "USBMS" : "Off"; }

    // System lifecycle requests
    virtual void request_exit_to_nickel() = 0;
    virtual void request_reboot() = 0;
    virtual void request_power_off() = 0;
    virtual bool should_exit_to_nickel() const = 0;
    virtual bool should_reboot() const = 0;
    virtual bool should_power_off() const = 0;

    // Hardware suspend-to-RAM. Returns true if OS suspended and has now resumed,
    // false if software standby should be used instead (e.g. plugged into USB on MTK).
    virtual bool suspend_to_ram() { return false; }
};

struct WifiGuard {
    PowerWifiHAL& hal;
    bool active = false;

    explicit WifiGuard(PowerWifiHAL& h) : hal(h), active(hal.acquire_wifi()) {}
    ~WifiGuard() {
        if (active) hal.release_wifi();
    }

    WifiGuard(const WifiGuard&) = delete;
    WifiGuard& operator=(const WifiGuard&) = delete;
};

}  // namespace tome::hal
