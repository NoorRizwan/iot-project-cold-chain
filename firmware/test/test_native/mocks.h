// Mocked HAL for host-side unit tests: lets tests inject sensor values and faults
// (NaN, out-of-range, failed reads) and observe actuator commands.
#pragma once
#include <cmath>

#include "hal.h"

struct MockClimate : cc::IClimateSensor {
    float temp = 5.0f, hum = 60.0f;
    bool ok = true;
    cc::ClimateReading read() override { return {temp, hum, ok}; }
};

struct MockDoor : cc::IDoorSensor {
    bool open = false;
    bool is_open() override { return open; }
};

struct MockActuators : cc::IActuators {
    bool compressor = false, buzzer = false, g = false, y = false, r = false;
    int writes = 0;
    void set_compressor(bool on) override { compressor = on; ++writes; }
    void set_buzzer(bool on) override { buzzer = on; }
    void set_leds(bool g_, bool y_, bool r_) override { g = g_; y = y_; r = r_; }
};

struct MockClock : cc::IClock {
    uint32_t t = 0;
    uint32_t now_ms() override { return t; }
    int64_t epoch_ms() override { return 1796570000000LL + t; }
    void advance(uint32_t ms) { t += ms; }
};
