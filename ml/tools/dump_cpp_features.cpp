// Host tool: generate windows with the FIRMWARE's C++ VibSynth + feature extractor and print
// CSV (label,f0..f7). ml/validate_firmware_signals.py feeds them to the int8 model, proving the
// on-device signal path is in-distribution for the trained model.
#include <cstdio>
#include "vib_synth.h"
#include "vib_features.h"
using namespace cc;
int main() {
    VibSynth s(2024);
    float x[kVibWindow], f[kNumFeatures];
    for (int mode = 0; mode < 3; ++mode)
        for (int k = 0; k < 400; ++k) {
            const float sev = (k % 100) / 100.0f;
            s.generate(static_cast<VibMode>(mode), sev, x, kVibWindow, kVibSampleRateHz);
            extract_features(x, kVibWindow, kVibSampleRateHz, f);
            printf("%d", mode);
            for (int i = 0; i < kNumFeatures; ++i) printf(",%.7g", f[i]);
            printf("\n");
        }
}
