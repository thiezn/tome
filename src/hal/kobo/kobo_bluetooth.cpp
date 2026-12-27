#ifdef TOME_HAS_KOBO_HAL

#include "hal/kobo/kobo_hal.hpp"

#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <sstream>
#include <vector>

namespace tome::hal::kobo {
namespace {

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

int run_bt(const std::vector<std::string>& args) {
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        execvp(argv[0], argv.data());
        _exit(127);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

std::string run_bt_capture(const std::vector<std::string>& args) {
    int pipefd[2];
    if (pipe(pipefd) != 0) return {};
    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return {};
    }
    if (pid == 0) {
        dup2(pipefd[1], STDOUT_FILENO);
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
    std::string out;
    char buf[512];
    ssize_t n = 0;
    while ((n = read(pipefd[0], buf, sizeof(buf))) > 0) {
        out.append(buf, static_cast<std::size_t>(n));
    }
    close(pipefd[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    return out;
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

}  // namespace

bool KoboBluetooth::is_powered() const {
    std::string out = run_bt_capture({"bluetoothctl", "show"});
    return out.find("Powered: yes") != std::string::npos;
}

bool KoboBluetooth::set_powered(bool on) {
    if (on) {
        run_bt({"rfkill", "unblock", "bluetooth"});
        return run_bt({"bluetoothctl", "power", "on"}) == 0;
    }
    run_bt({"bluetoothctl", "power", "off"});
    run_bt({"rfkill", "block", "bluetooth"});
    return true;
}

std::vector<BtDevice> KoboBluetooth::scan(int timeout_sec) {
    int t = std::clamp(timeout_sec, 1, 30);
    run_bt({"bluetoothctl", "--timeout", std::to_string(t), "scan", "on"});
    return parse_devices(run_bt_capture({"bluetoothctl", "devices"}));
}

bool KoboBluetooth::pair_and_connect(const std::string& mac) {
    if (!is_valid_mac(mac)) return false;
    run_bt({"bluetoothctl", "pair", mac});
    run_bt({"bluetoothctl", "trust", mac});
    return run_bt({"bluetoothctl", "connect", mac}) == 0;
}

bool KoboBluetooth::disconnect(const std::string& mac) {
    if (!is_valid_mac(mac)) return false;
    return run_bt({"bluetoothctl", "disconnect", mac}) == 0;
}

std::vector<BtDevice> KoboBluetooth::known_devices() const {
    auto list = parse_devices(run_bt_capture({"bluetoothctl", "devices", "Paired"}));
    for (auto& d : list) d.paired = true;
    return list;
}

}  // namespace tome::hal::kobo

#endif  // TOME_HAS_KOBO_HAL
