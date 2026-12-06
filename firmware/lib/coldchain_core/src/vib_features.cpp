#include "vib_features.h"

#include <cmath>

namespace cc {

float goertzel_amplitude(const float* x, int n, float f, float fs) {
    const double w = 2.0 * M_PI * f / fs;
    const double coeff = 2.0 * std::cos(w);
    double s1 = 0.0, s2 = 0.0;
    for (int i = 0; i < n; ++i) {
        const double s0 = x[i] + coeff * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    const double power = s1 * s1 + s2 * s2 - coeff * s1 * s2;
    return static_cast<float>(2.0 * std::sqrt(power > 0 ? power : 0) / n);
}

void extract_features(const float* x, int n, float fs, float out[kNumFeatures]) {
    double mean = 0, sq = 0, peak = 0;
    for (int i = 0; i < n; ++i) {
        mean += x[i];
        sq += static_cast<double>(x[i]) * x[i];
        const double a = std::fabs(x[i]);
        if (a > peak) peak = a;
    }
    mean /= n;
    const double rms = std::sqrt(sq / n);
    double m2 = 0, m4 = 0, d2 = 0;
    for (int i = 0; i < n; ++i) {
        const double d = x[i] - mean;
        m2 += d * d;
        m4 += d * d * d * d;
        if (i > 0) { const double df = x[i] - x[i - 1]; d2 += df * df; }
    }
    m2 /= n; m4 /= n;
    out[0] = static_cast<float>(rms);
    out[1] = static_cast<float>(peak);
    out[2] = static_cast<float>(rms > 1e-9 ? peak / rms : 0.0);
    out[3] = static_cast<float>(m2 > 1e-12 ? m4 / (m2 * m2) : 0.0);
    out[4] = goertzel_amplitude(x, n, kRotorHz, fs);
    out[5] = goertzel_amplitude(x, n, 2.0f * kRotorHz, fs);
    out[6] = goertzel_amplitude(x, n, kBpfoHz, fs);
    out[7] = static_cast<float>(n > 1 ? std::sqrt(d2 / (n - 1)) : 0.0);
}

}  // namespace cc
