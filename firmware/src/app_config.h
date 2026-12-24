// Board wiring and application constants (see wokwi/van-0X/diagram.json).
#pragma once
#include <cstdint>

#ifndef DEVICE_ID
#error "DEVICE_ID must be defined by the PlatformIO environment"
#endif
#ifndef FW_VERSION
#define FW_VERSION "0.0.0-dev"
#endif

namespace pins {
constexpr int kDht22 = 15;        // DHT22 data
constexpr int kDoor = 4;          // slide switch: HIGH = door open (INPUT_PULLUP, closed = GND)
constexpr int kLink = 27;         // slide switch: HIGH = cellular/WAN link down (demo blackout)
constexpr int kAckButton = 13;    // push button to GND: acknowledge alarm
constexpr int kVibKnob = 34;      // potentiometer: compressor wear (ADC1)
constexpr int kRelay = 26;        // compressor relay
constexpr int kBuzzer = 25;       // piezo buzzer (LEDC PWM)
constexpr int kLedGreen = 18;
constexpr int kLedYellow = 19;
constexpr int kLedRed = 32;
constexpr int kI2cSda = 21;       // SSD1306 OLED
constexpr int kI2cScl = 22;
}  // namespace pins

namespace app {
constexpr uint32_t kSensorPeriodMs = 1000;     // control loop
constexpr uint32_t kTelemetryPeriodMs = 2000;  // publish rate
constexpr uint32_t kVibPeriodMs = 2000;        // one 256-sample window -> inference
constexpr uint32_t kDisplayPeriodMs = 500;
constexpr uint32_t kOtaSelfTestMs = 90000;     // new image must prove itself within 90 s
constexpr uint16_t kMqttPort = 8883;
constexpr uint16_t kOtaPort = 18443;   // host port; the URL comes from the signed manifest
constexpr int kKeepaliveS = 15;                // LWT fires ~1.5x keepalive after link loss
constexpr int kPayloadMax = 640;
}  // namespace app

#define TOPIC_BASE "coldchain/v1/" DEVICE_ID "/"
