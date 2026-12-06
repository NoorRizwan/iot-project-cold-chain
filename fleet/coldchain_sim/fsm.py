"""Cold-chain safety FSM (Python mirror of firmware/lib/coldchain_core/fsm.cpp).

Four states, deterministic, driven only by (inputs, now_ms) so it is unit-testable:

    NORMAL --(out of range / door ajar / compressor anomaly)--> PRE_ALERT
    PRE_ALERT --(excursion > EXCURSION_MS / door > DOOR_BREACH_MS)--> BREACH
    NORMAL|PRE_ALERT --(critical: >=12C, <=0C, sensor fault)--> BREACH
    BREACH --(all conditions clear)--> RECOVERY
    RECOVERY --(clear for RECOVERY_MS)--> NORMAL
    RECOVERY --(any violation)--> BREACH          (hysteresis: no flapping)

Thresholds follow WHO 2-8 C vaccine storage guidance; time constants are scaled down
("demo profile") so the behaviour can be shown live. Production values are in
docs/requirements.md.
"""
from __future__ import annotations

import math
from dataclasses import dataclass, field
from enum import Enum


class State(str, Enum):
    NORMAL = "NORMAL"
    PRE_ALERT = "PRE_ALERT"
    BREACH = "BREACH"
    RECOVERY = "RECOVERY"


@dataclass(frozen=True)
class Thresholds:
    temp_min_c: float = 2.0
    temp_max_c: float = 8.0
    temp_crit_high_c: float = 12.0
    temp_freeze_c: float = 0.0
    setpoint_c: float = 5.0
    comp_on_above_c: float = 6.0
    comp_off_below_c: float = 3.5
    excursion_ms: int = 20_000
    door_warn_ms: int = 10_000
    door_breach_ms: int = 30_000
    recovery_ms: int = 15_000


@dataclass
class Inputs:
    temp_c: float
    humidity_pct: float
    door_open: bool
    anomaly: bool = False


@dataclass
class Outputs:
    compressor: bool = False
    buzzer: bool = False
    led_green: bool = True
    led_yellow: bool = False
    led_red: bool = False


@dataclass
class Transition:
    from_state: State
    to_state: State
    reason: str


@dataclass
class ColdChainFSM:
    th: Thresholds = field(default_factory=Thresholds)
    state: State = State.NORMAL
    reason: str = "OK"
    compressor: bool = False
    acked: bool = False
    _excursion_since: int | None = None
    _door_since: int | None = None
    _clear_since: int | None = None
    _state_since: int = 0

    # ---- evaluation helpers -------------------------------------------------
    def _sensor_fault(self, i: Inputs) -> bool:
        return math.isnan(i.temp_c) or i.temp_c < -40.0 or i.temp_c > 85.0

    def _evaluate(self, i: Inputs, now: int) -> tuple[str | None, str | None]:
        """Returns (critical_reason, warning_reason)."""
        th = self.th
        if self._sensor_fault(i):
            return "SENSOR_FAULT", None
        # timers
        out_of_range = i.temp_c > th.temp_max_c or i.temp_c < th.temp_min_c
        self._excursion_since = (self._excursion_since if self._excursion_since is not None else now) if out_of_range else None
        self._door_since = (self._door_since if self._door_since is not None else now) if i.door_open else None

        if i.temp_c >= th.temp_crit_high_c:
            return "TEMP_CRITICAL", None
        if i.temp_c <= th.temp_freeze_c:
            return "FREEZE", None
        if self._excursion_since is not None and now - self._excursion_since >= th.excursion_ms:
            return "EXCURSION", None
        if self._door_since is not None and now - self._door_since >= th.door_breach_ms:
            return "DOOR_BREACH", None

        if i.temp_c > th.temp_max_c:
            return None, "TEMP_HIGH"
        if i.temp_c < th.temp_min_c:
            return None, "TEMP_LOW"
        if self._door_since is not None and now - self._door_since >= th.door_warn_ms:
            return None, "DOOR_AJAR"
        if i.anomaly:
            return None, "COMPRESSOR_ANOMALY"
        return None, None

    def _go(self, to: State, reason: str, now: int) -> Transition | None:
        if to == self.state and reason == self.reason:
            return None
        if to == self.state:
            self.reason = reason
            return None
        t = Transition(self.state, to, reason)
        self.state, self.reason, self._state_since = to, reason, now
        if to == State.BREACH:
            self.acked = False
        return t

    # ---- public API ---------------------------------------------------------
    def step(self, i: Inputs, now: int) -> Transition | None:
        critical, warning = self._evaluate(i, now)
        # compressor anomaly = maintenance warning: PRE_ALERT at most, never blocks recovery
        maintenance_only = warning == "COMPRESSOR_ANOMALY"
        cold_chain_warning = warning if not maintenance_only else None
        t: Transition | None = None

        if self.state in (State.NORMAL, State.PRE_ALERT):
            if critical:
                t = self._go(State.BREACH, critical, now)
            elif warning:
                t = self._go(State.PRE_ALERT, warning, now)
            else:
                t = self._go(State.NORMAL, "OK", now)
        elif self.state == State.BREACH:
            if critical or cold_chain_warning:
                t = self._go(State.BREACH, critical or self.reason, now)
            else:
                self._clear_since = now
                t = self._go(State.RECOVERY, "CONDITIONS_CLEARED", now)
        elif self.state == State.RECOVERY:
            if critical or cold_chain_warning:
                t = self._go(State.BREACH, critical or cold_chain_warning, now)
            elif maintenance_only:
                t = self._go(State.PRE_ALERT, "COMPRESSOR_ANOMALY", now)
            elif self._clear_since is not None and now - self._clear_since >= self.th.recovery_ms:
                t = self._go(State.NORMAL, "OK", now)

        self._control_compressor(i)
        return t

    def _control_compressor(self, i: Inputs) -> None:
        th = self.th
        if self._sensor_fault(i):
            return  # hold last actuator state (fail-safe, no blind switching)
        if i.temp_c <= th.temp_freeze_c:
            self.compressor = False
        elif i.temp_c >= th.comp_on_above_c:
            self.compressor = True
        elif i.temp_c <= th.comp_off_below_c:
            self.compressor = False

    def ack(self) -> None:
        self.acked = True

    def outputs(self, now: int) -> Outputs:
        blink = (now // 500) % 2 == 0
        o = Outputs(compressor=self.compressor, led_green=False)
        if self.state == State.NORMAL:
            o.led_green = True
        elif self.state == State.PRE_ALERT:
            o.led_yellow = True
            o.buzzer = (now // 1000) % 5 == 0  # short chirp every 5 s
        elif self.state == State.BREACH:
            o.led_red = True
            o.buzzer = not self.acked
        elif self.state == State.RECOVERY:
            o.led_green = blink
        return o
