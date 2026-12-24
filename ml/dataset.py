"""Synthetic compressor-vibration dataset (same signal model as firmware VibSynth).

Signal = 1x shaft sine + 2x harmonic + Gaussian noise
  imbalance     -> strongly amplified 1x component
  bearing_wear  -> periodic impacts at the outer-race defect frequency (BPFO ~157 Hz) that
                   excite a decaying 400 Hz structural resonance (classic envelope signature)
Randomised speed (+-3 %), phases, amplitudes, noise and severity give a realistic spread;
early-stage faults overlap healthy units and 20 % of windows contain a single transient knock
(door slam / road bump) that resembles one bearing impact - so the task is not trivially separable.
"""
from __future__ import annotations

import numpy as np

from features import BPFO_HZ, FS, ROTOR_HZ, WINDOW, extract_features


def synth(mode: int, severity: float, rng: np.random.Generator, n: int = WINDOW, fs: float = FS) -> np.ndarray:
    f_rot = ROTOR_HZ * (0.97 + 0.06 * rng.random())
    ph1, ph2 = 2 * np.pi * rng.random(), 2 * np.pi * rng.random()
    a1 = 0.08 + 0.07 * rng.random()
    a2 = 0.01 + 0.02 * rng.random()
    noise = 0.02 + 0.02 * rng.random()
    imp_amp = 0.0
    if mode == 1:
        a1 += 0.04 + 0.6 * severity          # early-stage imbalance overlaps healthy units
    if mode == 2:
        imp_amp = 0.04 + 0.85 * severity     # incipient bearing defects are faint
        noise += 0.01
    knock_at = int(rng.random() * n) if rng.random() < 0.2 else -1   # confounder: door slam / road bump
    knock_amp = 0.2 + 0.4 * rng.random()
    t = np.arange(n) / fs
    x = a1 * np.sin(2 * np.pi * f_rot * t + ph1) + a2 * np.sin(4 * np.pi * f_rot * t + ph2) + noise * rng.standard_normal(n)
    if knock_at >= 0:
        k = np.arange(n - knock_at)
        x[knock_at:] += knock_amp * np.exp(-k / (0.004 * fs)) * np.sin(2 * np.pi * 400.0 * k / fs)
    if imp_amp > 0:
        bpfo = BPFO_HZ * f_rot / ROTOR_HZ
        period = fs / bpfo
        next_impact = period * rng.random()
        ring, since = 0.0, 0
        decay = np.exp(-1.0 / (0.004 * fs))
        for i in range(n):
            if i >= next_impact:
                ring = imp_amp * (0.8 + 0.4 * rng.random())
                since = 0
                next_impact += period
            x[i] += ring * np.sin(2 * np.pi * 400.0 * since / fs)
            ring *= decay
            since += 1
    return x.astype(np.float32)


def make_dataset(n_per_class: int, seed: int) -> tuple[np.ndarray, np.ndarray]:
    rng = np.random.default_rng(seed)
    X, y = [], []
    for mode in range(3):
        for _ in range(n_per_class):
            sev = rng.random()
            X.append(extract_features(synth(mode, sev, rng)))
            y.append(mode)
    return np.stack(X), np.array(y, dtype=np.int64)
