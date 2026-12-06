// JSON (de)serialisation of the device contract. Portable (ArduinoJson 7) so the payload
// schema is unit-tested natively and stays identical to the Python fleet simulator.
#pragma once
#include <cstddef>
#include <cstdint>

#include "fsm.h"

namespace cc {

struct Telemetry {
    const char* device;
    uint32_t seq;
    int64_t ts_ms;          // epoch ms (SNTP); 0 if clock not yet synced
    float temp_c;
    float hum_pct;
    bool door;
    bool compressor;
    State state;
    Reason reason;
    float vib_rms;
    const char* anomaly;    // class label from the TinyML model
    float anomaly_score;    // 1 - P(normal)
    float lat, lon;         // fixed depot location for the ESP32 nodes
    const char* driver_id;
    const char* fw;
    bool buffered;
    uint16_t buf_depth;
    int32_t infer_us;       // on-device inference latency
};

struct AlertMsg {
    const char* device;
    uint32_t seq;
    int64_t ts_ms;
    State from, to;
    Reason reason;
    float temp_c;
};

// Return number of bytes written (excluding NUL), 0 on overflow.
size_t to_json(const Telemetry& t, char* out, size_t cap);
size_t to_json(const AlertMsg& a, char* out, size_t cap);

// Semantic-version comparison "1.2.10" > "1.2.9". Returns -1/0/1, or -2 if malformed.
int semver_cmp(const char* a, const char* b);

}  // namespace cc
