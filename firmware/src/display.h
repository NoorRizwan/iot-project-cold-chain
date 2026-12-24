// 128x64 SSD1306 status screen (local HMI for the driver / warehouse operator).
#pragma once
#include <cmath>
#include <cstdint>

#include "fsm.h"

// The defaults are what the first frame shows if it is drawn before the first control cycle, so every
// field must be printable: a null vib_label made printf("%s") hang the display task on some boots.
struct DisplayModel {
    cc::State state = cc::State::NORMAL;
    cc::Reason reason = cc::Reason::OK;
    float temp_c = NAN, hum_pct = NAN;
    bool door = false, compressor = false, mqtt = false, link = true;
    const char* vib_label = "normal";
    float vib_score = 0;
    uint16_t buffered = 0;
    bool ota_pending = false;
};

namespace display {
bool begin(int sda, int scl);
void render(const DisplayModel& m);
}  // namespace display
