// Host-side (native) unit tests — run in CI with `pio test -e native`.
// Covers: safety FSM, controller with mocked sensors (fault injection), ring buffer,
// TinyML feature extraction parity with Python (golden vector), vibration synthesiser,
// anomaly debouncing, telemetry JSON contract and OTA anti-downgrade version logic.
#include <ArduinoJson.h>
#include <unity.h>

#include <cmath>
#include <cstring>

#include "controller.h"
#include "debounce.h"
#include "vib_features.h"
#include "fsm.h"
#include "golden_features.h"
#include "mocks.h"
#include "ring_buffer.h"
#include "telemetry.h"
#include "vib_synth.h"

using namespace cc;
static const Thresholds TH{};

void setUp() {}
void tearDown() {}

// ---------------------------------------------------------------- FSM
static Inputs in(float t, bool door = false, bool anom = false) { return {t, 60.0f, door, anom}; }

void test_fsm_normal_in_band() {
    ColdChainFsm f;
    f.step(in(5.0f), 0);
    TEST_ASSERT_EQUAL(State::NORMAL, f.state());
}

void test_fsm_high_temp_pre_alert_then_excursion_breach() {
    ColdChainFsm f;
    auto t = f.step(in(8.5f), 0);
    TEST_ASSERT_TRUE(t.changed);
    TEST_ASSERT_EQUAL(State::PRE_ALERT, f.state());
    TEST_ASSERT_EQUAL(Reason::TEMP_HIGH, f.reason());
    f.step(in(8.6f), TH.excursion_ms - 1);
    TEST_ASSERT_EQUAL(State::PRE_ALERT, f.state());
    f.step(in(8.7f), TH.excursion_ms);
    TEST_ASSERT_EQUAL(State::BREACH, f.state());
    TEST_ASSERT_EQUAL(Reason::EXCURSION, f.reason());
}

void test_fsm_short_excursion_no_breach() {
    ColdChainFsm f;
    f.step(in(8.5f), 0);
    f.step(in(7.0f), 5000);
    TEST_ASSERT_EQUAL(State::NORMAL, f.state());
}

void test_fsm_critical_and_freeze_immediate() {
    ColdChainFsm a, b;
    a.step(in(12.0f), 0);
    TEST_ASSERT_EQUAL(State::BREACH, a.state());
    TEST_ASSERT_EQUAL(Reason::TEMP_CRITICAL, a.reason());
    b.set_compressor(true);
    b.step(in(-0.5f), 0);
    TEST_ASSERT_EQUAL(Reason::FREEZE, b.reason());
    TEST_ASSERT_FALSE(b.compressor());
}

void test_fsm_door_warn_then_breach() {
    ColdChainFsm f;
    f.step(in(5, true), 0);
    TEST_ASSERT_EQUAL(State::NORMAL, f.state());
    f.step(in(5, true), TH.door_warn_ms);
    TEST_ASSERT_EQUAL(Reason::DOOR_AJAR, f.reason());
    f.step(in(5, true), TH.door_breach_ms);
    TEST_ASSERT_EQUAL(State::BREACH, f.state());
    TEST_ASSERT_EQUAL(Reason::DOOR_BREACH, f.reason());
}

void test_fsm_recovery_window_and_relapse() {
    ColdChainFsm f;
    f.step(in(13), 0);
    f.step(in(5), 1000);
    TEST_ASSERT_EQUAL(State::RECOVERY, f.state());
    f.step(in(5), 1000 + TH.recovery_ms - 1);
    TEST_ASSERT_EQUAL(State::RECOVERY, f.state());
    f.step(in(5), 1000 + TH.recovery_ms);
    TEST_ASSERT_EQUAL(State::NORMAL, f.state());

    ColdChainFsm g;
    g.step(in(13), 0);
    g.step(in(5), 1000);
    g.step(in(8.5f), 2000);
    TEST_ASSERT_EQUAL(State::BREACH, g.state());
}

void test_fsm_anomaly_only_pre_alert() {
    ColdChainFsm f;
    f.step(in(5, false, true), 0);
    TEST_ASSERT_EQUAL(State::PRE_ALERT, f.state());
    TEST_ASSERT_EQUAL(Reason::COMPRESSOR_ANOMALY, f.reason());
}

void test_fsm_anomaly_never_escalates_or_blocks_recovery() {
    ColdChainFsm f;
    f.step(in(13), 0);                         // BREACH
    f.step(in(5, false, true), 1000);          // temperature fine, compressor worn
    TEST_ASSERT_EQUAL(State::RECOVERY, f.state());
    f.step(in(5, false, true), 2000);
    TEST_ASSERT_EQUAL(State::PRE_ALERT, f.state());
    TEST_ASSERT_EQUAL(Reason::COMPRESSOR_ANOMALY, f.reason());
}

void test_fsm_compressor_hysteresis() {
    ColdChainFsm f;
    f.step(in(6.2f), 0);
    TEST_ASSERT_TRUE(f.compressor());
    f.step(in(4.5f), 1);
    TEST_ASSERT_TRUE(f.compressor());
    f.step(in(3.4f), 2);
    TEST_ASSERT_FALSE(f.compressor());
}

void test_fsm_millis_rollover_safe() {
    ColdChainFsm f;
    const uint32_t start = 0xFFFFFFFFu - 5000;            // 5 s before uint32 wrap
    f.step(in(8.5f), start);
    f.step(in(8.5f), start + TH.excursion_ms);              // wraps around zero
    TEST_ASSERT_EQUAL(State::BREACH, f.state());
}

void test_fsm_no_duplicate_transition() {
    ColdChainFsm f;
    TEST_ASSERT_TRUE(f.step(in(13), 0).changed);
    TEST_ASSERT_FALSE(f.step(in(13), 10).changed);
}

// ------------------------------------------------- Controller + mocked HAL
void test_controller_sensor_failure_is_failsafe() {
    MockClimate c; MockDoor d; MockActuators a; MockClock clk;
    Controller ctl(c, d, a, clk);
    c.temp = 7.0f; ctl.tick(false);
    TEST_ASSERT_TRUE(a.compressor);                       // 7 C > 6 C -> cooling
    c.ok = false;                                          // DHT22 read fails (cable cut)
    clk.advance(1000); ctl.tick(false);
    clk.advance(1000); ctl.tick(false);
    TEST_ASSERT_EQUAL(State::NORMAL, ctl.fsm().state());   // 2 failures: still treated as a glitch
    clk.advance(1000);
    auto r = ctl.tick(false);                               // 3rd consecutive failure -> fault
    TEST_ASSERT_EQUAL(State::BREACH, ctl.fsm().state());
    TEST_ASSERT_EQUAL(Reason::SENSOR_FAULT, ctl.fsm().reason());
    TEST_ASSERT_TRUE(r.transition.changed);
    TEST_ASSERT_TRUE(a.compressor);                        // actuator held, not switched blindly
    TEST_ASSERT_TRUE(a.r);
    TEST_ASSERT_TRUE(a.buzzer);
}

void test_controller_single_glitch_and_boot_tolerated() {
    MockClimate c; MockDoor d; MockActuators a; MockClock clk;
    Controller ctl(c, d, a, clk);
    c.ok = false;                                          // sensor not ready at power-up
    TEST_ASSERT_FALSE(ctl.tick(false).transition.changed);
    TEST_ASSERT_EQUAL(State::NORMAL, ctl.fsm().state());
    c.ok = true; c.temp = 5.0f; clk.advance(1000); ctl.tick(false);
    c.ok = false; clk.advance(1000); ctl.tick(false);       // one glitch
    c.ok = true; clk.advance(1000); ctl.tick(false);
    TEST_ASSERT_EQUAL(State::NORMAL, ctl.fsm().state());
}

void test_controller_ack_silences_buzzer_keeps_red() {
    MockClimate c; MockDoor d; MockActuators a; MockClock clk;
    Controller ctl(c, d, a, clk);
    c.temp = 13.0f; ctl.tick(false);
    TEST_ASSERT_TRUE(a.buzzer);
    ctl.ack(); clk.advance(1000); ctl.tick(false);
    TEST_ASSERT_FALSE(a.buzzer);
    TEST_ASSERT_TRUE(a.r);
}

void test_controller_full_cycle_door_breach_recovery() {
    MockClimate c; MockDoor d; MockActuators a; MockClock clk;
    Controller ctl(c, d, a, clk);
    d.open = true;
    for (int i = 0; i <= 30; ++i) { ctl.tick(false); clk.advance(1000); }
    TEST_ASSERT_EQUAL(State::BREACH, ctl.fsm().state());
    d.open = false; ctl.tick(false);
    TEST_ASSERT_EQUAL(State::RECOVERY, ctl.fsm().state());
    for (int i = 0; i < 16; ++i) { clk.advance(1000); ctl.tick(false); }
    TEST_ASSERT_EQUAL(State::NORMAL, ctl.fsm().state());
    TEST_ASSERT_TRUE(a.g);
}

// ---------------------------------------------------------- Ring buffer
void test_ring_fifo_and_drop_oldest() {
    RingBuffer<int, 3> b;
    for (int i = 0; i < 5; ++i) b.push(i);
    TEST_ASSERT_EQUAL(3, (int)b.size());
    TEST_ASSERT_EQUAL_UINT32(2, b.dropped());
    int v;
    b.pop(v); TEST_ASSERT_EQUAL(2, v);
    TEST_ASSERT_EQUAL(3, *b.peek());
    TEST_ASSERT_TRUE(b.drop());
    b.pop(v); TEST_ASSERT_EQUAL(4, v);
    TEST_ASSERT_FALSE(b.pop(v));
    TEST_ASSERT_FALSE(b.drop());
}

// -------------------------------------------------- TinyML front-end
void test_features_match_python_golden_vector() {
    float f[kNumFeatures];
    extract_features(kGoldenSignal, kGoldenN, kVibSampleRateHz, f);
    for (int i = 0; i < kNumFeatures; ++i) {
        const float tol = 1e-4f + 1e-4f * std::fabs(kGoldenFeatures[i]);
        TEST_ASSERT_FLOAT_WITHIN(tol, kGoldenFeatures[i], f[i]);
    }
}

void test_goertzel_recovers_pure_tone_amplitude() {
    float x[kVibWindow];
    for (int i = 0; i < kVibWindow; ++i) x[i] = 0.5f * std::sin(2 * M_PI * 125.0 * i / 1000.0);  // bin-centred
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 0.5f, goertzel_amplitude(x, kVibWindow, 125.0f, 1000.0f));
}

void test_synth_fault_signatures() {
    // Averaged over many windows: single windows may contain a random "door slam" knock
    VibSynth s(1);
    float x[kVibWindow], f[kNumFeatures];
    double fn[kNumFeatures] = {}, fi[kNumFeatures] = {}, fb[kNumFeatures] = {};
    const int N = 40;
    for (int k = 0; k < N; ++k) {
        s.generate(VibMode::NORMAL, 0.0f, x, kVibWindow, 1000); extract_features(x, kVibWindow, 1000, f);
        for (int i = 0; i < kNumFeatures; ++i) fn[i] += f[i] / N;
        s.generate(VibMode::IMBALANCE, 1.0f, x, kVibWindow, 1000); extract_features(x, kVibWindow, 1000, f);
        for (int i = 0; i < kNumFeatures; ++i) fi[i] += f[i] / N;
        s.generate(VibMode::BEARING_WEAR, 1.0f, x, kVibWindow, 1000); extract_features(x, kVibWindow, 1000, f);
        for (int i = 0; i < kNumFeatures; ++i) fb[i] += f[i] / N;
    }
    TEST_ASSERT_TRUE(fi[4] > 3 * fn[4]);   // imbalance -> strong 1x shaft component
    TEST_ASSERT_TRUE(fb[7] > 2 * fn[7]);   // bearing impacts -> high-frequency energy
    TEST_ASSERT_TRUE(fb[3] > fn[3]);       // ... and impulsiveness (kurtosis)
}

void test_knob_zones() {
    VibMode m; float s;
    VibSynth::from_knob(0.1f, m, s); TEST_ASSERT_EQUAL(VibMode::NORMAL, m);
    VibSynth::from_knob(0.5f, m, s); TEST_ASSERT_EQUAL(VibMode::IMBALANCE, m);
    VibSynth::from_knob(0.9f, m, s); TEST_ASSERT_EQUAL(VibMode::BEARING_WEAR, m);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 0.7f, s);
}

void test_debouncer_ignores_single_spike() {
    AnomalyDebouncer d;
    TEST_ASSERT_FALSE(d.update(0.95f));     // one door slam
    TEST_ASSERT_FALSE(d.update(0.1f));
    TEST_ASSERT_FALSE(d.update(0.9f));
    TEST_ASSERT_FALSE(d.update(0.9f));      // two in a row can still be noise
    TEST_ASSERT_TRUE(d.update(0.9f));       // three consecutive -> real
    TEST_ASSERT_TRUE(d.update(0.1f));
    TEST_ASSERT_TRUE(d.update(0.1f));
    TEST_ASSERT_FALSE(d.update(0.1f));      // three consecutive clear -> off
}

// ---------------------------------------------------- Telemetry contract
void test_telemetry_json_schema() {
    Telemetry t{"van-01", 7, 1796570000123LL, 5.123f, 61.27f, false, true, State::PRE_ALERT, Reason::TEMP_HIGH,
                0.2f, "normal", 0.031f, 31.47f, 74.27f, "DRV-1", "1.0.0", false, 3, 812};
    char buf[640];
    TEST_ASSERT_TRUE(to_json(t, buf, sizeof buf) > 0);
    JsonDocument d;
    TEST_ASSERT_TRUE(deserializeJson(d, buf) == DeserializationError::Ok);
    TEST_ASSERT_EQUAL_STRING("van-01", d["device"]);
    TEST_ASSERT_EQUAL_STRING("PRE_ALERT", d["state"]);
    TEST_ASSERT_EQUAL_STRING("TEMP_HIGH", d["reason"]);
    TEST_ASSERT_FLOAT_WITHIN(0.001, 5.12, d["temp_c"].as<float>());
    TEST_ASSERT_TRUE(d["ts"].as<int64_t>() == 1796570000123LL);
    TEST_ASSERT_FALSE(d["buffered"].as<bool>());
    // the comms layer rewrites this exact token when buffering offline
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"buffered\":false"));
}

void test_telemetry_nan_becomes_null_and_overflow_detected() {
    Telemetry t{"van-01", 1, 0, NAN, NAN, false, false, State::BREACH, Reason::SENSOR_FAULT,
                0, "normal", 0, 0, 0, "D", "1.0.0", false, 0, 0};
    char buf[640];
    TEST_ASSERT_TRUE(to_json(t, buf, sizeof buf) > 0);
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"temp_c\":null"));
    char tiny[16];
    TEST_ASSERT_EQUAL(0, (int)to_json(t, tiny, sizeof tiny));
}

void test_alert_json() {
    AlertMsg a{"van-02", 3, 1796570000000LL, State::NORMAL, State::BREACH, Reason::DOOR_BREACH, 6.4f};
    char buf[256];
    TEST_ASSERT_TRUE(to_json(a, buf, sizeof buf) > 0);
    JsonDocument d;
    deserializeJson(d, buf);
    TEST_ASSERT_EQUAL_STRING("NORMAL", d["from"]);
    TEST_ASSERT_EQUAL_STRING("BREACH", d["to"]);
}

// ---------------------------------------------------------- OTA logic
void test_semver_anti_downgrade() {
    TEST_ASSERT_EQUAL(1, semver_cmp("1.1.0", "1.0.0"));
    TEST_ASSERT_EQUAL(1, semver_cmp("1.0.10", "1.0.9"));      // numeric, not lexicographic
    TEST_ASSERT_EQUAL(0, semver_cmp("1.0.0", "1.0.0"));
    TEST_ASSERT_EQUAL(-1, semver_cmp("0.9.9", "1.0.0"));
    TEST_ASSERT_EQUAL(-2, semver_cmp("1.0", "1.0.0"));
    TEST_ASSERT_EQUAL(-2, semver_cmp("abc", "1.0.0"));
    TEST_ASSERT_EQUAL(0, semver_cmp("1.2.3-rc1", "1.2.3"));
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_fsm_normal_in_band);
    RUN_TEST(test_fsm_high_temp_pre_alert_then_excursion_breach);
    RUN_TEST(test_fsm_short_excursion_no_breach);
    RUN_TEST(test_fsm_critical_and_freeze_immediate);
    RUN_TEST(test_fsm_door_warn_then_breach);
    RUN_TEST(test_fsm_recovery_window_and_relapse);
    RUN_TEST(test_fsm_anomaly_only_pre_alert);
    RUN_TEST(test_fsm_anomaly_never_escalates_or_blocks_recovery);
    RUN_TEST(test_fsm_compressor_hysteresis);
    RUN_TEST(test_fsm_millis_rollover_safe);
    RUN_TEST(test_fsm_no_duplicate_transition);
    RUN_TEST(test_controller_sensor_failure_is_failsafe);
    RUN_TEST(test_controller_single_glitch_and_boot_tolerated);
    RUN_TEST(test_controller_ack_silences_buzzer_keeps_red);
    RUN_TEST(test_controller_full_cycle_door_breach_recovery);
    RUN_TEST(test_ring_fifo_and_drop_oldest);
    RUN_TEST(test_features_match_python_golden_vector);
    RUN_TEST(test_goertzel_recovers_pure_tone_amplitude);
    RUN_TEST(test_synth_fault_signatures);
    RUN_TEST(test_knob_zones);
    RUN_TEST(test_debouncer_ignores_single_spike);
    RUN_TEST(test_telemetry_json_schema);
    RUN_TEST(test_telemetry_nan_becomes_null_and_overflow_detected);
    RUN_TEST(test_alert_json);
    RUN_TEST(test_semver_anti_downgrade);
    return UNITY_END();
}
