#ifdef TOME_HAS_KOBO_HAL

#include "hal/kobo/kobo_hal.hpp"

#include <sys/stat.h>

#include <algorithm>
#include <fstream>
#include <vector>

namespace tome::hal::kobo {
namespace {

bool file_exists(const std::string& p) {
    struct stat st{};
    return stat(p.c_str(), &st) == 0;
}

}  // namespace

KoboFrontlight::KoboFrontlight() { init(); }

bool KoboFrontlight::init() {
    const std::vector<std::pair<std::string, std::string>> bright_candidates = {
        {"/sys/class/backlight/mxc_msp430.0/brightness",
         "/sys/class/backlight/mxc_msp430.0/max_brightness"},
        {"/sys/class/backlight/aw99703-bl/brightness",
         "/sys/class/backlight/aw99703-bl/max_brightness"},
        {"/sys/class/backlight/lm3630a_led1b/brightness",
         "/sys/class/backlight/lm3630a_led1b/max_brightness"},
        {"/sys/class/leds/lm3630a_led1b/brightness",
         "/sys/class/leds/lm3630a_led1b/max_brightness"},
    };
    const std::vector<std::pair<std::string, std::string>> warm_candidates = {
        {"/sys/class/backlight/lm3630a_led/color",
         ""},
        {"/sys/class/leds/aw99703-bl-warm/brightness",
         "/sys/class/leds/aw99703-bl-warm/max_brightness"},
        {"/sys/class/backlight/lm3630a_led1a/brightness",
         "/sys/class/backlight/lm3630a_led1a/max_brightness"},
        {"/sys/class/leds/tlc5947_bl/brightness",
         "/sys/class/leds/tlc5947_bl/max_brightness"},
    };

    for (const auto& [bp, mp] : bright_candidates) {
        if (file_exists(bp)) {
            bright_path_ = bp;
            bright_max_path_ = mp;
            bright_max_ = read_sysfs_int(mp, 100);
            bright_direct_ = (bright_max_ == 100);
            break;
        }
    }
    for (const auto& [wp, mp] : warm_candidates) {
        if (file_exists(wp)) {
            warm_path_ = wp;
            warm_max_path_ = mp;
            if (wp == "/sys/class/backlight/lm3630a_led/color") {
                // Kobo Monza natural light mixer: 0 (warmest) .. 10 (coolest), inverted.
                warm_max_ = 10;
                warm_inverted_ = true;
            } else {
                warm_max_ = read_sysfs_int(mp, 255);
                warm_inverted_ = false;
            }
            break;
        }
    }

    return !bright_path_.empty();
}

bool KoboFrontlight::write_sysfs_int(const std::string& path, int value) {
    if (path.empty()) return false;
    std::ofstream out(path);
    if (!out) return false;
    out << value << "\n";
    return static_cast<bool>(out);
}

int KoboFrontlight::read_sysfs_int(const std::string& path, int fallback) {
    if (path.empty()) return fallback;
    std::ifstream in(path);
    int val = fallback;
    if (in >> val) return val > 0 ? val : fallback;
    return fallback;
}

void KoboFrontlight::set_brightness(int pct) {
    brightness_ = std::clamp(pct, 0, 100);
    int pwm = bright_direct_ ? brightness_ : perceptual_pwm(brightness_, bright_max_);
    write_sysfs_int(bright_path_, pwm);
}

void KoboFrontlight::set_warmth(int pct) {
    warmth_ = std::clamp(pct, 0, 100);
    if (warm_inverted_) {
        int val = warm_max_ - (warmth_ * warm_max_ + 50) / 100;
        write_sysfs_int(warm_path_, std::clamp(val, 0, warm_max_));
    } else {
        int pwm = perceptual_pwm(warmth_, warm_max_);
        write_sysfs_int(warm_path_, pwm);
    }
}

}  // namespace tome::hal::kobo

#endif  // TOME_HAS_KOBO_HAL
