#include <Arduino.h>
#include <sys/time.h>

#include "hal_esp32.h"

void Esp32Climate::begin(int pin) {
    pinMode(pin, INPUT_PULLUP);   // register the pin as GPIO before the DHT driver toggles it
    dht_.setup(pin, DHTesp::DHT22);
}

cc::ClimateReading Esp32Climate::read() {
    // The DHT22 needs >= 2 s between conversions; polling faster returns errors.
    // Between conversions the last result is returned (the control loop runs at 1 Hz).
    const uint32_t now = millis();
    if (have_ && now - last_ms_ < 2100) return last_;
    const TempAndHumidity v = dht_.getTempAndHumidity();
    const bool ok = dht_.getStatus() == DHTesp::ERROR_NONE && !isnan(v.temperature);
    last_ = {v.temperature, v.humidity, ok};
    last_ms_ = now;
    have_ = true;
    return last_;
}

void Esp32Door::begin(int pin) { pin_ = pin; pinMode(pin_, INPUT_PULLUP); }
bool Esp32Door::is_open() { return digitalRead(pin_) == HIGH; }

void KnobVibration::begin(int adc_pin) {
    pin_ = adc_pin;
    analogReadResolution(12);     // default attenuation (11 dB) already covers 0-3.3 V
    analogRead(pin_);             // attach the pin to the ADC once
}

bool KnobVibration::sample(float* out, int n, float fs) {
    knob_ = analogRead(pin_) / 4095.0f;
    cc::VibMode mode;
    float severity;
    cc::VibSynth::from_knob(knob_, mode, severity);
    synth_.generate(mode, severity, out, n, fs);
    return true;
}

void Esp32Actuators::begin(int relay, int buzzer, int g, int y, int r) {
    relay_ = relay; buzzer_ = buzzer; g_ = g; y_ = y; r_ = r;
    for (int p : {relay_, g_, y_, r_}) { pinMode(p, OUTPUT); digitalWrite(p, LOW); }
    ledcAttach(buzzer_, 2000, 8);   // Arduino-ESP32 3.x LEDC API
    ledcWrite(buzzer_, 0);
}

void Esp32Actuators::set_compressor(bool on) { digitalWrite(relay_, on ? HIGH : LOW); }

void Esp32Actuators::set_buzzer(bool on) {
    if (on == buzzing_) return;
    buzzing_ = on;
    if (on) ledcWriteTone(buzzer_, 2000); else ledcWrite(buzzer_, 0);
}

void Esp32Actuators::set_leds(bool g, bool y, bool r) {
    digitalWrite(g_, g); digitalWrite(y_, y); digitalWrite(r_, r);
}

int64_t Esp32Clock::epoch_ms() {
    timeval tv{};
    gettimeofday(&tv, nullptr);
    if (tv.tv_sec < 1700000000) return 0;   // not synced yet
    return static_cast<int64_t>(tv.tv_sec) * 1000 + tv.tv_usec / 1000;
}
