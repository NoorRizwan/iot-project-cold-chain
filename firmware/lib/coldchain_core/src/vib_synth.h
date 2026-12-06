// Physics-inspired compressor vibration synthesiser (simulation stand-in for an
// accelerometer such as the MPU6050/ADXL345 sampled at 1 kHz).
// Same signal model as ml/dataset.py, so the on-device model sees in-distribution data.
#pragma once
#include <cstdint>

#include "cc_config.h"

namespace cc {

enum class VibMode : uint8_t { NORMAL = 0, IMBALANCE = 1, BEARING_WEAR = 2 };

class VibSynth {
public:
    explicit VibSynth(uint32_t seed = 12345) : state_(seed ? seed : 1) {}
    // severity in [0,1] scales the fault signature
    void generate(VibMode mode, float severity, float* out, int n, float fs);
    // Maps a 0..1 knob (Wokwi potentiometer) to mode+severity: 3 equal zones
    static void from_knob(float knob, VibMode& mode, float& severity);

private:
    float uniform();            // [0,1)
    float gauss();              // N(0,1), Box-Muller
    uint32_t state_;            // xorshift32
};

}  // namespace cc
