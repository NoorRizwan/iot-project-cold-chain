import math

from coldchain_sim.fsm import ColdChainFSM, Inputs, State, Thresholds

TH = Thresholds()


def run(fsm, seq):
    """seq: list of (t_ms, temp, door, anomaly) -> list of states after each step."""
    out = []
    for t, temp, door, anom in seq:
        fsm.step(Inputs(temp, 60.0, door, anom), t)
        out.append(fsm.state)
    return out


def test_normal_in_range():
    f = ColdChainFSM()
    assert run(f, [(0, 5.0, False, False), (1000, 5.1, False, False)]) == [State.NORMAL] * 2


def test_temp_high_goes_pre_alert_then_breach_after_excursion():
    f = ColdChainFSM()
    f.step(Inputs(8.5, 60, False), 0)
    assert f.state == State.PRE_ALERT and f.reason == "TEMP_HIGH"
    f.step(Inputs(8.6, 60, False), TH.excursion_ms - 1)
    assert f.state == State.PRE_ALERT
    f.step(Inputs(8.7, 60, False), TH.excursion_ms)
    assert f.state == State.BREACH and f.reason == "EXCURSION"


def test_short_excursion_recovers_to_normal_without_breach():
    f = ColdChainFSM()
    run(f, [(0, 8.5, False, False), (5000, 7.0, False, False)])
    assert f.state == State.NORMAL


def test_critical_temp_is_immediate_breach():
    f = ColdChainFSM()
    f.step(Inputs(12.0, 60, False), 0)
    assert f.state == State.BREACH and f.reason == "TEMP_CRITICAL"


def test_freeze_is_breach_and_compressor_off():
    f = ColdChainFSM()
    f.compressor = True
    f.step(Inputs(-0.5, 60, False), 0)
    assert f.state == State.BREACH and f.reason == "FREEZE"
    assert f.compressor is False


def test_sensor_fault_nan_is_failsafe_breach_and_holds_actuator():
    f = ColdChainFSM()
    f.compressor = True
    f.step(Inputs(math.nan, 60, False), 0)
    assert f.state == State.BREACH and f.reason == "SENSOR_FAULT"
    assert f.compressor is True


def test_door_ajar_warning_then_breach():
    f = ColdChainFSM()
    f.step(Inputs(5, 60, True), 0)
    assert f.state == State.NORMAL
    f.step(Inputs(5, 60, True), TH.door_warn_ms)
    assert f.state == State.PRE_ALERT and f.reason == "DOOR_AJAR"
    f.step(Inputs(5, 60, True), TH.door_breach_ms)
    assert f.state == State.BREACH and f.reason == "DOOR_BREACH"


def test_breach_recovery_requires_stable_window():
    f = ColdChainFSM()
    f.step(Inputs(13, 60, False), 0)
    f.step(Inputs(5, 60, False), 1000)
    assert f.state == State.RECOVERY
    f.step(Inputs(5, 60, False), 1000 + TH.recovery_ms - 1)
    assert f.state == State.RECOVERY
    f.step(Inputs(5, 60, False), 1000 + TH.recovery_ms)
    assert f.state == State.NORMAL


def test_relapse_during_recovery_returns_to_breach():
    f = ColdChainFSM()
    run(f, [(0, 13, False, False), (1000, 5, False, False), (2000, 8.5, False, False)])
    assert f.state == State.BREACH


def test_anomaly_is_pre_alert_only():
    f = ColdChainFSM()
    f.step(Inputs(5, 60, False, anomaly=True), 0)
    assert f.state == State.PRE_ALERT and f.reason == "COMPRESSOR_ANOMALY"


def test_compressor_hysteresis():
    f = ColdChainFSM()
    f.step(Inputs(6.2, 60, False), 0)
    assert f.compressor
    f.step(Inputs(4.5, 60, False), 1)
    assert f.compressor            # still on inside the hysteresis band
    f.step(Inputs(3.4, 60, False), 2)
    assert not f.compressor


def test_breach_buzzer_silenced_by_ack_but_red_led_stays():
    f = ColdChainFSM()
    f.step(Inputs(13, 60, False), 0)
    assert f.outputs(0).buzzer and f.outputs(0).led_red
    f.ack()
    o = f.outputs(0)
    assert not o.buzzer and o.led_red


def test_transition_object_reports_edges():
    f = ColdChainFSM()
    t = f.step(Inputs(13, 60, False), 0)
    assert t is not None and t.from_state == State.NORMAL and t.to_state == State.BREACH
    assert f.step(Inputs(13, 60, False), 10) is None   # no duplicate alert while state holds


def test_anomaly_never_escalates_or_blocks_recovery():
    f = ColdChainFSM()
    f.step(Inputs(13, 60, False), 0)                       # BREACH (critical temperature)
    f.step(Inputs(5, 60, False, anomaly=True), 1000)       # temp fine, compressor worn
    assert f.state == State.RECOVERY
    f.step(Inputs(5, 60, False, anomaly=True), 2000)
    assert f.state == State.PRE_ALERT and f.reason == "COMPRESSOR_ANOMALY"
