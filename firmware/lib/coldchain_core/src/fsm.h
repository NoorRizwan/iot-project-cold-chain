// Deterministic 4-state cold-chain safety FSM: NORMAL / PRE_ALERT / BREACH / RECOVERY.
// Pure function of (inputs, now_ms) -> no Arduino/FreeRTOS dependency, unit-tested natively.
#pragma once
#include <cstdint>

#include "cc_config.h"

namespace cc {

enum class State : uint8_t { NORMAL = 0, PRE_ALERT, BREACH, RECOVERY };

enum class Reason : uint8_t {
    OK = 0, TEMP_HIGH, TEMP_LOW, DOOR_AJAR, COMPRESSOR_ANOMALY,
    TEMP_CRITICAL, FREEZE, EXCURSION, DOOR_BREACH, SENSOR_FAULT,
    CONDITIONS_CLEARED, RELAPSE
};

const char* to_str(State s);
const char* to_str(Reason r);

struct Inputs {
    float temp_c;
    float humidity_pct;
    bool door_open;
    bool anomaly;
};

struct Outputs {
    bool compressor = false;
    bool buzzer = false;
    bool led_green = true;
    bool led_yellow = false;
    bool led_red = false;
};

struct Transition {
    bool changed = false;
    State from = State::NORMAL;
    State to = State::NORMAL;
    Reason reason = Reason::OK;
};

class ColdChainFsm {
public:
    explicit ColdChainFsm(const Thresholds& th = Thresholds{}) : th_(th) {}

    Transition step(const Inputs& in, uint32_t now_ms);
    Outputs outputs(uint32_t now_ms) const;
    void ack() { acked_ = true; }

    State state() const { return state_; }
    Reason reason() const { return reason_; }
    bool compressor() const { return compressor_; }
    bool acked() const { return acked_; }
    void set_compressor(bool on) { compressor_ = on; }  // test hook / restore after reboot

private:
    struct Eval { Reason critical = Reason::OK; Reason warning = Reason::OK; };
    static bool sensor_fault(const Inputs& in);
    Eval evaluate(const Inputs& in, uint32_t now);
    Transition go(State to, Reason why, uint32_t now);
    void control_compressor(const Inputs& in);

    Thresholds th_;
    State state_ = State::NORMAL;
    Reason reason_ = Reason::OK;
    bool compressor_ = false;
    bool acked_ = false;
    bool excursion_active_ = false, door_active_ = false;
    uint32_t excursion_since_ = 0, door_since_ = 0, clear_since_ = 0;
};

}  // namespace cc
