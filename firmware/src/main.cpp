// SP-01 Cold-Chain ESP32 node — FreeRTOS task layout
//
//  core 1  control  (prio 4, 1 s)   HAL -> safety FSM -> relay/LEDs/buzzer; telemetry + alerts
//  core 1  vibration(prio 3, 2 s)   256-sample window -> features -> TinyML (int8 TFLM)
//  core 1  display  (prio 1, 0.5 s) OLED HMI
//  core 0  comms    (prio 2, 50 ms) MQTT publish/flush, commands, OTA watchdog  (Wi-Fi lives on core 0)
//
// No task ever calls delay(): all periodic work uses vTaskDelayUntil, inter-task data goes
// through FreeRTOS queues or a mutex-protected snapshot, and the Arduino loop() task is deleted.
#include <Arduino.h>
#include <esp_task_wdt.h>

#include "app_config.h"
#include "classifier.h"
#include "controller.h"
#include "debounce.h"
#include "display.h"
#include "vib_features.h"
#include "hal_esp32.h"
#include "net.h"
#include "ota.h"
#include "telemetry.h"

namespace {

Esp32Climate g_climate;
Esp32Door g_door;
KnobVibration g_vib;
Esp32Actuators g_act;
Esp32Clock g_clock;
cc::Controller g_ctrl(g_climate, g_door, g_act, g_clock);
ccml::VibClassifier g_model;

QueueHandle_t g_out = nullptr;      // OutMsg  -> comms task
QueueHandle_t g_cmds = nullptr;     // Command -> comms task
SemaphoreHandle_t g_snap_mtx = nullptr;

struct VibStatus { bool anomaly = false; const char* label = "normal"; float score = 0; float rms = 0; int32_t infer_us = 0; };
VibStatus g_vibstat;                // written by vibration task, read by control/display
DisplayModel g_view{};              // written by control task, read by display
volatile bool g_ack_pressed = false;
uint32_t g_seq = 0;

void IRAM_ATTR ack_isr() {
    static uint32_t last = 0;
    const uint32_t now = millis();
    if (now - last > 200) { g_ack_pressed = true; last = now; }   // 200 ms debounce
}

void enqueue(const char* channel, const char* json, uint8_t qos, bool retain = false) {
    OutMsg m{};
    strlcpy(m.channel, channel, sizeof m.channel);
    strlcpy(m.payload, json, sizeof m.payload);
    m.qos = qos;
    m.retain = retain;
    if (xQueueSend(g_out, &m, pdMS_TO_TICKS(20)) != pdTRUE) log_w("out queue full, dropping %s", channel);
}

void control_task(void*) {
    TickType_t wake = xTaskGetTickCount();
    uint32_t last_tel = 0;
    char buf[app::kPayloadMax];
    uint32_t last_run = millis();
    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(app::kSensorPeriodMs));
        const uint32_t gap = millis() - last_run;      // the safety loop must never wait for the network
        last_run += gap;
        if (gap > 2 * app::kSensorPeriodMs) log_w("control loop late: %lu ms since the last cycle", (unsigned long)gap);
        if (g_ack_pressed) { g_ack_pressed = false; g_ctrl.ack(); log_i("alarm acknowledged locally"); }
        net::set_link_enabled(digitalRead(pins::kLink) == LOW);

        VibStatus v;
        xSemaphoreTake(g_snap_mtx, portMAX_DELAY); v = g_vibstat; xSemaphoreGive(g_snap_mtx);
        const cc::ControlResult r = g_ctrl.tick(v.anomaly);
        const cc::ColdChainFsm& f = g_ctrl.fsm();
        const int64_t ts = g_clock.epoch_ms();

        if (r.transition.changed) {
            cc::AlertMsg a{DEVICE_ID, ++g_seq, ts, r.transition.from, r.transition.to, r.transition.reason,
                           r.climate.ok ? r.climate.temp_c : NAN};
            if (cc::to_json(a, buf, sizeof buf)) enqueue("alert", buf, 2);    // QoS 2: exactly once
            log_w("FSM %s -> %s (%s)", cc::to_str(a.from), cc::to_str(a.to), cc::to_str(a.reason));
        }
        const uint32_t now = millis();
        if (now - last_tel >= app::kTelemetryPeriodMs || r.transition.changed) {
            last_tel = now;
            cc::Telemetry t{DEVICE_ID, ++g_seq, ts, r.climate.ok ? r.climate.temp_c : NAN, r.climate.humidity_pct,
                            r.door_open, f.compressor(), f.state(), f.reason(), v.rms, v.label, v.score,
                            DEVICE_LAT, DEVICE_LON, DRIVER_ID, FW_VERSION, false, net::buffered(), v.infer_us};
            if (cc::to_json(t, buf, sizeof buf)) enqueue("telemetry", buf, 1);
        }
        xSemaphoreTake(g_snap_mtx, portMAX_DELAY);
        g_view = {f.state(), f.reason(), r.climate.ok ? r.climate.temp_c : NAN, r.climate.humidity_pct,
                  r.door_open, f.compressor(), net::connected(), digitalRead(pins::kLink) == LOW,
                  v.label, v.score, net::buffered(), ota::pending_verify()};
        xSemaphoreGive(g_snap_mtx);
    }
}

void vibration_task(void*) {
    static float window[cc::kVibWindow];
    float feats[cc::kNumFeatures];
    cc::AnomalyDebouncer deb;
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(app::kVibPeriodMs));
        if (!g_vib.sample(window, cc::kVibWindow, cc::kVibSampleRateHz)) continue;
        cc::extract_features(window, cc::kVibWindow, cc::kVibSampleRateHz, feats);
        ccml::Prediction p;
        if (!g_model.predict(feats, p)) continue;
        const bool anomaly = deb.update(p.anomaly_score);
        xSemaphoreTake(g_snap_mtx, portMAX_DELAY);
        g_vibstat = {anomaly, p.label, p.anomaly_score, feats[0], p.infer_us};
        xSemaphoreGive(g_snap_mtx);
    }
}

void display_task(void*) {
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(app::kDisplayPeriodMs));
        DisplayModel m;
        xSemaphoreTake(g_snap_mtx, portMAX_DELAY); m = g_view; xSemaphoreGive(g_snap_mtx);
        display::render(m);
    }
}

void handle_command(const Command& c) {
    log_i("command %s %s", c.name, c.body);
    if (!strcmp(c.name, "ack")) g_ctrl.ack();
    else if (!strcmp(c.name, "ota")) ota::handle_command(c.body);
    else if (!strcmp(c.name, "reboot")) { vTaskDelay(pdMS_TO_TICKS(500)); esp_restart(); }
    else log_w("unknown command %s", c.name);
}

void comms_task(void*) {
    static OutMsg m;      // large: keep off the task stack
    static Command c;
    for (;;) {
        while (xQueueReceive(g_cmds, &c, 0) == pdTRUE) handle_command(c);
        while (xQueueReceive(g_out, &m, 0) == pdTRUE) net::publish(m, true);
        net::flush_buffer();
#if !defined(OTA_FAULT_INJECT)
        if (net::connected()) ota::on_healthy();
#endif
        ota::watchdog_tick();
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

}  // namespace

void setup() {
    Serial.begin(115200);
    // mTLS handshakes (ECDHE + ECDSA in software) and the OTA SHA-256 pass are CPU-bound for
    // several seconds on the simulator (Wokwi runs slower than real time), which starves the
    // idle task and trips the default 5 s idle watchdog. Keep the task watchdog (30 s, panic)
    // but stop monitoring the idle tasks; safety-critical timing is enforced by the FSM itself.
    esp_task_wdt_config_t wdt{};
    wdt.timeout_ms = 30000;
    wdt.idle_core_mask = 0;
    wdt.trigger_panic = true;
    esp_task_wdt_reconfigure(&wdt);
    ota::boot_check();
    log_i("SP-01 cold-chain node %s fw %s", DEVICE_ID, FW_VERSION);

    pinMode(pins::kLink, INPUT_PULLUP);
    pinMode(pins::kAckButton, INPUT_PULLUP);
    attachInterrupt(pins::kAckButton, ack_isr, FALLING);
    g_climate.begin(pins::kDht22);
    g_door.begin(pins::kDoor);
    g_vib.begin(pins::kVibKnob);
    g_act.begin(pins::kRelay, pins::kBuzzer, pins::kLedGreen, pins::kLedYellow, pins::kLedRed);
    display::begin(pins::kI2cSda, pins::kI2cScl);
    if (!g_model.begin()) log_e("TinyML init failed - anomaly detection disabled");

    g_out = xQueueCreate(16, sizeof(OutMsg));
    g_cmds = xQueueCreate(4, sizeof(Command));
    g_snap_mtx = xSemaphoreCreateMutex();

#if defined(OTA_FAULT_INJECT)
    log_e("FAULT-INJECTED BUILD: networking disabled, self-test will fail -> automatic rollback");
#else
    net::begin(g_cmds);
#endif
    xTaskCreatePinnedToCore(control_task, "control", 8192, nullptr, 4, nullptr, 1);
    xTaskCreatePinnedToCore(vibration_task, "vibration", 8192, nullptr, 3, nullptr, 1);
    xTaskCreatePinnedToCore(display_task, "display", 4096, nullptr, 1, nullptr, 1);
    xTaskCreatePinnedToCore(comms_task, "comms", 8192, nullptr, 2, nullptr, 0);
}

void loop() { vTaskDelete(nullptr); }   // all work happens in the tasks above
