// Shared, hardware-independent configuration of the cold-chain node.
// Mirrors fleet/coldchain_sim/fsm.py::Thresholds (kept in sync by tests on both sides).
#pragma once
#include <cstdint>

namespace cc {

struct Thresholds {
    float temp_min_c = 2.0f;        // WHO vaccine storage band 2..8 C
    float temp_max_c = 8.0f;
    float temp_crit_high_c = 12.0f; // immediate breach
    float temp_freeze_c = 0.0f;     // freezing destroys adsorbed vaccines -> immediate breach
    float setpoint_c = 5.0f;
    float comp_on_above_c = 6.0f;   // thermostat hysteresis band
    float comp_off_below_c = 3.5f;
    uint32_t excursion_ms = 20000;  // demo profile (production: 30 min, see docs/requirements.md)
    uint32_t door_warn_ms = 10000;
    uint32_t door_breach_ms = 30000;
    uint32_t recovery_ms = 15000;
};

// Vibration / TinyML front-end
constexpr int kVibSampleRateHz = 1000;
constexpr int kVibWindow = 256;
constexpr int kNumFeatures = 8;
constexpr int kNumClasses = 3;      // normal, imbalance, bearing_wear
constexpr float kRotorHz = 50.0f;   // compressor shaft speed (3000 rpm)
constexpr float kBpfoHz = 157.0f;   // bearing outer-race defect frequency (~3.14x)

}  // namespace cc
