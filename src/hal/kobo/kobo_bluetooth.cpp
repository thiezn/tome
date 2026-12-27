#ifdef TOME_HAS_KOBO_HAL

#include "hal/kobo/kobo_hal.hpp"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <set>
#include <sstream>
#include <vector>

namespace tome::hal::kobo {
namespace {

constexpr const char* kMtkBtDest = "com.kobo.mtk.bluedroid";

uint64_t monotonic_ms() {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

bool path_exists(const char* path) {
    struct stat st{};
    return stat(path, &st) == 0;
}

bool is_mtk_bluedroid() {
    return path_exists("/dev/stpbt") || path_exists("/dev/wmtWifi") ||
           path_exists("/drivers/mt8113t-ntx");
}

bool is_valid_mac(const std::string& mac) {
    if (mac.size() != 17) return false;
    for (std::size_t i = 0; i < mac.size(); ++i) {
        if ((i % 3) == 2) {
            if (mac[i] != ':') return false;
        } else if (!std::isxdigit(static_cast<unsigned char>(mac[i]))) {
            return false;
        }
    }
    return true;
}

std::string mac_to_dbus_path(const std::string& mac) {
    std::string suffix = mac;
    std::replace(suffix.begin(), suffix.end(), ':', '_');
    return "/org/bluez/hci0/dev_" + suffix;
}

bool is_exec(const char* path) {
    struct stat st{};
    return stat(path, &st) == 0 && (st.st_mode & S_IXUSR);
}

void redirect_stdin_devnull() {
    int devnull = open("/dev/null", O_RDONLY | O_CLOEXEC);
    if (devnull >= 0) {
        dup2(devnull, STDIN_FILENO);
        if (devnull > STDERR_FILENO) close(devnull);
    }
}

int run_bt_timeout(const std::vector<std::string>& args, int timeout_ms) {
    if (args.empty()) return -1;
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        redirect_stdin_devnull();
        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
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
            std::fprintf(stderr, "[KoboBt] timeout (%dms): %s\n", timeout_ms, args[0].c_str());
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
            return -1;
        }
        usleep(20000);
    }
}

std::string run_bt_capture_timeout(const std::vector<std::string>& args, int timeout_ms,
                                   bool merge_stderr = false, int* exit_code = nullptr) {
    if (exit_code) *exit_code = -1;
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
        if (merge_stderr) dup2(pipefd[1], STDERR_FILENO);
        close(pipefd[0]);
        close(pipefd[1]);
        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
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
        std::fprintf(stderr, "[KoboBt] timeout (%dms): %s\n", timeout_ms, args[0].c_str());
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
            std::fprintf(stderr, "[KoboBt] wait timeout (%dms): %s\n", timeout_ms, args[0].c_str());
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
            break;
        }
        usleep(10000);
    }
    if (exit_code && WIFEXITED(status)) {
        *exit_code = WEXITSTATUS(status);
    }
    return out;
}

void spawn_bt_daemon(const char* path) {
    pid_t pid = fork();
    if (pid < 0) return;
    if (pid == 0) {
        setsid();
        pid_t grand = fork();
        if (grand < 0) _exit(127);
        if (grand > 0) _exit(0);
        int devnull = open("/dev/null", O_RDWR | O_CLOEXEC);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > STDERR_FILENO) close(devnull);
        }
        execl(path, path, nullptr);
        _exit(127);
    }
    int status = 0;
    waitpid(pid, &status, 0);
}

std::vector<BtDevice> parse_devices(const std::string& text) {
    std::vector<BtDevice> result;
    std::istringstream iss(text);
    std::string line;
    while (std::getline(iss, line)) {
        if (line.rfind("Device ", 0) == 0 && line.size() > 25) {
            BtDevice d;
            d.mac = line.substr(7, 17);
            if (!is_valid_mac(d.mac)) continue;
            d.name = line.substr(25);
            std::string lower = d.name;
            std::transform(lower.begin(), lower.end(), lower.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            d.is_8bitdo = (lower.find("8bitdo") != std::string::npos);
            result.push_back(std::move(d));
        }
    }
    return result;
}

std::set<std::string> connected_macs() {
    std::set<std::string> macs;
    for (const auto& d :
         parse_devices(run_bt_capture_timeout({"bluetoothctl", "devices", "Connected"}, 1500))) {
        macs.insert(d.mac);
    }
    return macs;
}

}  // namespace

bool KoboBluetooth::is_powered() const {
    uint64_t now = monotonic_ms();
    if (cached_powered_ms_ != 0 && now >= cached_powered_ms_ && (now - cached_powered_ms_) < 1000ULL) {
        return cached_powered_;
    }

    bool powered = false;
    if (is_mtk_bluedroid()) {
        std::string out = run_bt_capture_timeout(
            {"dbus-send", "--system", "--print-reply",
             std::string("--dest=") + kMtkBtDest,
             "/org/bluez/hci0",
             "org.freedesktop.DBus.Properties.Get",
             "string:org.bluez.Adapter1",
             "string:Powered"},
            1500);
        powered = (out.find("boolean true") != std::string::npos);
    } else if (!path_exists("/sys/class/bluetooth/hci0")) {
        powered = false;
    } else {
        std::string hci = run_bt_capture_timeout({"hciconfig", "hci0"}, 1000);
        if (hci.find("UP RUNNING") != std::string::npos) {
            powered = true;
        } else if (run_bt_timeout({"pidof", "bluetoothd"}, 500) == 0) {
            std::string out = run_bt_capture_timeout({"bluetoothctl", "show"}, 1500);
            if (out.find("Powered: yes") != std::string::npos) {
                powered = true;
            }
        }
    }

    cached_powered_ = powered;
    cached_powered_ms_ = now ? now : 1;
    return powered;
}

bool KoboBluetooth::set_powered(bool on) {
    cached_powered_ms_ = 0;  // Invalidate cache.

    if (is_mtk_bluedroid()) {
        if (on) {
            int rc1 = -1;
            std::string out1 = run_bt_capture_timeout(
                {"dbus-send", "--system", "--print-reply",
                 std::string("--dest=") + kMtkBtDest,
                 "/",
                 "com.kobo.bluetooth.BluedroidManager1.On"},
                5000, true, &rc1);
            if (rc1 != 0) {
                std::fprintf(stderr, "[KoboBt] BluedroidManager1.On rc=%d out=%s\n",
                             rc1, out1.c_str());
            }

            int rc2 = -1;
            std::string out2 = run_bt_capture_timeout(
                {"dbus-send", "--system", "--print-reply",
                 std::string("--dest=") + kMtkBtDest,
                 "/org/bluez/hci0",
                 "org.freedesktop.DBus.Properties.Set",
                 "string:org.bluez.Adapter1",
                 "string:Powered",
                 "variant:boolean:true"},
                3000, true, &rc2);
            if (rc2 != 0) {
                std::fprintf(stderr, "[KoboBt] Adapter1.Powered=true rc=%d out=%s\n",
                             rc2, out2.c_str());
            }

            cached_powered_ms_ = 0;
            bool powered = is_powered();
            if (!powered) {
                usleep(400000);
                cached_powered_ms_ = 0;
                powered = is_powered();
            }
            std::fprintf(stderr, "[KoboBt] mtk set_powered(1) -> %d\n", powered ? 1 : 0);
            return powered;
        }

        (void)run_bt_timeout(
            {"dbus-send", "--system", "--print-reply",
             std::string("--dest=") + kMtkBtDest,
             "/org/bluez/hci0",
             "org.freedesktop.DBus.Properties.Set",
             "string:org.bluez.Adapter1",
             "string:Powered",
             "variant:boolean:false"},
            3000);
        (void)run_bt_timeout(
            {"dbus-send", "--system", "--print-reply",
             std::string("--dest=") + kMtkBtDest,
             "/",
             "com.kobo.bluetooth.BluedroidManager1.Off"},
            3000);
        cached_powered_ms_ = 0;
        bool powered = is_powered();
        std::fprintf(stderr, "[KoboBt] mtk set_powered(0) -> powered=%d\n", powered ? 1 : 0);
        return !powered;
    }

    if (on) {
        (void)run_bt_timeout({"rfkill", "unblock", "bluetooth"}, 1000);
        if (run_bt_timeout({"pidof", "bluetoothd"}, 500) != 0) {
            for (const char* daemon : {
                     "/usr/libexec/bluetooth/bluetoothd",
                     "/usr/sbin/bluetoothd",
                     "/usr/bin/bluetoothd",
                 }) {
                if (is_exec(daemon)) {
                    std::fprintf(stderr, "[KoboBt] starting %s\n", daemon);
                    spawn_bt_daemon(daemon);
                    usleep(300000);
                    break;
                }
            }
        }
        (void)run_bt_timeout({"hciconfig", "hci0", "up"}, 1500);
        int rc = -1;
        std::string out =
            run_bt_capture_timeout({"bluetoothctl", "power", "on"}, 3000, true, &rc);
        if (rc != 0) {
            usleep(300000);
            out = run_bt_capture_timeout({"bluetoothctl", "power", "on"}, 3000, true, &rc);
            if (rc != 0) {
                std::fprintf(stderr, "[KoboBt] bluetoothctl power on failed (rc=%d): %s\n",
                             rc, out.c_str());
            }
        }
        cached_powered_ms_ = 0;
        bool powered = is_powered();
        std::fprintf(stderr, "[KoboBt] set_powered(1) -> %d\n", powered ? 1 : 0);
        return powered;
    }

    (void)run_bt_timeout({"bluetoothctl", "power", "off"}, 3000);
    (void)run_bt_timeout({"hciconfig", "hci0", "down"}, 1500);
    (void)run_bt_timeout({"rfkill", "block", "bluetooth"}, 1000);
    cached_powered_ms_ = 0;
    bool powered = is_powered();
    std::fprintf(stderr, "[KoboBt] set_powered(0) -> powered=%d\n", powered ? 1 : 0);
    return !powered;
}

std::vector<BtDevice> KoboBluetooth::scan(int timeout_sec) {
    if (is_mtk_bluedroid()) {
        int t = std::clamp(timeout_sec, 1, 15);
        (void)run_bt_timeout(
            {"dbus-send", "--system", "--print-reply",
             std::string("--dest=") + kMtkBtDest,
             "/org/bluez/hci0",
             "org.bluez.Adapter1.StartDiscovery"},
            3000);
        sleep(static_cast<unsigned int>(t));
        (void)run_bt_timeout(
            {"dbus-send", "--system", "--print-reply",
             std::string("--dest=") + kMtkBtDest,
             "/org/bluez/hci0",
             "org.bluez.Adapter1.StopDiscovery"},
            3000);
        std::string out = run_bt_capture_timeout(
            {"dbus-send", "--system", "--print-reply",
             std::string("--dest=") + kMtkBtDest,
             "/",
             "org.freedesktop.DBus.ObjectManager.GetManagedObjects"},
            3000);
        return parse_mtk_bluedroid_objects(out);
    }

    int t = std::clamp(timeout_sec, 1, 30);
    if (run_bt_timeout({"pidof", "bluetoothd"}, 500) != 0) {
        return {};
    }
    (void)run_bt_timeout({"bluetoothctl", "--timeout", std::to_string(t), "scan", "on"},
                         (t + 4) * 1000);
    auto list = parse_devices(run_bt_capture_timeout({"bluetoothctl", "devices"}, 1500));
    auto conn = connected_macs();
    for (auto& d : list) {
        if (conn.count(d.mac) > 0) d.connected = true;
    }
    return list;
}

bool KoboBluetooth::pair_and_connect(const std::string& mac) {
    if (!is_valid_mac(mac)) return false;
    bool already_paired = false;
    for (const auto& d : known_devices()) {
        if (d.mac == mac && d.paired) {
            already_paired = true;
            break;
        }
    }
    if (is_mtk_bluedroid()) {
        std::string dev_path = mac_to_dbus_path(mac);
        (void)run_bt_timeout(
            {"dbus-send", "--system", "--print-reply",
             std::string("--dest=") + kMtkBtDest,
             dev_path,
             "org.freedesktop.DBus.Properties.Set",
             "string:org.bluez.Device1",
             "string:Trusted",
             "variant:boolean:true"},
            3000);
        if (!already_paired) {
            int prc = -1;
            std::string pout = run_bt_capture_timeout(
                {"dbus-send", "--system", "--print-reply",
                 std::string("--dest=") + kMtkBtDest,
                 dev_path,
                 "org.bluez.Device1.Pair"},
                6000, true, &prc);
            if (prc != 0) {
                std::fprintf(stderr, "[KoboBt] Pair(%s) rc=%d out=%s\n",
                             mac.c_str(), prc, pout.c_str());
            }
        }
        int crc = -1;
        std::string cout = run_bt_capture_timeout(
            {"dbus-send", "--system", "--print-reply",
             std::string("--dest=") + kMtkBtDest,
             dev_path,
             "org.bluez.Device1.Connect"},
            8000, true, &crc);
        if (crc != 0) {
            if (cout.find("AlreadyConnected") != std::string::npos) {
                return true;
            }
            std::fprintf(stderr, "[KoboBt] Connect(%s) rc=%d out=%s\n",
                         mac.c_str(), crc, cout.c_str());
        }
        return crc == 0;
    }
    if (!already_paired) {
        (void)run_bt_timeout({"bluetoothctl", "pair", mac}, 5000);
    }
    (void)run_bt_timeout({"bluetoothctl", "trust", mac}, 5000);
    return run_bt_timeout({"bluetoothctl", "connect", mac}, 5000) == 0;
}

bool KoboBluetooth::disconnect(const std::string& mac) {
    if (!is_valid_mac(mac)) return false;
    if (is_mtk_bluedroid()) {
        std::string dev_path = mac_to_dbus_path(mac);
        return run_bt_timeout(
                   {"dbus-send", "--system", "--print-reply",
                    std::string("--dest=") + kMtkBtDest,
                    dev_path,
                    "org.bluez.Device1.Disconnect"},
                   5000) == 0;
    }
    return run_bt_timeout({"bluetoothctl", "disconnect", mac}, 5000) == 0;
}

bool KoboBluetooth::remove_device(const std::string& mac) {
    if (!is_valid_mac(mac)) return false;
    (void)disconnect(mac);
    if (is_mtk_bluedroid()) {
        std::string dev_path = mac_to_dbus_path(mac);
        int rc = -1;
        std::string out = run_bt_capture_timeout(
            {"dbus-send", "--system", "--print-reply",
             std::string("--dest=") + kMtkBtDest,
             "/org/bluez/hci0",
             "org.bluez.Adapter1.RemoveDevice",
             "objpath:" + dev_path},
            5000, true, &rc);
        if (rc != 0) {
            std::fprintf(stderr, "[KoboBt] RemoveDevice(%s) rc=%d out=%s\n",
                         mac.c_str(), rc, out.c_str());
        }
        return rc == 0;
    }
    (void)run_bt_timeout({"bluetoothctl", "untrust", mac}, 3000);
    return run_bt_timeout({"bluetoothctl", "remove", mac}, 5000) == 0;
}

std::vector<BtDevice> KoboBluetooth::known_devices() const {
    if (is_mtk_bluedroid()) {
        if (!is_powered()) return {};
        std::string out = run_bt_capture_timeout(
            {"dbus-send", "--system", "--print-reply",
             std::string("--dest=") + kMtkBtDest,
             "/",
             "org.freedesktop.DBus.ObjectManager.GetManagedObjects"},
            2000);
        auto all = parse_mtk_bluedroid_objects(out);
        std::vector<BtDevice> filtered;
        for (auto& d : all) {
            if (d.paired || d.connected) {
                filtered.push_back(std::move(d));
            }
        }
        return filtered;
    }
    if (run_bt_timeout({"pidof", "bluetoothd"}, 500) != 0) {
        return {};
    }
    auto list = parse_devices(run_bt_capture_timeout({"bluetoothctl", "devices", "Paired"}, 1500));
    auto conn = connected_macs();
    for (auto& d : list) {
        d.paired = true;
        if (conn.count(d.mac) > 0) d.connected = true;
    }
    return list;
}

}  // namespace tome::hal::kobo

#endif  // TOME_HAS_KOBO_HAL
