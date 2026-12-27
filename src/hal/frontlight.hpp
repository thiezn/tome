#pragma once

#include <algorithm>
#include <cmath>

namespace tome::hal {

class FrontlightHAL {
public:
    virtual ~FrontlightHAL() = default;

    virtual int brightness() const = 0;
    virtual void set_brightness(int pct) = 0;
    virtual int step_brightness(int delta = 10) {
        set_brightness(brightness() + delta);
        return brightness();
    }

    virtual int warmth() const = 0;
    virtual void set_warmth(int pct) = 0;
    virtual int step_warmth(int delta = 10) {
        set_warmth(warmth() + delta);
        return warmth();
    }

    // Gamma 2.2 perceptual PWM mapping from [0, 100] percent to [0, max_pwm].
    static int perceptual_pwm(int pct, int max_pwm) {
        int clamped = std::clamp(pct, 0, 100);
        if (clamped == 0 || max_pwm <= 0) return 0;
        double normalized = static_cast<double>(clamped) / 100.0;
        int val = static_cast<int>(std::lround(std::pow(normalized, 2.2) * max_pwm));
        return std::clamp(val, 1, max_pwm);
    }
};

}  // namespace tome::hal
