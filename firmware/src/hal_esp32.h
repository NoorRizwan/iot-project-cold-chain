// ESP32 bindings of the HAL interfaces (lib/coldchain_core/src/hal.h).
#pragma once
#include <DHTesp.h>

#include "hal.h"
#include "vib_synth.h"

class Esp32Climate : public cc::IClimateSensor {
public:
    void begin(int pin);
    cc::ClimateReading read() override;
private:
    DHTesp dht_;
    cc::ClimateReading last_{NAN, NAN, false};
    uint32_t last_ms_ = 0;
    bool have_ = false;
};

class Esp32Door : public cc::IDoorSensor {
public:
    void begin(int pin);
    bool is_open() override;
private:
    int pin_ = -1;
};

// Simulation stand-in for an accelerometer: compressor vibration is synthesised from a
// physics model whose fault severity is set by a potentiometer ("wear knob").
// A real build would implement IVibrationSensor with an MPU6050/ADXL345 FIFO read.
class KnobVibration : public cc::IVibrationSensor {
public:
    void begin(int adc_pin);
    bool sample(float* out, int n, float fs) override;
    float knob() const { return knob_; }
private:
    int pin_ = -1;
    float knob_ = 0;
    cc::VibSynth synth_{static_cast<uint32_t>(esp_random())};
};

class Esp32Actuators : public cc::IActuators {
public:
    void begin(int relay, int buzzer, int g, int y, int r);
    void set_compressor(bool on) override;
    void set_buzzer(bool on) override;
    void set_leds(bool g, bool y, bool r) override;
private:
    int relay_ = -1, buzzer_ = -1, g_ = -1, y_ = -1, r_ = -1;
    bool buzzing_ = false;
};

class Esp32Clock : public cc::IClock {
public:
    uint32_t now_ms() override { return millis(); }
    int64_t epoch_ms() override;   // 0 until SNTP has synced
};
