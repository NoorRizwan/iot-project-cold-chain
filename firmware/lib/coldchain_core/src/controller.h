// Control loop glue: HAL -> FSM -> actuators. Hardware-independent so the full
// sense-decide-actuate cycle (including sensor-fault handling) runs in native unit tests.
#pragma once
#include "fsm.h"
#include "hal.h"

namespace cc {

struct ControlResult {
    Transition transition;
    ClimateReading climate;
    bool door_open;
    Outputs outputs;
};

class Controller {
public:
    Controller(IClimateSensor& c, IDoorSensor& d, IActuators& a, IClock& clk, const Thresholds& th = Thresholds{})
        : climate_(c), door_(d), act_(a), clock_(clk), fsm_(th) {}

    // One control cycle. `anomaly` comes from the TinyML task.
    // Consecutive failed reads before declaring SENSOR_FAULT (one glitch or the DHT22
    // power-up delay must not raise a cold-chain breach).
    static constexpr uint8_t kFaultReads = 3;

    ControlResult tick(bool anomaly) {
        ControlResult r{};
        r.climate = climate_.read();
        r.door_open = door_.is_open();
        const uint32_t now = clock_.now_ms();
        if (r.climate.ok) {
            fails_ = 0;
            last_good_ = r.climate;
            have_good_ = true;
        } else if (++fails_ < kFaultReads) {
            if (!have_good_) {               // still booting: no decision without any reading
                r.outputs = fsm_.outputs(now);
                return r;
            }
            r.climate = last_good_;          // transient glitch: hold the last good value
        }
        // a persistent failure is presented to the FSM as NaN -> fail-safe SENSOR_FAULT breach
        const float t = r.climate.ok ? r.climate.temp_c : NAN_F();
        r.transition = fsm_.step(Inputs{t, r.climate.humidity_pct, r.door_open, anomaly}, now);
        r.outputs = fsm_.outputs(now);
        act_.set_compressor(r.outputs.compressor);
        act_.set_buzzer(r.outputs.buzzer);
        act_.set_leds(r.outputs.led_green, r.outputs.led_yellow, r.outputs.led_red);
        return r;
    }
    void ack() { fsm_.ack(); }
    const ColdChainFsm& fsm() const { return fsm_; }

private:
    static float NAN_F() { return __builtin_nanf(""); }
    IClimateSensor& climate_;
    IDoorSensor& door_;
    IActuators& act_;
    IClock& clock_;
    ColdChainFsm fsm_;
    ClimateReading last_good_{0, 0, false};
    bool have_good_ = false;
    uint8_t fails_ = 0;
};

}  // namespace cc
