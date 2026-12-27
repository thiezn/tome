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
#include <cerrno>
#include <cstdio>
#include <cstring>

#ifndef MT_TOOL_FINGER
#define MT_TOOL_FINGER 0
#endif
#ifndef MT_TOOL_PEN
#define MT_TOOL_PEN 1
#endif
#ifndef MT_TOOL_PALM
#define MT_TOOL_PALM 2
#endif
#ifndef BTN_TOOL_PEN
#define BTN_TOOL_PEN 0x140
#endif
#ifndef BTN_TOOL_RUBBER
#define BTN_TOOL_RUBBER 0x141
#endif
#ifndef BTN_STYLUS
#define BTN_STYLUS 0x14b
#endif
#ifndef BTN_STYLUS2
#define BTN_STYLUS2 0x14c
#endif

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

void KoboInput::close_device_at(std::size_t idx) {
    if (idx >= devices_.size()) return;
    auto& d = devices_[idx];
    if (d.fd >= 0) {
        if (d.grabbed) {
            (void)ioctl(d.fd, EVIOCGRAB, 0);
            d.grabbed = false;
        }
        if (epoll_fd_ >= 0) epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, d.fd, nullptr);
        close(d.fd);
        d.fd = -1;
    }
    devices_.erase(devices_.begin() + static_cast<std::ptrdiff_t>(idx));
}

void KoboInput::close_all() {
    for (auto& d : devices_) {
        if (d.fd >= 0) {
            if (d.grabbed) {
                (void)ioctl(d.fd, EVIOCGRAB, 0);
                d.grabbed = false;
            }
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
        inotify_add_watch(inotify_fd_, "/dev/input", IN_CREATE | IN_DELETE | IN_ATTRIB);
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
    struct input_id id{};
    if (ioctl(fd, EVIOCGID, &id) == 0 && id.bustype == BUS_BLUETOOTH) {
        dev.is_bt_hid = true;
    }
    if (!dev.is_bt_hid) {
        dev.is_bt_hid = (lname.find("8bitdo") != std::string::npos ||
                         lname.find("bluetooth") != std::string::npos ||
                         lname.find("gamepad") != std::string::npos ||
                         lname.find("keyboard") != std::string::npos);
    }
    if (!dev.is_bt_hid) {
        auto slash = path.rfind('/');
        std::string ev_name = (slash != std::string::npos) ? path.substr(slash + 1) : path;
        std::string sys_path = "/sys/class/input/" + ev_name;
        char link_buf[512] = {};
        ssize_t link_len = readlink(sys_path.c_str(), link_buf, sizeof(link_buf) - 1);
        if (link_len > 0) {
            link_buf[link_len] = '\0';
            if (std::strstr(link_buf, "uhid") != nullptr ||
                std::strstr(link_buf, "bluetooth") != nullptr) {
                dev.is_bt_hid = true;
            }
        }
    }

    bool is_accel = (lname.find("kx122") != std::string::npos ||
                     lname.find("accel") != std::string::npos ||
                     lname.find("gyro") != std::string::npos ||
                     lname.find("mma8") != std::string::npos);
    dev.is_accel = is_accel;

    unsigned long ev_bits[(EV_MAX / (8 * sizeof(unsigned long))) + 1] = {};
    unsigned long abs_bits[(ABS_MAX / (8 * sizeof(unsigned long))) + 1] = {};
    unsigned long key_bits[(KEY_MAX / (8 * sizeof(unsigned long))) + 1] = {};

    (void)ioctl(fd, EVIOCGBIT(0, sizeof(ev_bits)), ev_bits);
    bool has_ev_key = test_bit(ev_bits, EV_KEY);
    if (!is_accel && has_ev_key) {
        (void)ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(key_bits)), key_bits);
        dev.uses_btn_touch = test_bit(key_bits, BTN_TOUCH);
        dev.is_stylus = test_bit(key_bits, BTN_TOOL_PEN) ||
                        test_bit(key_bits, BTN_TOOL_RUBBER) ||
                        test_bit(key_bits, BTN_STYLUS);
    }
    if (!is_accel && test_bit(ev_bits, EV_ABS) &&
        ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(abs_bits)), abs_bits) >= 0) {
        bool has_mt_x = test_bit(abs_bits, ABS_MT_POSITION_X);
        bool has_abs_x = test_bit(abs_bits, ABS_X);
        if (test_bit(abs_bits, ABS_PRESSURE)) {
            input_absinfo ap{};
            if (ioctl(fd, EVIOCGABS(ABS_PRESSURE), &ap) >= 0 && ap.maximum > 0) {
                dev.max_pressure = ap.maximum;
            }
        }
        if (has_mt_x || (has_abs_x && (dev.uses_btn_touch || dev.is_stylus))) {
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

    // Skip pure non-accel sensors with no touch, stylus, and no keys.
    if (!dev.is_accel && !dev.is_touch && !dev.is_stylus && !dev.is_bt_hid && !has_ev_key) {
        std::fprintf(stderr, "[KoboInput] skipping %s name='%s'\n",
                     dev.path.c_str(), dev.name.c_str());
        close(fd);
        return;
    }

    // Acquire exclusive grab so Nickel or background daemons cannot intercept events.
    if (ioctl(fd, EVIOCGRAB, 1) == 0) {
        dev.grabbed = true;
    } else {
        std::fprintf(stderr, "[KoboInput] WARN EVIOCGRAB(%s) failed: %s\n",
                     dev.path.c_str(), std::strerror(errno));
    }

    epoll_event ev{};
    ev.events = EPOLLIN;
    ev.data.fd = fd;
    if (epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, fd, &ev) < 0) {
        if (dev.grabbed) (void)ioctl(fd, EVIOCGRAB, 0);
        close(fd);
        return;
    }

    std::fprintf(stderr,
                 "[KoboInput] opened %s name='%s' grab=%d touch=%d stylus=%d bt=%d accel=%d x=[%d..%d] y=[%d..%d] tid=%d btn_touch=%d fb_rotate=%d\n",
                 dev.path.c_str(), dev.name.c_str(), dev.grabbed ? 1 : 0,
                 dev.is_touch ? 1 : 0, dev.is_stylus ? 1 : 0, dev.is_bt_hid ? 1 : 0,
                 dev.is_accel ? 1 : 0,
                 dev.min_x, dev.max_x, dev.min_y, dev.max_y,
                 dev.uses_tracking_id ? 1 : 0, dev.uses_btn_touch ? 1 : 0, fb_rotate_);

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
    transform_kobo_monza_touch(raw_x, raw_y, dev.min_x, dev.max_x, dev.min_y, dev.max_y,
                               width_, height_, rotation_, out_x, out_y, fb_rotate_);
}

KeyCode KoboInput::map_physical_key(uint16_t code) const {
    return map_kobo_physical_key(code, rotation_, fb_rotate_);
}

void KoboInput::drain_events() {
    pending_events_.clear();
    input_event ie{};
    palm_filter_.reset();
    for (auto& d : devices_) {
        if (d.fd >= 0) {
            while (read(d.fd, &ie, sizeof(ie)) == static_cast<ssize_t>(sizeof(ie))) {
            }
        }
        if (d.is_touch || d.is_stylus) {
            d.touch_down = false;
            d.pending_down = false;
            d.pending_up = false;
            d.pending_move = false;
            d.saw_contact_in_frame = false;
            d.saw_mt_sync = false;
            d.saw_position_in_frame = false;
            d.pen_in_range = false;
            d.pen_is_eraser = false;
            d.mt_tool_type = MT_TOOL_FINGER;
            d.current_slot = 0;
        }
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

        if (events[i].events & (EPOLLHUP | EPOLLERR)) {
            std::size_t idx = static_cast<std::size_t>(std::distance(devices_.begin(), it));
            std::fprintf(stderr, "[KoboInput] device disconnected: %s\n", it->path.c_str());
            close_device_at(idx);
            continue;
        }

        input_event ie{};
        bool disconnect = false;
        while (true) {
            ssize_t r = read(fd, &ie, sizeof(ie));
            if (r < 0) {
                if (errno == ENODEV) disconnect = true;
                break;
            }
            if (r != static_cast<ssize_t>(sizeof(ie))) break;
            uint64_t ts_ms = static_cast<uint64_t>(ie.time.tv_sec) * 1000ULL +
                             static_cast<uint64_t>(ie.time.tv_usec) / 1000ULL;

            if (ie.type == EV_ABS && it->is_bt_hid && !it->is_touch && !it->is_stylus) {
                uint16_t mapped_code = 0;
                if (ie.code == ABS_HAT0X) {
                    if (ie.value < 0) mapped_code = 105;       // KEY_LEFT
                    else if (ie.value > 0) mapped_code = 106;  // KEY_RIGHT
                } else if (ie.code == ABS_HAT0Y) {
                    if (ie.value < 0) mapped_code = 103;       // KEY_UP
                    else if (ie.value > 0) mapped_code = 108;  // KEY_DOWN
                }
                if (mapped_code != 0) {
                    std::fprintf(stderr, "[KoboInput] BT HID hat dev='%s' axis=%u val=%d -> code=%u\n",
                                 it->name.c_str(), static_cast<unsigned int>(ie.code),
                                 ie.value, static_cast<unsigned int>(mapped_code));
                    InputEvent kev{};
                    kev.type = InputEventType::BluetoothHidKey;
                    kev.raw_code = mapped_code;
                    kev.key = BluetoothHAL::map_8bitdo_keycode(mapped_code);
                    kev.timestamp_ms = ts_ms;
                    pending_events_.push_back(kev);
                }
                continue;
            }
            if (ie.type == EV_ABS && (it->is_touch || it->is_stylus)) {
                if (ie.code == ABS_MT_SLOT) {
                    it->current_slot = ie.value;
                    continue;
                }
                if (it->current_slot != 0) continue;

                if (ie.code == ABS_MT_TOOL_TYPE) {
                    it->mt_tool_type = ie.value;
                    if (ie.value == MT_TOOL_PEN) {
                        it->is_stylus = true;
                        it->pen_in_range = true;
                        palm_filter_.on_pen_event(ts_ms, true);
                    }
                } else if (ie.code == ABS_MT_POSITION_X || ie.code == ABS_X) {
                    it->cur_x = ie.value;
                    it->saw_position_in_frame = true;
                    it->pending_move = true;
                } else if (ie.code == ABS_MT_POSITION_Y || ie.code == ABS_Y) {
                    it->cur_y = ie.value;
                    it->saw_position_in_frame = true;
                    it->pending_move = true;
                } else if (ie.code == ABS_PRESSURE) {
                    it->cur_pressure = (it->max_pressure > 0)
                                           ? std::clamp((ie.value * 1024) / it->max_pressure, 0, 1024)
                                           : ie.value;
                    if (it->is_stylus && it->pen_in_range) {
                        palm_filter_.on_pen_event(ts_ms, true);
                        if (ie.value > 0 && !it->touch_down) {
                            it->touch_down = true;
                            it->pending_down = true;
                        } else if (ie.value == 0 && it->touch_down && !it->uses_btn_touch) {
                            it->touch_down = false;
                            it->pending_up = true;
                        }
                    }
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
                        it->mt_tool_type = MT_TOOL_FINGER;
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
                if ((ie.code == BTN_TOOL_PEN || ie.code == BTN_TOOL_RUBBER) &&
                    (it->is_stylus || it->is_touch)) {
                    it->is_stylus = true;
                    bool active = (ie.value != 0);
                    it->pen_in_range = active;
                    if (ie.code == BTN_TOOL_RUBBER && active) {
                        it->pen_is_eraser = true;
                    } else if (ie.code == BTN_TOOL_PEN && active) {
                        it->pen_is_eraser = false;
                    }
                    palm_filter_.on_pen_event(ts_ms, active);
                    if (!active && it->touch_down) {
                        it->touch_down = false;
                        it->pending_up = true;
                    }
                } else if (ie.code == BTN_STYLUS || ie.code == BTN_STYLUS2) {
                    it->is_stylus = true;
                    it->pen_is_eraser = (ie.value != 0);
                    palm_filter_.on_pen_event(ts_ms, it->pen_in_range || (ie.value != 0));
                } else if (ie.code == BTN_TOUCH && (it->is_touch || it->is_stylus)) {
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
                        if (ie.value == 1) {
                            std::fprintf(stderr, "[KoboInput] BT HID key dev='%s' code=%u\n",
                                         it->name.c_str(), static_cast<unsigned int>(ie.code));
                        }
                        kev.type = (ie.value == 1) ? InputEventType::BluetoothHidKey
                                                   : InputEventType::KeyRelease;
                        kev.key = BluetoothHAL::map_8bitdo_keycode(ie.code);
                        pending_events_.push_back(kev);
                    } else {
                        kev.type = (ie.value == 1) ? InputEventType::KeyPress
                                                   : InputEventType::KeyRelease;
                        kev.key = map_physical_key(ie.code);
                        if (kev.key != KeyCode::Unknown) {
                            pending_events_.push_back(kev);
                        }
                    }
                }
            } else if (it->is_accel && ie.type == EV_MSC && ie.code == MSC_RAW) {
                int target_deg = 0;
                if (map_kobo_accel_msc_raw(ie.value, target_deg)) {
                    std::fprintf(stderr,
                                 "[KoboInput] accel MSC_RAW=0x%x -> orientation=%d\n",
                                 static_cast<unsigned int>(ie.value), target_deg);
                    InputEvent oev{};
                    oev.type = InputEventType::OrientationChanged;
                    oev.timestamp_ms = ts_ms;
                    oev.orientation_deg = target_deg;
                    pending_events_.push_back(oev);
                }
            } else if (ie.type == EV_SYN && ie.code == SYN_MT_REPORT && it->is_touch) {
                it->saw_mt_sync = true;
            } else if (ie.type == EV_SYN && ie.code == SYN_REPORT && (it->is_touch || it->is_stylus)) {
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

                const bool is_pen_event =
                    (it->is_stylus && (it->pen_in_range || it->mt_tool_type == MT_TOOL_PEN));

                // Palm rejection: suppress MT_TOOL_FINGER and MT_TOOL_PALM while pen is active/cooling down.
                if (!is_pen_event &&
                    palm_filter_.should_suppress_finger(ts_ms, it->mt_tool_type)) {
                    it->pending_down = false;
                    it->pending_move = false;
                    it->pending_up = false;
                    continue;
                }

                if (it->pending_down) {
                    it->pending_down = false;
                    it->pending_move = false;
                    if (is_pen_event) {
                        palm_filter_.on_pen_event(ts_ms, true);
                        pending_events_.push_back({InputEventType::StylusDown, tx, ty, 0,
                                                   KeyCode::Unknown, 0, ts_ms,
                                                   it->cur_pressure, it->pen_is_eraser});
                    } else {
                        if (it->debug_events_logged < 20) {
                            ++it->debug_events_logged;
                            std::fprintf(stderr, "[KoboInput] TouchDown raw=(%d,%d) -> (%d,%d)\n",
                                         it->cur_x, it->cur_y, tx, ty);
                        }
                        pending_events_.push_back(
                            {InputEventType::TouchDown, tx, ty, 0, KeyCode::Unknown, 0, ts_ms});
                    }
                } else if (it->pending_move && it->touch_down) {
                    it->pending_move = false;
                    if (is_pen_event) {
                        palm_filter_.on_pen_event(ts_ms, true);
                        pending_events_.push_back({InputEventType::StylusMove, tx, ty, 0,
                                                   KeyCode::Unknown, 0, ts_ms,
                                                   it->cur_pressure, it->pen_is_eraser});
                    } else {
                        pending_events_.push_back(
                            {InputEventType::TouchMove, tx, ty, 0, KeyCode::Unknown, 0, ts_ms});
                    }
                }
                if (it->pending_up) {
                    it->pending_up = false;
                    it->pending_move = false;
                    if (is_pen_event) {
                        palm_filter_.on_pen_event(ts_ms, it->pen_in_range);
                        pending_events_.push_back({InputEventType::StylusUp, tx, ty, 0,
                                                   KeyCode::Unknown, 0, ts_ms,
                                                   0, it->pen_is_eraser});
                    } else {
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
        if (disconnect) {
            std::size_t idx = static_cast<std::size_t>(std::distance(devices_.begin(), it));
            close_device_at(idx);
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
