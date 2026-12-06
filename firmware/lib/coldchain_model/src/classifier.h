// On-device TinyML inference (TensorFlow Lite Micro, int8) for compressor health.
#pragma once
#include <cstdint>

namespace ccml {

struct Prediction {
    int cls = 0;                 // 0 normal, 1 imbalance, 2 bearing_wear
    const char* label = "normal";
    float probs[3] = {1, 0, 0};
    float anomaly_score = 0;     // 1 - P(normal)
    int32_t infer_us = 0;
};

class VibClassifier {
public:
    bool begin();                                    // allocates tensors in a static arena
    bool predict(const float features[8], Prediction& out);
    int arena_used() const { return arena_used_; }

private:
    int arena_used_ = 0;
    bool ready_ = false;
};

}  // namespace ccml
