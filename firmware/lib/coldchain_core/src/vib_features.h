// Vibration feature extraction for the TinyML compressor-health classifier.
// The exact same maths is implemented in ml/features.py; a golden-vector unit test
// (test/test_native/test_features) proves both produce identical features.
#pragma once
#include "cc_config.h"

namespace cc {

// features[0] rms            features[4] amplitude @ 1x shaft speed (Goertzel)
// features[1] peak |x|       features[5] amplitude @ 2x shaft speed
// features[2] crest factor   features[6] amplitude @ bearing defect freq (BPFO)
// features[3] kurtosis       features[7] rms of first difference (high-frequency energy)
void extract_features(const float* x, int n, float sample_rate_hz, float out[kNumFeatures]);

float goertzel_amplitude(const float* x, int n, float freq_hz, float sample_rate_hz);

}  // namespace cc
