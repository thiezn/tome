#pragma once

#include <string>

namespace tome::hal {

enum class SshAuthMode {
    KeyOnly = 0,
    PasswordAndKey = 1,
    PasswordOnly = 2
};

class SshServiceHAL {
public:
    virtual ~SshServiceHAL() = default;

    virtual bool is_running() const = 0;
    virtual bool start() = 0;
    virtual bool stop() = 0;

    virtual int port() const = 0;
    virtual void set_port(int port) = 0;

    virtual SshAuthMode auth_mode() const = 0;
    virtual void set_auth_mode(SshAuthMode mode) = 0;

    virtual std::string password() const = 0;
    virtual void set_password(const std::string& password) = 0;

    virtual std::string local_ip() const = 0;
    virtual int authorized_keys_count() const = 0;
    virtual std::string status_detail() const = 0;
};

}  // namespace tome::hal
