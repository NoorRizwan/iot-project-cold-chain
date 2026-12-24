// Hysteresis for the TinyML anomaly flag: one noisy window (e.g. a door slam) must not
// trip the alarm, and a real fault must not flicker on/off. Three windows are required because two still
// gave about ten false maintenance warnings per van and day (see ml/robustness.py).
#pragma once
#include <cstdint>

namespace cc {

class AnomalyDebouncer {
public:
    AnomalyDebouncer(float on_thr = 0.6f, float off_thr = 0.4f, uint8_t on_count = 3, uint8_t off_count = 3)
        : on_thr_(on_thr), off_thr_(off_thr), on_n_(on_count), off_n_(off_count) {}

    bool update(float score) {
        if (!active_) {
            hits_ = score > on_thr_ ? hits_ + 1 : 0;
            if (hits_ >= on_n_) { active_ = true; hits_ = 0; }
        } else {
            hits_ = score < off_thr_ ? hits_ + 1 : 0;
            if (hits_ >= off_n_) { active_ = false; hits_ = 0; }
        }
        return active_;
    }
    bool active() const { return active_; }

private:
    float on_thr_, off_thr_;
    uint8_t on_n_, off_n_, hits_ = 0;
    bool active_ = false;
};

}  // namespace cc
