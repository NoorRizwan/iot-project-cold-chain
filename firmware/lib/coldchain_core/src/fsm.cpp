#include "fsm.h"

#include <cmath>

namespace cc {

const char* to_str(State s) {
    switch (s) {
        case State::NORMAL: return "NORMAL";
        case State::PRE_ALERT: return "PRE_ALERT";
        case State::BREACH: return "BREACH";
        case State::RECOVERY: return "RECOVERY";
    }
    return "?";
}

const char* to_str(Reason r) {
    switch (r) {
        case Reason::OK: return "OK";
        case Reason::TEMP_HIGH: return "TEMP_HIGH";
        case Reason::TEMP_LOW: return "TEMP_LOW";
        case Reason::DOOR_AJAR: return "DOOR_AJAR";
        case Reason::COMPRESSOR_ANOMALY: return "COMPRESSOR_ANOMALY";
        case Reason::TEMP_CRITICAL: return "TEMP_CRITICAL";
        case Reason::FREEZE: return "FREEZE";
        case Reason::EXCURSION: return "EXCURSION";
        case Reason::DOOR_BREACH: return "DOOR_BREACH";
        case Reason::SENSOR_FAULT: return "SENSOR_FAULT";
        case Reason::CONDITIONS_CLEARED: return "CONDITIONS_CLEARED";
        case Reason::RELAPSE: return "RELAPSE";
    }
    return "?";
}

bool ColdChainFsm::sensor_fault(const Inputs& in) {
    return std::isnan(in.temp_c) || in.temp_c < -40.0f || in.temp_c > 85.0f;
}

ColdChainFsm::Eval ColdChainFsm::evaluate(const Inputs& in, uint32_t now) {
    Eval e;
    if (sensor_fault(in)) { e.critical = Reason::SENSOR_FAULT; return e; }

    const bool out_of_range = in.temp_c > th_.temp_max_c || in.temp_c < th_.temp_min_c;
    if (out_of_range) { if (!excursion_active_) { excursion_active_ = true; excursion_since_ = now; } }
    else excursion_active_ = false;
    if (in.door_open) { if (!door_active_) { door_active_ = true; door_since_ = now; } }
    else door_active_ = false;

    // uint32 subtraction is wrap-safe across the 49-day millis() rollover
    if (in.temp_c >= th_.temp_crit_high_c) e.critical = Reason::TEMP_CRITICAL;
    else if (in.temp_c <= th_.temp_freeze_c) e.critical = Reason::FREEZE;
    else if (excursion_active_ && now - excursion_since_ >= th_.excursion_ms) e.critical = Reason::EXCURSION;
    else if (door_active_ && now - door_since_ >= th_.door_breach_ms) e.critical = Reason::DOOR_BREACH;
    if (e.critical != Reason::OK) return e;

    if (in.temp_c > th_.temp_max_c) e.warning = Reason::TEMP_HIGH;
    else if (in.temp_c < th_.temp_min_c) e.warning = Reason::TEMP_LOW;
    else if (door_active_ && now - door_since_ >= th_.door_warn_ms) e.warning = Reason::DOOR_AJAR;
    else if (in.anomaly) e.warning = Reason::COMPRESSOR_ANOMALY;
    return e;
}

Transition ColdChainFsm::go(State to, Reason why, uint32_t /*now*/) {
    Transition t;
    if (to == state_) { reason_ = why; return t; }
    t.changed = true; t.from = state_; t.to = to; t.reason = why;
    state_ = to; reason_ = why;
    if (to == State::BREACH) acked_ = false;  // every new breach must be acknowledged again
    return t;
}

Transition ColdChainFsm::step(const Inputs& in, uint32_t now) {
    const Eval e = evaluate(in, now);
    const bool critical = e.critical != Reason::OK;
    const bool warning = e.warning != Reason::OK;
    // A compressor anomaly is a maintenance warning: it may raise PRE_ALERT, but it must never
    // escalate to BREACH or keep a van in BREACH/RECOVERY once temperature and door are fine.
    const bool maintenance_only = e.warning == Reason::COMPRESSOR_ANOMALY;
    const bool cold_chain_warning = warning && !maintenance_only;
    Transition t;

    switch (state_) {
        case State::NORMAL:
        case State::PRE_ALERT:
            if (critical) t = go(State::BREACH, e.critical, now);
            else if (warning) t = go(State::PRE_ALERT, e.warning, now);
            else t = go(State::NORMAL, Reason::OK, now);
            break;
        case State::BREACH:
            if (critical || cold_chain_warning) t = go(State::BREACH, critical ? e.critical : reason_, now);
            else { clear_since_ = now; t = go(State::RECOVERY, Reason::CONDITIONS_CLEARED, now); }
            break;
        case State::RECOVERY:
            if (critical || cold_chain_warning) t = go(State::BREACH, critical ? e.critical : e.warning, now);
            else if (maintenance_only) t = go(State::PRE_ALERT, Reason::COMPRESSOR_ANOMALY, now);
            else if (now - clear_since_ >= th_.recovery_ms) t = go(State::NORMAL, Reason::OK, now);
            break;
    }
    control_compressor(in);
    return t;
}

void ColdChainFsm::control_compressor(const Inputs& in) {
    if (sensor_fault(in)) return;  // hold last actuator state: never switch blindly
    if (in.temp_c <= th_.temp_freeze_c) compressor_ = false;
    else if (in.temp_c >= th_.comp_on_above_c) compressor_ = true;
    else if (in.temp_c <= th_.comp_off_below_c) compressor_ = false;
}

Outputs ColdChainFsm::outputs(uint32_t now) const {
    Outputs o;
    o.compressor = compressor_;
    o.led_green = false;
    switch (state_) {
        case State::NORMAL: o.led_green = true; break;
        case State::PRE_ALERT: o.led_yellow = true; o.buzzer = (now / 1000) % 5 == 0; break;
        case State::BREACH: o.led_red = true; o.buzzer = !acked_; break;
        case State::RECOVERY: o.led_green = (now / 500) % 2 == 0; break;
    }
    return o;
}

}  // namespace cc
