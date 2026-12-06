#include "vib_synth.h"

#include <cmath>

namespace cc {

float VibSynth::uniform() {
    state_ ^= state_ << 13; state_ ^= state_ >> 17; state_ ^= state_ << 5;
    return (state_ >> 8) * (1.0f / 16777216.0f);
}

float VibSynth::gauss() {
    float u1 = uniform(); if (u1 < 1e-7f) u1 = 1e-7f;
    const float u2 = uniform();
    return std::sqrt(-2.0f * std::log(u1)) * std::cos(2.0f * static_cast<float>(M_PI) * u2);
}

void VibSynth::from_knob(float knob, VibMode& mode, float& severity) {
    if (knob < 0) knob = 0; if (knob > 1) knob = 1;
    if (knob < 1.0f / 3) { mode = VibMode::NORMAL; severity = 0; }
    else if (knob < 2.0f / 3) { mode = VibMode::IMBALANCE; severity = (knob - 1.0f / 3) * 3; }
    else { mode = VibMode::BEARING_WEAR; severity = (knob - 2.0f / 3) * 3; }
}

void VibSynth::generate(VibMode mode, float sev, float* x, int n, float fs) {
    const float f_rot = kRotorHz * (0.97f + 0.06f * uniform());
    const float phase1 = 2 * static_cast<float>(M_PI) * uniform();
    const float phase2 = 2 * static_cast<float>(M_PI) * uniform();
    float a1 = 0.08f + 0.07f * uniform();          // healthy 1x
    const float a2 = 0.01f + 0.02f * uniform();    // healthy 2x
    float noise = 0.02f + 0.02f * uniform();
    float imp_amp = 0.0f;
    if (mode == VibMode::IMBALANCE) a1 += 0.04f + 0.6f * sev;        // early-stage overlaps healthy
    if (mode == VibMode::BEARING_WEAR) { imp_amp = 0.04f + 0.85f * sev; noise += 0.01f; }
    const int knock_at = (uniform() < 0.2f) ? static_cast<int>(uniform() * n) : -1;  // door slam / bump
    const float knock_amp = 0.2f + 0.4f * uniform();

    const float bpfo = kBpfoHz * f_rot / kRotorHz;
    const float period = fs / bpfo;                // samples between defect impacts
    float next_impact = period * uniform();
    float ring = 0.0f;                             // decaying 400 Hz structural resonance
    int since = 0;
    const float decay = std::exp(-1.0f / (0.004f * fs));
    for (int i = 0; i < n; ++i) {
        const float t = i / fs;
        float v = a1 * std::sin(2 * static_cast<float>(M_PI) * f_rot * t + phase1)
                + a2 * std::sin(4 * static_cast<float>(M_PI) * f_rot * t + phase2)
                + noise * gauss();
        if (knock_at >= 0 && i >= knock_at) {
            const int k = i - knock_at;
            v += knock_amp * std::exp(-k / (0.004f * fs)) * std::sin(2 * static_cast<float>(M_PI) * 400.0f * k / fs);
        }
        if (imp_amp > 0) {
            if (i >= next_impact) { ring = imp_amp * (0.8f + 0.4f * uniform()); since = 0; next_impact += period; }
            v += ring * std::sin(2 * static_cast<float>(M_PI) * 400.0f * since / fs);
            ring *= decay; ++since;
        }
        x[i] = v;
    }
}

}  // namespace cc
