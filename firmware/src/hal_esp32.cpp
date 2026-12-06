#include <Arduino.h>
#include <sys/time.h>

#include "hal_esp32.h"

void Esp32Climate::begin(int pin) { dht_.setup(pin, DHTesp::DHT22); }

cc::ClimateReading Esp32Climate::read() {
    const TempAndHumidity v = dht_.getTempAndHumidity();
    const bool ok = dht_.getStatus() == DHTesp::ERROR_NONE && !isnan(v.temperature);
    return {v.temperature, v.humidity, ok};
}

void Esp32Door::begin(int pin) { pin_ = pin; pinMode(pin_, INPUT_PULLUP); }
bool Esp32Door::is_open() { return digitalRead(pin_) == HIGH; }

void KnobVibration::begin(int adc_pin) {
    pin_ = adc_pin;
    analogReadResolution(12);
    analogSetPinAttenuation(pin_, ADC_11db);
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
