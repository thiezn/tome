#ifdef TOME_HAS_KOBO_HAL

#include "hal/kobo/kobo_hal.hpp"

#include <arpa/inet.h>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <sstream>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace tome::hal::kobo {
namespace {

constexpr const char* kSshDir = "/mnt/onboard/.adds/tome/ssh";
constexpr const char* kHostKeyPath = "/mnt/onboard/.adds/tome/ssh/dropbear_ed25519_host_key";
constexpr const char* kAuthKeysPath = "/mnt/onboard/.adds/tome/ssh/authorized_keys";
constexpr const char* kPidFile = "/tmp/tome_dropbear.pid";

bool is_exec_file(const std::string& p) {
    struct stat st{};
    return stat(p.c_str(), &st) == 0 && (st.st_mode & S_IXUSR);
}

int run_ssh_cmd(const std::vector<std::string>& args) {
    if (args.empty()) return -1;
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

}  // namespace

std::string KoboSshService::find_dropbear_binary() const {
    const char* candidates[] = {
        "/tmp/tome_runtime/bin/dropbear",
        "/bin/dropbear",
        "/mnt/onboard/.adds/tome/bin/dropbear",
        "/usr/sbin/dropbear",
        "/usr/bin/dropbear",
    };
    for (const char* c : candidates) {
        if (is_exec_file(c)) return c;
    }
    return "";
}

bool KoboSshService::apply_password(const std::string& password) const {
    if (password.empty()) return false;
    const std::string line = "root:" + password + "\n";

    auto run_with_stdin = [&](const std::vector<std::string>& args) -> int {
        int pipefd[2];
        if (pipe(pipefd) != 0) return -1;
        pid_t pid = fork();
        if (pid < 0) {
            close(pipefd[0]);
            close(pipefd[1]);
            return -1;
        }
        if (pid == 0) {
            dup2(pipefd[0], STDIN_FILENO);
            close(pipefd[0]);
            close(pipefd[1]);
            std::vector<char*> argv;
            argv.reserve(args.size() + 1);
            for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
            argv.push_back(nullptr);
            execvp(argv[0], argv.data());
            _exit(127);
        }
        close(pipefd[0]);
        const char* p = line.data();
        std::size_t rem = line.size();
        while (rem > 0) {
            ssize_t w = write(pipefd[1], p, rem);
            if (w <= 0) break;
            p += w;
            rem -= static_cast<std::size_t>(w);
        }
        close(pipefd[1]);
        int status = 0;
        if (waitpid(pid, &status, 0) < 0) return -1;
        return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    };

    int rc = run_with_stdin({"chpasswd"});
    if (rc == 127) {
        rc = run_with_stdin({"busybox", "chpasswd"});
    }
    if (rc != 0) {
        std::fprintf(stderr, "[KoboSsh] chpasswd failed (rc=%d)\n", rc);
        return false;
    }
    return true;
}

bool KoboSshService::ensure_host_key() const {
    std::error_code ec;
    std::filesystem::create_directories(kSshDir, ec);
    struct stat st{};
    if (stat(kHostKeyPath, &st) == 0) return true;

    const char* keygen_candidates[] = {
        "/tmp/tome_runtime/bin/dropbearkey",
        "/bin/dropbearkey",
        "/mnt/onboard/.adds/tome/bin/dropbearkey",
        "/usr/bin/dropbearkey",
        "/usr/sbin/dropbearkey",
    };
    for (const char* kg : keygen_candidates) {
        if (is_exec_file(kg)) {
            return run_ssh_cmd({kg, "-t", "ed25519", "-f", kHostKeyPath}) == 0;
        }
    }
    return false;
}

bool KoboSshService::is_running() const {
    if (daemon_pid_ > 0 && kill(daemon_pid_, 0) == 0) return true;
    std::ifstream in(kPidFile);
    int pid = -1;
    if (in >> pid && pid > 0 && kill(pid, 0) == 0) return true;
    return false;
}

bool KoboSshService::start() {
    if (is_running()) return true;
    std::string bin = find_dropbear_binary();
    if (bin.empty()) {
        std::fprintf(stderr, "[KoboSsh] dropbear binary not found\n");
        return false;
    }
    bool have_key = ensure_host_key();

    std::vector<std::string> args = {bin, "-p", std::to_string(port_), "-P", kPidFile};
    if (have_key) {
        args.push_back("-r");
        args.push_back(kHostKeyPath);
    } else {
        args.push_back("-R");
    }
    if (auth_mode_ == SshAuthMode::PasswordOnly) {
        if (password_.empty() || !apply_password(password_)) {
            std::fprintf(stderr, "[KoboSsh] PasswordOnly mode requires a valid password\n");
            return false;
        }
        const char* empty_dir = "/tmp/tome_runtime/ssh_nopubkey";
        mkdir("/tmp/tome_runtime", 0755);
        mkdir(empty_dir, 0700);
        chmod(empty_dir, 0700);
        args.push_back("-D");
        args.push_back(empty_dir);
    } else if (auth_mode_ == SshAuthMode::PasswordAndKey) {
        if (!password_.empty()) {
            (void)apply_password(password_);
        }
        struct stat auth_st{};
        if (stat("/tmp/tome_runtime/ssh/authorized_keys", &auth_st) == 0) {
            args.push_back("-D");
            args.push_back("/tmp/tome_runtime/ssh");
        }
    } else {
        args.push_back("-s");  // Disable password logins
        struct stat auth_st{};
        if (stat("/tmp/tome_runtime/ssh/authorized_keys", &auth_st) == 0) {
            args.push_back("-D");
            args.push_back("/tmp/tome_runtime/ssh");
        }
    }
    if (run_ssh_cmd(args) != 0) {
        return false;
    }
    std::ifstream in(kPidFile);
    int pid = -1;
    if (in >> pid) daemon_pid_ = pid;
    return true;
}

bool KoboSshService::stop() {
    int pid = daemon_pid_;
    if (pid <= 0) {
        std::ifstream in(kPidFile);
        in >> pid;
    }
    if (pid > 0) {
        kill(pid, SIGTERM);
        daemon_pid_ = -1;
    }
    unlink(kPidFile);
    return true;
}

std::string KoboSshService::local_ip() const {
    const char* env_iface = std::getenv("INTERFACE");
    std::string preferred = (env_iface && *env_iface != '\0') ? env_iface : "wlan0";

    struct ifaddrs* ifaddr = nullptr;
    if (getifaddrs(&ifaddr) != 0 || !ifaddr) return "";

    std::string exact;
    std::string fallback;
    for (struct ifaddrs* ifa = ifaddr; ifa != nullptr; ifa = ifa->ifa_next) {
        if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
        if (!ifa->ifa_name || std::strcmp(ifa->ifa_name, "lo") == 0) continue;

        char buf[INET_ADDRSTRLEN] = {};
        auto* sa = reinterpret_cast<struct sockaddr_in*>(ifa->ifa_addr);
        if (!inet_ntop(AF_INET, &sa->sin_addr, buf, sizeof(buf))) continue;

        if (preferred == ifa->ifa_name) {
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

int KoboSshService::authorized_keys_count() const {
    std::ifstream in(kAuthKeysPath);
    if (!in) return 0;
    int count = 0;
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        if (line.find("ssh-") != std::string::npos || line.find("ecdsa-") != std::string::npos) {
            ++count;
        }
    }
    return count;
}

std::string KoboSshService::status_detail() const {
    if (is_running()) {
        return "dropbear running on :" + std::to_string(port_);
    }
    if (find_dropbear_binary().empty()) {
        return "dropbear not installed";
    }
    return "Stopped";
}

}  // namespace tome::hal::kobo

#endif  // TOME_HAS_KOBO_HAL
