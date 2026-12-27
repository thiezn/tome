#ifdef TOME_HAS_KOBO_HAL

#include "hal/kobo/kobo_hal.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <sys/epoll.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

namespace tome::hal::kobo {
namespace {

constexpr int kMaxEpollEvents = 16;

bool test_bit(const unsigned long* bits, int bit) {
    return (bits[bit / (8 * sizeof(unsigned long))] &
            (1UL << (bit % (8 * sizeof(unsigned long))))) != 0;
}

std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

}  // namespace

KoboInput::KoboInput(int width, int height, int rotation)
    : width_(width), height_(height), rotation_(rotation % 360) {}

KoboInput::~KoboInput() {
    close_all();
    if (inotify_fd_ >= 0) close(inotify_fd_);
    if (epoll_fd_ >= 0) close(epoll_fd_);
}

void KoboInput::close_all() {
    for (auto& d : devices_) {
        if (d.fd >= 0) {
            if (epoll_fd_ >= 0) epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, d.fd, nullptr);
            close(d.fd);
        }
    }
    devices_.clear();
}

bool KoboInput::init() {
    epoll_fd_ = epoll_create1(EPOLL_CLOEXEC);
    if (epoll_fd_ < 0) return false;

    inotify_fd_ = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (inotify_fd_ >= 0) {
        inotify_add_watch(inotify_fd_, "/dev/input", IN_CREATE | IN_DELETE);
        epoll_event ev{};
        ev.events = EPOLLIN;
        ev.data.fd = inotify_fd_;
        epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, inotify_fd_, &ev);
    }

    rescan_devices();
    return !devices_.empty();
}

void KoboInput::open_device(const std::string& path) {
    for (const auto& existing : devices_) {
        if (existing.path == path) return;
    }

    int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return;

    char name_buf[256] = {};
    (void)ioctl(fd, EVIOCGNAME(sizeof(name_buf) - 1), name_buf);

    InputDevice dev;
    dev.fd = fd;
    dev.path = path;
    dev.name = name_buf;
    std::string lname = to_lower(dev.name);
    dev.is_bt_hid = (lname.find("8bitdo") != std::string::npos ||
                     lname.find("bluetooth") != std::string::npos ||
                     lname.find("gamepad") != std::string::npos);

    bool is_non_touch_sensor = (lname.find("accel") != std::string::npos ||
                                lname.find("gyro") != std::string::npos ||
                                lname.find("sensor") != std::string::npos);

    unsigned long ev_bits[(EV_MAX / (8 * sizeof(unsigned long))) + 1] = {};
    unsigned long abs_bits[(ABS_MAX / (8 * sizeof(unsigned long))) + 1] = {};
    unsigned long key_bits[(KEY_MAX / (8 * sizeof(unsigned long))) + 1] = {};

    (void)ioctl(fd, EVIOCGBIT(0, sizeof(ev_bits)), ev_bits);
    bool has_ev_key = test_bit(ev_bits, EV_KEY);
    if (has_ev_key) {
        (void)ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(key_bits)), key_bits);
        dev.uses_btn_touch = test_bit(key_bits, BTN_TOUCH);
    }
    if (!is_non_touch_sensor && test_bit(ev_bits, EV_ABS) &&
        ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(abs_bits)), abs_bits) >= 0) {
        bool has_mt_x = test_bit(abs_bits, ABS_MT_POSITION_X);
        bool has_abs_x = test_bit(abs_bits, ABS_X);
        if (has_mt_x || (has_abs_x && dev.uses_btn_touch)) {
            dev.is_touch = true;
            dev.uses_tracking_id = test_bit(abs_bits, ABS_MT_TRACKING_ID);
            input_absinfo ax{}, ay{};
            int x_code = has_mt_x ? ABS_MT_POSITION_X : ABS_X;
            int y_code = has_mt_x ? ABS_MT_POSITION_Y : ABS_Y;
            if (ioctl(fd, EVIOCGABS(x_code), &ax) >= 0 && ax.maximum > ax.minimum) {
                dev.min_x = ax.minimum;
                dev.max_x = ax.maximum;
            }
            if (ioctl(fd, EVIOCGABS(y_code), &ay) >= 0 && ay.maximum > ay.minimum) {
                dev.min_y = ay.minimum;
                dev.max_y = ay.maximum;
            }
        }
    }

    // Skip pure accelerometers / sensors with no touch and no keys.
    if (is_non_touch_sensor || (!dev.is_touch && !dev.is_bt_hid && !has_ev_key)) {
        std::fprintf(stderr, "[KoboInput] skipping %s name='%s'\n",
                     dev.path.c_str(), dev.name.c_str());
        close(fd);
        return;
    }

    epoll_event ev{};
    ev.events = EPOLLIN;
    ev.data.fd = fd;
    if (epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, fd, &ev) < 0) {
        close(fd);
        return;
    }

    std::fprintf(stderr,
                 "[KoboInput] opened %s name='%s' touch=%d bt=%d x=[%d..%d] y=[%d..%d] tid=%d btn_touch=%d\n",
                 dev.path.c_str(), dev.name.c_str(), dev.is_touch ? 1 : 0, dev.is_bt_hid ? 1 : 0,
                 dev.min_x, dev.max_x, dev.min_y, dev.max_y,
                 dev.uses_tracking_id ? 1 : 0, dev.uses_btn_touch ? 1 : 0);

    devices_.push_back(std::move(dev));
}

void KoboInput::rescan_devices() {
    DIR* dir = opendir("/dev/input");
    if (!dir) return;

    while (dirent* ent = readdir(dir)) {
        if (std::strncmp(ent->d_name, "event", 5) == 0) {
            open_device(std::string("/dev/input/") + ent->d_name);
        }
    }
    closedir(dir);
}

void KoboInput::transform_touch(int raw_x, int raw_y, const InputDevice& dev,
                                int& out_x, int& out_y) const {
    // Kobo Libra Colour (Elan Touchscreen raw x=[0..1680], y=[0..1264]):
    // Portrait orientation mapping verified against live hardware taps in tome.log.
    const int rx_span = std::max(1, dev.max_x - dev.min_x);
    const int ry_span = std::max(1, dev.max_y - dev.min_y);
    int scaled_x = std::clamp(((raw_x - dev.min_x) * (height_ - 1)) / rx_span, 0, height_ - 1);
    int scaled_y = std::clamp(((raw_y - dev.min_y) * (width_ - 1)) / ry_span, 0, width_ - 1);

    int nx = (width_ - 1) - scaled_y;
    int ny = scaled_x;

    switch (rotation_) {
        case 90:
            out_x = height_ - 1 - ny;
            out_y = nx;
            break;
        case 180:
            out_x = width_ - 1 - nx;
            out_y = height_ - 1 - ny;
            break;
        case 270:
            out_x = ny;
            out_y = width_ - 1 - nx;
            break;
        default:
            out_x = nx;
            out_y = ny;
            break;
    }
}

KeyCode KoboInput::map_physical_key(uint16_t code) const {
    switch (code) {
        case KEY_F24: /* 194: Kobo Libra Colour bottom button (RPgFwd / Next) */
        case KEY_PAGEDOWN:
        case KEY_RIGHT:
            return KeyCode::PageNext;
        case KEY_F23: /* 193: Kobo Libra Colour top button (RPgBack / Prev) */
        case KEY_PAGEUP:
        case KEY_LEFT:
            return KeyCode::PagePrev;
        case KEY_POWER:
            return KeyCode::Power;
        case KEY_HOME:
            return KeyCode::Home;
        case KEY_BACK:
            return KeyCode::Back;
        case KEY_MENU:
            return KeyCode::Menu;
        case KEY_VOLUMEUP:
            return KeyCode::VolumeUp;
        case KEY_VOLUMEDOWN:
            return KeyCode::VolumeDown;
        default:
            return KeyCode::Unknown;
    }
}

bool KoboInput::poll_event(InputEvent& out, int timeout_ms) {
    if (!pending_events_.empty()) {
        out = pending_events_.front();
        pending_events_.pop_front();
        return true;
    }
    if (epoll_fd_ < 0) return false;

    epoll_event events[kMaxEpollEvents];
    int n = epoll_wait(epoll_fd_, events, kMaxEpollEvents, timeout_ms);
    if (n <= 0) return false;

    for (int i = 0; i < n; ++i) {
        int fd = events[i].data.fd;
        if (fd == inotify_fd_) {
            char buf[1024];
            (void)read(inotify_fd_, buf, sizeof(buf));
            rescan_devices();
            continue;
        }

        auto it = std::find_if(devices_.begin(), devices_.end(),
                               [fd](const InputDevice& d) { return d.fd == fd; });
        if (it == devices_.end()) continue;

        input_event ie{};
        while (read(fd, &ie, sizeof(ie)) == static_cast<ssize_t>(sizeof(ie))) {
            uint64_t ts_ms = static_cast<uint64_t>(ie.time.tv_sec) * 1000ULL +
                             static_cast<uint64_t>(ie.time.tv_usec) / 1000ULL;

            if (ie.type == EV_ABS && it->is_touch) {
                if (ie.code == ABS_MT_SLOT) {
                    it->current_slot = ie.value;
                    continue;
                }
                if (it->current_slot != 0) continue;

                if (ie.code == ABS_MT_POSITION_X || ie.code == ABS_X) {
                    it->cur_x = ie.value;
                    it->saw_position_in_frame = true;
                    it->pending_move = true;
                } else if (ie.code == ABS_MT_POSITION_Y || ie.code == ABS_Y) {
                    it->cur_y = ie.value;
                    it->saw_position_in_frame = true;
                    it->pending_move = true;
                } else if (ie.code == ABS_MT_TRACKING_ID) {
                    it->uses_tracking_id = true;
                    if (ie.value >= 0) {
                        it->saw_contact_in_frame = true;
                        if (!it->touch_down) {
                            it->touch_down = true;
                            it->pending_down = true;
                        }
                    } else {
                        if (it->touch_down) {
                            it->touch_down = false;
                            it->pending_up = true;
                        }
                    }
                } else if (ie.code == ABS_MT_PRESSURE || ie.code == ABS_MT_TOUCH_MAJOR ||
                           ie.code == ABS_MT_WIDTH_MAJOR) {
                    if (ie.value > 0) {
                        it->saw_contact_in_frame = true;
                        if (!it->touch_down) {
                            it->touch_down = true;
                            it->pending_down = true;
                        }
                    } else if (it->touch_down && !it->uses_tracking_id && !it->uses_btn_touch) {
                        it->touch_down = false;
                        it->pending_up = true;
                    }
                }
            } else if (ie.type == EV_KEY) {
                if (ie.code == BTN_TOUCH && it->is_touch) {
                    it->uses_btn_touch = true;
                    if (ie.value == 1) {
                        it->saw_contact_in_frame = true;
                        if (!it->touch_down) {
                            it->touch_down = true;
                            it->pending_down = true;
                        }
                    } else if (ie.value == 0) {
                        if (it->touch_down) {
                            it->touch_down = false;
                            it->pending_up = true;
                        }
                    }
                } else if (ie.value == 1 || ie.value == 0) {
                    // Emit both KeyPress (1) and KeyRelease (0); ignore auto-repeat (2).
                    InputEvent kev{};
                    kev.raw_code = ie.code;
                    kev.timestamp_ms = ts_ms;
                    if (it->is_bt_hid) {
                        kev.type = (ie.value == 1) ? InputEventType::BluetoothHidKey
                                                   : InputEventType::KeyRelease;
                        kev.key = BluetoothHAL::map_8bitdo_keycode(ie.code);
                    } else {
                        kev.type = (ie.value == 1) ? InputEventType::KeyPress
                                                   : InputEventType::KeyRelease;
                        kev.key = map_physical_key(ie.code);
                    }
                    if (kev.key != KeyCode::Unknown) {
                        pending_events_.push_back(kev);
                    }
                }
            } else if (ie.type == EV_SYN && ie.code == SYN_MT_REPORT && it->is_touch) {
                it->saw_mt_sync = true;
            } else if (ie.type == EV_SYN && ie.code == SYN_REPORT && it->is_touch) {
                // Protocol A fallback when neither ABS_MT_TRACKING_ID nor BTN_TOUCH is used.
                if (!it->uses_tracking_id && !it->uses_btn_touch) {
                    if (it->saw_position_in_frame && !it->touch_down) {
                        it->touch_down = true;
                        it->pending_down = true;
                    } else if (it->saw_mt_sync && !it->saw_position_in_frame &&
                               !it->saw_contact_in_frame && it->touch_down) {
                        it->touch_down = false;
                        it->pending_up = true;
                    }
                }
                it->saw_contact_in_frame = false;
                it->saw_mt_sync = false;
                it->saw_position_in_frame = false;

                int tx = 0;
                int ty = 0;
                transform_touch(it->cur_x, it->cur_y, *it, tx, ty);

                if (it->pending_down) {
                    it->pending_down = false;
                    it->pending_move = false;
                    if (it->debug_events_logged < 20) {
                        ++it->debug_events_logged;
                        std::fprintf(stderr, "[KoboInput] TouchDown raw=(%d,%d) -> (%d,%d)\n",
                                     it->cur_x, it->cur_y, tx, ty);
                    }
                    pending_events_.push_back(
                        {InputEventType::TouchDown, tx, ty, 0, KeyCode::Unknown, 0, ts_ms});
                } else if (it->pending_move && it->touch_down) {
                    it->pending_move = false;
                    pending_events_.push_back(
                        {InputEventType::TouchMove, tx, ty, 0, KeyCode::Unknown, 0, ts_ms});
                }
                if (it->pending_up) {
                    it->pending_up = false;
                    it->pending_move = false;
                    if (it->debug_events_logged < 20) {
                        ++it->debug_events_logged;
                        std::fprintf(stderr, "[KoboInput] TouchUp raw=(%d,%d) -> (%d,%d)\n",
                                     it->cur_x, it->cur_y, tx, ty);
                    }
                    pending_events_.push_back(
                        {InputEventType::TouchUp, tx, ty, 0, KeyCode::Unknown, 0, ts_ms});
                }
            }
        }
    }

    if (!pending_events_.empty()) {
        out = pending_events_.front();
        pending_events_.pop_front();
        return true;
    }
    return false;
}

}  // namespace tome::hal::kobo

#endif  // TOME_HAS_KOBO_HAL
