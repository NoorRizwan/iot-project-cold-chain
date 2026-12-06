// 128x64 SSD1306 status screen (local HMI for the driver / warehouse operator).
#pragma once
#include <cstdint>

#include "fsm.h"

struct DisplayModel {
    cc::State state;
    cc::Reason reason;
    float temp_c, hum_pct;
    bool door, compressor, mqtt, link;
    const char* vib_label;
    float vib_score;
    uint16_t buffered;
    bool ota_pending;
};

namespace display {
bool begin(int sda, int scl);
void render(const DisplayModel& m);
}  // namespace display
