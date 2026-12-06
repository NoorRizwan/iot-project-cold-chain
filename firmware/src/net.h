// Connectivity: Wi-Fi + SNTP + MQTT 3.1.1 over mutual TLS (ESP-IDF esp-mqtt client),
// with a store-and-forward ring buffer for WAN blackouts.
#pragma once
#include <cstdint>

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#include "app_config.h"

struct OutMsg {
    char channel[16];             // "telemetry", "alert", "status", "ota/status"
    char payload[app::kPayloadMax];
    uint8_t qos;
    bool retain;
};

struct Command {
    char name[16];                // last topic segment of coldchain/v1/<id>/cmd/<name>
    char body[512];
};

namespace net {
void begin(QueueHandle_t commands);        // non-blocking: connection runs from events
void set_link_enabled(bool enabled);       // demo "WAN blackout" switch
bool connected();
bool time_synced();
// Publish now if connected, otherwise park in the offline buffer. Returns false only if
// the message could not even be buffered. buffer_if_offline=false for status messages.
bool publish(const OutMsg& m, bool buffer_if_offline = true);
void flush_buffer();                       // call periodically from the comms task
uint16_t buffered();
uint32_t dropped();
}  // namespace net
