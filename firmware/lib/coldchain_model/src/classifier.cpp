#include "classifier.h"

#include <Arduino.h>
#include <esp_timer.h>

#include <cmath>

#include "model_data.h"
#include "model_meta.h"
#include "tensorflow/lite/micro/micro_interpreter.h"
#include "tensorflow/lite/micro/micro_mutable_op_resolver.h"
#include "tensorflow/lite/schema/schema_generated.h"

namespace ccml {

namespace {
constexpr int kArenaSize = 8 * 1024;
alignas(16) uint8_t g_arena[kArenaSize];
tflite::MicroInterpreter* g_interp = nullptr;
}  // namespace

bool VibClassifier::begin() {
    const tflite::Model* model = tflite::GetModel(g_model_data);
    if (model->version() != TFLITE_SCHEMA_VERSION) {
        log_e("model schema %lu != %d", model->version(), TFLITE_SCHEMA_VERSION);
        return false;
    }
    // Only the two kernels the model needs -> minimal flash footprint
    static tflite::MicroMutableOpResolver<2> resolver;
    resolver.AddFullyConnected();
    resolver.AddSoftmax();
    static tflite::MicroInterpreter interp(model, resolver, g_arena, kArenaSize);
    if (interp.AllocateTensors() != kTfLiteOk) { log_e("AllocateTensors failed"); return false; }
    g_interp = &interp;
    arena_used_ = static_cast<int>(interp.arena_used_bytes());
    ready_ = true;
    log_i("TinyML ready: model %u B, arena %d B", g_model_data_len, arena_used_);
    return true;
}

bool VibClassifier::predict(const float f[8], Prediction& out) {
    if (!ready_) return false;
    const int64_t t0 = esp_timer_get_time();
    TfLiteTensor* in = g_interp->input(0);
    for (int i = 0; i < kFeatures; ++i) {
        const float z = (f[i] - kFeatMean[i]) / kFeatStd[i];                 // standardise
        int q = static_cast<int>(std::lround(z / kInScale)) + kInZero;      // quantise
        in->data.int8[i] = static_cast<int8_t>(q < -128 ? -128 : q > 127 ? 127 : q);
    }
    if (g_interp->Invoke() != kTfLiteOk) return false;
    const TfLiteTensor* o = g_interp->output(0);
    int best = 0;
    for (int c = 0; c < kClasses; ++c) {
        out.probs[c] = (o->data.int8[c] - kOutZero) * kOutScale;             // dequantise
        if (out.probs[c] > out.probs[best]) best = c;
    }
    out.cls = best;
    out.label = kClassNames[best];
    out.anomaly_score = 1.0f - out.probs[0];
    out.infer_us = static_cast<int32_t>(esp_timer_get_time() - t0);
    return true;
}

}  // namespace ccml
