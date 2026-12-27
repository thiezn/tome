#ifdef TOME_HAS_KOBO_HAL

#include "hal/kobo/kobo_hal.hpp"

#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <vector>

namespace tome::hal::kobo {
namespace {

int run_cmd(const std::vector<std::string>& args) {
    if (args.empty()) return -1;
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (const auto& a : args) {
            argv.push_back(const_cast<char*>(a.c_str()));
        }
        argv.push_back(nullptr);
        execvp(argv[0], argv.data());
        _exit(127);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

bool path_exists(const std::string& p) {
    struct stat st{};
    return stat(p.c_str(), &st) == 0;
}

}  // namespace

KoboPowerWifi::KoboPowerWifi(int idle_timeout_sec)
    : idle_timeout_sec_(idle_timeout_sec > 0 ? idle_timeout_sec : 1) {
    wifi_iface_ = detect_wifi_iface();
}

std::string KoboPowerWifi::detect_wifi_iface() const {
    for (const char* iface : {"wlan0", "eth0"}) {
        if (path_exists(std::string("/sys/class/net/") + iface)) {
            return iface;
        }
    }
    return "wlan0";
}

bool KoboPowerWifi::enable_wifi_hw() {
    state_ = WifiState::Enabling;
    run_cmd({"rfkill", "unblock", "wifi"});
    if (run_cmd({"ip", "link", "set", wifi_iface_, "up"}) != 0) {
        state_ = WifiState::Error;
        return false;
    }
    run_cmd({"wpa_supplicant", "-B", "-i", wifi_iface_, "-c", "/etc/wpa_supplicant/wpa_supplicant.conf"});
    run_cmd({"dhcpcd", "-n", "-t", "10", wifi_iface_});
    state_ = WifiState::Connected;
    return true;
}

void KoboPowerWifi::disable_wifi_hw() {
    state_ = WifiState::Disabling;
    run_cmd({"killall", "-TERM", "dhcpcd"});
    run_cmd({"killall", "-TERM", "wpa_supplicant"});
    run_cmd({"ip", "link", "set", wifi_iface_, "down"});
    run_cmd({"rfkill", "block", "wifi"});
    state_ = WifiState::Off;
}

bool KoboPowerWifi::acquire_wifi() {
    ++refcount_;
    idle_timer_running_ = false;
    if (state_ == WifiState::Off || state_ == WifiState::Error) {
        return enable_wifi_hw();
    }
    return true;
}

void KoboPowerWifi::release_wifi() {
    if (refcount_ > 0) --refcount_;
    if (refcount_ == 0 && state_ != WifiState::Off) {
        idle_since_ms_ = last_now_ms_;
        idle_timer_running_ = true;
    }
}

void KoboPowerWifi::force_wifi_off() {
    refcount_ = 0;
    idle_timer_running_ = false;
    if (state_ != WifiState::Off) {
        disable_wifi_hw();
    }
}

void KoboPowerWifi::tick(uint64_t now_ms) {
    last_now_ms_ = now_ms;
    if (refcount_ == 0 && idle_timer_running_ && state_ != WifiState::Off) {
        if (now_ms >= idle_since_ms_ &&
            (now_ms - idle_since_ms_) >= static_cast<uint64_t>(idle_timeout_sec_) * 1000ULL) {
            idle_timer_running_ = false;
            disable_wifi_hw();
        }
    }
}

std::vector<WifiNetwork> KoboPowerWifi::scan_networks() {
    // Minimal stub: real parsing can query wpa_cli scan_results safely.
    if (state_ == WifiState::Off) return {};
    run_cmd({"wpa_cli", "-i", wifi_iface_, "scan"});
    return {};
}

bool KoboPowerWifi::connect(const std::string& ssid, const std::string& psk) {
    if (ssid.empty() || state_ == WifiState::Off) return false;
    // Write ephemeral wpa_supplicant config strictly in /tmp (not committed or world-readable).
    const std::string conf = "/tmp/tome_wpa.conf";
    std::ofstream out(conf, std::ios::trunc);
    if (!out) return false;
    out << "ctrl_interface=/var/run/wpa_supplicant\n"
        << "network={\n"
        << "  ssid=\"" << ssid << "\"\n";
    if (psk.empty()) {
        out << "  key_mgmt=NONE\n";
    } else {
        out << "  psk=\"" << psk << "\"\n";
    }
    out << "}\n";
    out.close();
    chmod(conf.c_str(), 0600);

    run_cmd({"killall", "-TERM", "wpa_supplicant"});
    if (run_cmd({"wpa_supplicant", "-B", "-i", wifi_iface_, "-c", conf}) != 0) {
        state_ = WifiState::Error;
        return false;
    }
    run_cmd({"dhcpcd", "-n", "-t", "10", wifi_iface_});
    state_ = WifiState::Connected;
    return true;
}

int KoboPowerWifi::battery_percent() const {
    for (const char* p : {
             "/sys/class/power_supply/bd71827_bat/capacity",
             "/sys/class/power_supply/mc13892_bat/capacity",
             "/sys/class/power_supply/battery/capacity",
             "/sys/class/power_supply/BAT0/capacity",
         }) {
        std::ifstream in(p);
        int cap = -1;
        if (in >> cap) return std::clamp(cap, 0, 100);
    }
    return 100;
}

bool KoboPowerWifi::is_charging() const {
    for (const char* p : {
             "/sys/class/power_supply/bd71827_bat/status",
             "/sys/class/power_supply/mc13892_bat/status",
             "/sys/class/power_supply/battery/status",
             "/sys/class/power_supply/BAT0/status",
         }) {
        std::ifstream in(p);
        std::string status;
        if (in >> status) {
            return status == "Charging" || status == "Full";
        }
    }
    return false;
}

bool KoboPowerWifi::enter_usbms(const std::string& device_node, const std::string& mount_point) {
    if (usbms_active_) return true;
    usb_device_node_ = device_node;
    usb_mount_point_ = mount_point;

    sync();
    // Try standard Linux USB mass storage gadget after safely unmounting onboard FAT32 partition.
    if (umount(mount_point.c_str()) == 0 || umount2(mount_point.c_str(), MNT_DETACH) == 0) {
        if (run_cmd({"modprobe", "g_file_storage", "file=" + device_node, "stall=0", "removable=1"}) == 0) {
            usbms_active_ = true;
            usb_mode_ = "USBMS";
            return true;
        }
        // Remount if gadget module is absent.
        mount(device_node.c_str(), mount_point.c_str(), "vfat", 0, nullptr);
    }

    // Fallback: enable adbd/MTP daemon if present on device.
    if (run_cmd({"adbd"}) == 0) {
        usbms_active_ = true;
        usb_mode_ = "ADB";
        return true;
    }
    return false;
}

bool KoboPowerWifi::suspend_to_ram() {
    // CRITICAL MT8113 safety: suspending while plugged into USB/AC hangs the kernel.
    if (is_charging()) {
        std::fprintf(stderr, "[KoboPower] skipping kernel suspend while charging; using software standby\n");
        return false;
    }
    for (const char* online_path : {
             "/sys/class/power_supply/bd71827_ac/online",
             "/sys/class/power_supply/usb/online",
         }) {
        std::ifstream in(online_path);
        int online = 0;
        if (in >> online && online != 0) {
            std::fprintf(stderr, "[KoboPower] external power online (%s); using software standby\n",
                         online_path);
            return false;
        }
    }

    force_wifi_off();
    {
        std::ofstream ext("/sys/power/state-extended");
        if (ext) ext << "1\n";
    }
    sync();
    usleep(400000);

    bool suspended = false;
    {
        std::ofstream st("/sys/power/state");
        if (st) {
            st << "mem\n";
            st.flush();
            suspended = static_cast<bool>(st);
        }
    }
    {
        std::ofstream ext("/sys/power/state-extended");
        if (ext) ext << "0\n";
    }
    return suspended;
}

bool KoboPowerWifi::exit_usbms() {
    if (!usbms_active_) return true;
    if (usb_mode_ == "USBMS") {
        run_cmd({"rmmod", "g_file_storage"});
        if (!usb_device_node_.empty() && !usb_mount_point_.empty()) {
            mount(usb_device_node_.c_str(), usb_mount_point_.c_str(), "vfat", 0, nullptr);
        }
    } else if (usb_mode_ == "ADB") {
        run_cmd({"killall", "-TERM", "adbd"});
    }
    usbms_active_ = false;
    usb_mode_ = "Off";
    return true;
}

}  // namespace tome::hal::kobo

#endif  // TOME_HAS_KOBO_HAL
