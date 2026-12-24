#include "display.h"

#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <Wire.h>

#include <cmath>

#include "app_config.h"

namespace display {
namespace {
Adafruit_SSD1306 oled(128, 64, &Wire, -1);
bool ok = false;
}  // namespace

bool begin(int sda, int scl) {
    Wire.setPins(sda, scl);       // the SSD1306 driver calls Wire.begin() itself
    ok = oled.begin(SSD1306_SWITCHCAPVCC, 0x3C);
    if (ok) {
        oled.clearDisplay();
        oled.setTextColor(SSD1306_WHITE);
        oled.setTextSize(1);
        oled.setCursor(0, 0);
        oled.printf("%s\nfw %s\nbooting...", DEVICE_ID, FW_VERSION);
        oled.display();
    }
    return ok;
}

void render(const DisplayModel& m) {
    if (!ok) return;
    oled.clearDisplay();
    oled.setTextSize(1);
    oled.setCursor(0, 0);
    oled.printf("%s %s%s", DEVICE_ID, m.mqtt ? "MQTT" : (m.link ? "...." : "WAN!"), m.ota_pending ? " OTA?" : "");
    oled.setCursor(98, 0);
    oled.printf("b%u", m.buffered);
    oled.setTextSize(2);
    oled.setCursor(0, 11);
    oled.print(cc::to_str(m.state));
    oled.setCursor(0, 29);
    if (std::isnan(m.temp_c)) oled.print("--.- C"); else oled.printf("%5.1f C", m.temp_c);
    oled.setTextSize(1);
    oled.setCursor(86, 29);
    if (!std::isnan(m.hum_pct)) oled.printf("%2.0f%%RH", m.hum_pct);
    oled.setCursor(0, 47);
    oled.printf("%s door:%s cmp:%s", m.reason == cc::Reason::OK ? "" : "!", m.door ? "OPEN" : "shut", m.compressor ? "ON" : "off");
    oled.setCursor(0, 56);
    oled.printf("vib %s %.2f", m.vib_label, m.vib_score);
    oled.display();
}

}  // namespace display
