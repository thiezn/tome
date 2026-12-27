#ifdef TOME_HAS_KOBO_HAL

#include "hal/kobo/kobo_hal.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <vector>

namespace tome::hal::kobo {
namespace {

uint64_t monotonic_ms() {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

void redirect_stdin_devnull() {
    int devnull = open("/dev/null", O_RDONLY | O_CLOEXEC);
    if (devnull >= 0) {
        dup2(devnull, STDIN_FILENO);
        if (devnull > STDERR_FILENO) close(devnull);
    }
}

int run_cmd(const std::vector<std::string>& args, int timeout_ms = 5000) {
    if (args.empty()) return -1;
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        redirect_stdin_devnull();
        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (const auto& a : args) {
            argv.push_back(const_cast<char*>(a.c_str()));
        }
        argv.push_back(nullptr);
        execvp(argv[0], argv.data());
        _exit(127);
    }

    const uint64_t deadline = monotonic_ms() + static_cast<uint64_t>(std::max(100, timeout_ms));
    int status = 0;
    while (true) {
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid) {
            return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        }
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (monotonic_ms() >= deadline) {
            std::fprintf(stderr, "[KoboWifi] timeout (%dms): %s\n", timeout_ms, args[0].c_str());
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
            return -1;
        }
        usleep(20000);
    }
}

std::string run_cmd_capture(const std::vector<std::string>& args, int timeout_ms = 2000) {
    if (args.empty()) return {};
    int pipefd[2];
    if (pipe(pipefd) != 0) return {};
    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return {};
    }
    if (pid == 0) {
        redirect_stdin_devnull();
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[0]);
        close(pipefd[1]);
        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (const auto& a : args) {
            argv.push_back(const_cast<char*>(a.c_str()));
        }
        argv.push_back(nullptr);
        execvp(argv[0], argv.data());
        _exit(127);
    }
    close(pipefd[1]);

    int flags = fcntl(pipefd[0], F_GETFL, 0);
    if (flags >= 0) fcntl(pipefd[0], F_SETFL, flags | O_NONBLOCK);

    const uint64_t deadline = monotonic_ms() + static_cast<uint64_t>(std::max(100, timeout_ms));
    std::string out;
    char buf[512];
    bool timed_out = false;
    bool pipe_open = true;

    while (pipe_open) {
        uint64_t now = monotonic_ms();
        if (now >= deadline) {
            timed_out = true;
            break;
        }
        int rem = static_cast<int>(std::min<uint64_t>(deadline - now, 100ULL));
        struct pollfd pfd{};
        pfd.fd = pipefd[0];
        pfd.events = POLLIN | POLLHUP | POLLERR;
        int pr = poll(&pfd, 1, rem);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pr > 0) {
            while (true) {
                ssize_t n = read(pipefd[0], buf, sizeof(buf));
                if (n > 0) {
                    out.append(buf, static_cast<std::size_t>(n));
                } else if (n == 0) {
                    pipe_open = false;
                    break;
                } else {
                    if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                    if (errno == EINTR) continue;
                    pipe_open = false;
                    break;
                }
            }
        }
    }
    close(pipefd[0]);

    int status = 0;
    if (timed_out) {
        std::fprintf(stderr, "[KoboWifi] timeout (%dms): %s\n", timeout_ms, args[0].c_str());
        kill(pid, SIGKILL);
        waitpid(pid, &status, 0);
        return out;
    }

    while (true) {
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid) break;
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (monotonic_ms() >= deadline) {
            std::fprintf(stderr, "[KoboWifi] wait timeout (%dms): %s\n", timeout_ms, args[0].c_str());
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
            break;
        }
        usleep(10000);
    }
    return out;
}

bool path_exists(const std::string& p) {
    struct stat st{};
    return stat(p.c_str(), &st) == 0;
}

std::string find_wpa_supplicant_conf() {
    for (const char* p : {
             "/mnt/onboard/.kobo/wpa_supplicant.conf",
             "/etc/wpa_supplicant/wpa_supplicant.conf",
         }) {
        if (path_exists(p)) return p;
    }
    return "/etc/wpa_supplicant/wpa_supplicant.conf";
}

void obtain_dhcp_ip(const std::string& iface) {
    if (path_exists("/sbin/dhcpcd")) {
        int rc = run_cmd({"/sbin/dhcpcd", "-d", "-t", "15", "-w", iface}, 15000);
        std::fprintf(stderr, "[KoboWifi] dhcpcd(%s) rc=%d\n", iface.c_str(), rc);
    } else {
        int rc = run_cmd({"udhcpc", "-S", "-i", iface, "-s", "/etc/udhcpc.d/default.script",
                          "-b", "-q"}, 15000);
        std::fprintf(stderr, "[KoboWifi] udhcpc(%s) rc=%d\n", iface.c_str(), rc);
    }
}

std::string get_ipv4_via_ifaddrs(const std::string& preferred_iface) {
    struct ifaddrs* ifaddr = nullptr;
    if (getifaddrs(&ifaddr) != 0 || !ifaddr) return "";

    std::string fallback;
    std::string exact;
    for (struct ifaddrs* ifa = ifaddr; ifa != nullptr; ifa = ifa->ifa_next) {
        if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
        if (!ifa->ifa_name || std::strcmp(ifa->ifa_name, "lo") == 0) continue;

        char buf[INET_ADDRSTRLEN] = {};
        auto* sa = reinterpret_cast<struct sockaddr_in*>(ifa->ifa_addr);
        if (!inet_ntop(AF_INET, &sa->sin_addr, buf, sizeof(buf))) continue;

        if (!preferred_iface.empty() && preferred_iface == ifa->ifa_name) {
            exact = buf;
            break;
        }
        if (fallback.empty()) {
            fallback = buf;
        }
    }
    freeifaddrs(ifaddr);
    return !exact.empty() ? exact : fallback;
}

}  // namespace

KoboPowerWifi::KoboPowerWifi(int idle_timeout_sec)
    : idle_timeout_sec_(idle_timeout_sec > 0 ? idle_timeout_sec : 1) {
    wifi_iface_ = detect_wifi_iface();
}

std::string KoboPowerWifi::detect_wifi_iface() const {
    if (const char* env_iface = std::getenv("INTERFACE")) {
        if (*env_iface != '\0') return env_iface;
    }
    for (const char* iface : {"wlan0", "eth0"}) {
        if (path_exists(std::string("/sys/class/net/") + iface)) {
            return iface;
        }
    }
    return "wlan0";
}

bool KoboPowerWifi::enable_wifi_hw() {
    state_ = WifiState::Enabling;
    if (wifi_iface_.empty()) wifi_iface_ = detect_wifi_iface();

    const char* wifi_mod = std::getenv("WIFI_MODULE");
    const bool is_wmt = path_exists("/dev/wmtWifi") ||
                        (wifi_mod && std::strcmp(wifi_mod, "wlan_drv_gen4m") == 0);
    if (is_wmt && path_exists("/dev/wmtWifi")) {
        std::ofstream wmt("/dev/wmtWifi");
        if (wmt) {
            wmt << "1\n";
            wmt.flush();
            std::fprintf(stderr, "[KoboWifi] wrote 1 to /dev/wmtWifi\n");
        }
        for (int i = 0; i < 15; ++i) {
            if (path_exists("/sys/class/net/" + wifi_iface_)) break;
            usleep(100000);
        }
    }

    (void)run_cmd({"rfkill", "unblock", "wifi"}, 2000);

    int up_rc = run_cmd({"ifconfig", wifi_iface_, "up"}, 5000);
    if (up_rc != 0) {
        up_rc = run_cmd({"ip", "link", "set", wifi_iface_, "up"}, 5000);
    }
    if (up_rc != 0) {
        std::fprintf(stderr, "[KoboWifi] failed to bring %s up (rc=%d)\n",
                     wifi_iface_.c_str(), up_rc);
        state_ = WifiState::Error;
        return false;
    }

    if (run_cmd({"pidof", "wpa_supplicant"}, 2000) != 0) {
        std::string conf = find_wpa_supplicant_conf();
        int wpa_rc = run_cmd({"wpa_supplicant", "-D", "nl80211", "-i", wifi_iface_,
                              "-c", conf, "-C", "/var/run/wpa_supplicant", "-B"}, 5000);
        if (wpa_rc != 0) {
            wpa_rc = run_cmd({"wpa_supplicant", "-D", "wext", "-i", wifi_iface_,
                              "-c", conf, "-C", "/var/run/wpa_supplicant", "-B"}, 5000);
        }
        std::fprintf(stderr, "[KoboWifi] wpa_supplicant(%s, %s) rc=%d\n",
                     wifi_iface_.c_str(), conf.c_str(), wpa_rc);
        usleep(500000);
    }

    obtain_dhcp_ip(wifi_iface_);
    state_ = WifiState::Connected;
    std::string ip = ip_address();
    std::fprintf(stderr, "[KoboWifi] enable_wifi_hw done iface=%s ip='%s'\n",
                 wifi_iface_.c_str(), ip.c_str());
    return true;
}

void KoboPowerWifi::disable_wifi_hw() {
    state_ = WifiState::Disabling;
    (void)run_cmd({"killall", "-TERM", "dhcpcd"}, 2000);
    (void)run_cmd({"killall", "-TERM", "udhcpc"}, 2000);
    (void)run_cmd({"killall", "-TERM", "wpa_supplicant"}, 2000);
    if (run_cmd({"ifconfig", wifi_iface_, "down"}, 5000) != 0) {
        (void)run_cmd({"ip", "link", "set", wifi_iface_, "down"}, 5000);
    }
    if (path_exists("/dev/wmtWifi")) {
        std::ofstream wmt("/dev/wmtWifi");
        if (wmt) {
            wmt << "0\n";
            wmt.flush();
        }
    }
    (void)run_cmd({"rfkill", "block", "wifi"}, 2000);
    connected_ssid_.clear();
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

std::string KoboPowerWifi::ip_address() const {
    if (state_ == WifiState::Off) return "";
    return get_ipv4_via_ifaddrs(wifi_iface_);
}

std::string KoboPowerWifi::connected_ssid() const {
    if (!connected_ssid_.empty()) return connected_ssid_;
    if (state_ == WifiState::Off) return "";
    std::string out = run_cmd_capture({"wpa_cli", "-i", wifi_iface_, "status"}, 2000);
    std::istringstream iss(out);
    std::string line;
    while (std::getline(iss, line)) {
        if (line.rfind("ssid=", 0) == 0 && line.size() > 5) {
            return line.substr(5);
        }
    }
    return "";
}

std::vector<WifiNetwork> KoboPowerWifi::scan_networks() {
    std::vector<WifiNetwork> results;
    if (state_ == WifiState::Off) return results;
    run_cmd({"wpa_cli", "-i", wifi_iface_, "scan"}, 2000);
    std::string out = run_cmd_capture({"wpa_cli", "-i", wifi_iface_, "scan_results"}, 2000);
    std::istringstream iss(out);
    std::string line;
    bool header = true;
    while (std::getline(iss, line)) {
        if (header) {
            header = false;
            continue;
        }
        // Format: bssid \t frequency \t signal level \t flags \t ssid
        std::vector<std::string> cols;
        std::size_t start = 0;
        while (true) {
            auto tab = line.find('\t', start);
            if (tab == std::string::npos) {
                cols.push_back(line.substr(start));
                break;
            }
            cols.push_back(line.substr(start, tab - start));
            start = tab + 1;
        }
        if (cols.size() < 5 || cols[4].empty()) continue;
        WifiNetwork net;
        net.ssid = cols[4];
        try {
            net.signal_dbm = std::stoi(cols[2]);
        } catch (...) {
            net.signal_dbm = -70;
        }
        net.secured = (cols[3].find("WPA") != std::string::npos ||
                       cols[3].find("WEP") != std::string::npos ||
                       cols[3].find("SAE") != std::string::npos);
        bool dup = false;
        for (auto& existing : results) {
            if (existing.ssid == net.ssid) {
                if (net.signal_dbm > existing.signal_dbm) existing.signal_dbm = net.signal_dbm;
                dup = true;
                break;
            }
        }
        if (!dup) results.push_back(std::move(net));
    }
    std::sort(results.begin(), results.end(),
              [](const WifiNetwork& a, const WifiNetwork& b) { return a.signal_dbm > b.signal_dbm; });
    return results;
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

    (void)run_cmd({"killall", "-TERM", "wpa_supplicant"}, 2000);
    usleep(200000);
    int wpa_rc = run_cmd({"wpa_supplicant", "-D", "nl80211", "-i", wifi_iface_,
                          "-c", conf, "-C", "/var/run/wpa_supplicant", "-B"}, 5000);
    if (wpa_rc != 0) {
        wpa_rc = run_cmd({"wpa_supplicant", "-D", "wext", "-i", wifi_iface_,
                          "-c", conf, "-C", "/var/run/wpa_supplicant", "-B"}, 5000);
    }
    if (wpa_rc != 0) {
        std::fprintf(stderr, "[KoboWifi] connect wpa_supplicant failed rc=%d\n", wpa_rc);
        state_ = WifiState::Error;
        return false;
    }
    obtain_dhcp_ip(wifi_iface_);
    connected_ssid_ = ssid;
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
