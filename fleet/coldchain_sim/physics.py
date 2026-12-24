"""First-order thermal model of a refrigerated van compartment.

dT/dt = (T_ambient - T) / tau  - cooling_rate * compressor + door_leak * door_open
Lahore summer ambient (~35 C) makes failures show up within a minute of demo time.
"""
from __future__ import annotations

import random
from dataclasses import dataclass


@dataclass
class ThermalModel:
    temp_c: float = 5.0
    humidity_pct: float = 60.0
    ambient_c: float = 35.0
    tau_s: float = 300.0          # insulation time constant
    cooling_c_per_s: float = 0.16  # compressor capacity
    door_c_per_s: float = 0.12     # extra heat when door is open
    compressor_failed: bool = False

    def step(self, dt_s: float, compressor_on: bool, door_open: bool) -> None:
        cooling = self.cooling_c_per_s if (compressor_on and not self.compressor_failed) else 0.0
        d = (self.ambient_c - self.temp_c) / self.tau_s - cooling + (self.door_c_per_s if door_open else 0.0)
        self.temp_c += d * dt_s + random.gauss(0, 0.02)
        target_h = 75.0 if door_open else 60.0
        self.humidity_pct += (target_h - self.humidity_pct) * 0.05 + random.gauss(0, 0.2)
