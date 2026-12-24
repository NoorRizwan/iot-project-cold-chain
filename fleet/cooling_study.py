"""Monte-Carlo study of the safety FSM in closed loop with the thermal model (no broker needed).

For 1000 random starting points in the thermostat cycle it injects one fault and measures how long
the van takes to reach 8 C, PRE_ALERT and BREACH, with and without the TinyML maintenance warning.
All times are for the demo profile and the accelerated thermal model in physics.py.
Usage: cd fleet && python cooling_study.py   -> prints JSON
"""
import json
import random
import statistics as st

from coldchain_sim.fsm import ColdChainFSM, Inputs, State
from coldchain_sim.physics import ThermalModel

DT = 1.0                     # control period of the ESP32 firmware (s)
ML_DELAY = 6.0               # three 2 s vibration windows must agree before the flag is raised
TRIALS = 1000


def settle(seconds):
    """Run a healthy van so that the fault starts at a random point of the thermostat cycle."""
    van, fsm, t = ThermalModel(temp_c=random.uniform(4, 6)), ColdChainFSM(), 0.0
    temps = []
    while t < seconds:
        van.step(DT, fsm.compressor, False)
        fsm.step(Inputs(van.temp_c, van.humidity_pct, False), int(t * 1000))
        temps.append(van.temp_c)
        t += DT
    return van, fsm, t, temps


def trial(fault, use_ml):
    van, fsm, t0, _ = settle(random.uniform(120, 240))
    van.compressor_failed = fault == "compressor"
    door, t, r = fault == "door", t0, {"start_temp": van.temp_c}
    while "breach" not in r and t - t0 < 600:
        t += DT
        van.step(DT, fsm.compressor, door)
        ml = use_ml and van.compressor_failed and t - t0 >= ML_DELAY
        fsm.step(Inputs(van.temp_c, van.humidity_pct, door, ml), int(t * 1000))
        if van.temp_c > 8 and "above_8" not in r:
            r["above_8"] = t - t0
        if fsm.state == State.PRE_ALERT and "pre_alert" not in r:
            r["pre_alert"] = t - t0
        if fsm.state == State.BREACH:
            r["breach"], r["breach_temp"], r["reason"] = t - t0, van.temp_c, fsm.reason
    return r


def summary(rows, key):
    v = sorted(r[key] for r in rows if key in r)
    if not v:
        return None
    return {"n": len(v), "median": round(st.median(v), 2), "p5": round(v[int(.05 * len(v))], 2), "p95": round(v[int(.95 * len(v)) - 1], 2)}


random.seed(2026)
temps = settle(3600 * 6)[3][300:]
out = {"healthy_6h": {"min": round(min(temps), 2), "max": round(max(temps), 2), "mean": round(st.fmean(temps), 2),
                      "in_band_pct": round(100 * sum(2 <= x <= 8 for x in temps) / len(temps), 2)}}
for name, fault, ml in (("compressor_with_ml", "compressor", True), ("compressor_without_ml", "compressor", False), ("door_open", "door", False)):
    rows = [trial(fault, ml) for _ in range(TRIALS)]
    out[name] = {k: summary(rows, k) for k in ("start_temp", "above_8", "pre_alert", "breach", "breach_temp")}
    out[name]["lead_time"] = summary([{"lead": r["breach"] - r["pre_alert"]} for r in rows if "breach" in r and "pre_alert" in r], "lead")
    out[name]["reasons"] = {x: sum(r.get("reason") == x for r in rows) for x in {r.get("reason") for r in rows}}
print(json.dumps(out, indent=1))
