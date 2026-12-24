// Hardware Abstraction Layer (HAL) interfaces.
// Application logic depends only on these interfaces; the ESP32 build binds them to real
// drivers (src/hal_esp32.cpp) and the native test build binds them to mocks
// (test/test_native/mocks.h). This is what makes the firmware testable without hardware.
#pragma once
#include <cstdint>

namespace cc {

struct ClimateReading { float temp_c; float humidity_pct; bool ok; };

class IClimateSensor { public: virtual ~IClimateSensor() = default; virtual ClimateReading read() = 0; };
class IDoorSensor    { public: virtual ~IDoorSensor() = default;    virtual bool is_open() = 0; };
class IVibrationSensor {
public:
    virtual ~IVibrationSensor() = default;
    // Fill `n` acceleration samples (g) at `fs` Hz. Returns false on sensor failure.
    virtual bool sample(float* out, int n, float fs) = 0;
};
class IActuators {
public:
    virtual ~IActuators() = default;
    virtual void set_compressor(bool on) = 0;
    virtual void set_buzzer(bool on) = 0;
    virtual void set_leds(bool green, bool yellow, bool red) = 0;
};
class IClock { public: virtual ~IClock() = default; virtual uint32_t now_ms() = 0; virtual int64_t epoch_ms() = 0; };

}  // namespace cc
