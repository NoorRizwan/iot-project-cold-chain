#include "telemetry.h"

#include <ArduinoJson.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace cc {

static float r2(float v) { return std::round(v * 100.0f) / 100.0f; }

size_t to_json(const Telemetry& t, char* out, size_t cap) {
    JsonDocument d;
    d["v"] = 1;
    d["device"] = t.device;
    d["seq"] = t.seq;
    d["ts"] = t.ts_ms;
    if (std::isnan(t.temp_c)) d["temp_c"] = nullptr; else d["temp_c"] = r2(t.temp_c);
    if (std::isnan(t.hum_pct)) d["hum_pct"] = nullptr; else d["hum_pct"] = std::round(t.hum_pct * 10) / 10;
    d["door"] = t.door;
    d["compressor"] = t.compressor;
    d["state"] = to_str(t.state);
    d["reason"] = to_str(t.reason);
    d["vib_rms"] = std::round(t.vib_rms * 1000) / 1000;
    d["anomaly"] = t.anomaly;
    d["anomaly_score"] = std::round(t.anomaly_score * 1000) / 1000;
    d["lat"] = t.lat;
    d["lon"] = t.lon;
    d["driver_id"] = t.driver_id;
    d["fw"] = t.fw;
    d["buffered"] = t.buffered;
    d["buf_depth"] = t.buf_depth;
    d["infer_us"] = t.infer_us;
    const size_t n = serializeJson(d, out, cap);
    return (n == 0 || n >= cap) ? 0 : n;
}

size_t to_json(const AlertMsg& a, char* out, size_t cap) {
    JsonDocument d;
    d["v"] = 1;
    d["device"] = a.device;
    d["seq"] = a.seq;
    d["ts"] = a.ts_ms;
    d["from"] = to_str(a.from);
    d["to"] = to_str(a.to);
    d["reason"] = to_str(a.reason);
    if (std::isnan(a.temp_c)) d["temp_c"] = nullptr; else d["temp_c"] = r2(a.temp_c);
    const size_t n = serializeJson(d, out, cap);
    return (n == 0 || n >= cap) ? 0 : n;
}

static bool parse3(const char* s, long v[3]) {
    if (!s) return false;
    char* end = nullptr;
    for (int i = 0; i < 3; ++i) {
        v[i] = std::strtol(s, &end, 10);
        if (end == s || v[i] < 0) return false;
        if (i < 2) { if (*end != '.') return false; s = end + 1; }
    }
    return *end == '\0' || *end == '-' || *end == '+';
}

int semver_cmp(const char* a, const char* b) {
    long x[3], y[3];
    if (!parse3(a, x) || !parse3(b, y)) return -2;
    for (int i = 0; i < 3; ++i) {
        if (x[i] < y[i]) return -1;
        if (x[i] > y[i]) return 1;
    }
    return 0;
}

}  // namespace cc
