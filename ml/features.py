"""Vibration features — exact Python mirror of firmware/lib/coldchain_core/src/vib_features.cpp."""
from __future__ import annotations

import numpy as np

ROTOR_HZ = 50.0
BPFO_HZ = 157.0
FS = 1000.0
WINDOW = 256
FEATURE_NAMES = ["rms", "peak", "crest", "kurtosis", "amp_1x", "amp_2x", "amp_bpfo", "hf_rms"]
CLASSES = ["normal", "imbalance", "bearing_wear"]


def goertzel_amplitude(x: np.ndarray, f: float, fs: float = FS) -> float:
    w = 2.0 * np.pi * f / fs
    coeff = 2.0 * np.cos(w)
    s1 = s2 = 0.0
    for v in x.astype(np.float64):
        s0 = v + coeff * s1 - s2
        s2, s1 = s1, s0
    power = s1 * s1 + s2 * s2 - coeff * s1 * s2
    return float(2.0 * np.sqrt(max(power, 0.0)) / len(x))


def extract_features(x: np.ndarray, fs: float = FS) -> np.ndarray:
    x = np.asarray(x, dtype=np.float32).astype(np.float64)
    n = len(x)
    mean = x.mean()
    rms = np.sqrt(np.mean(x * x))
    peak = np.max(np.abs(x))
    d = x - mean
    m2 = np.mean(d ** 2)
    m4 = np.mean(d ** 4)
    hf = np.sqrt(np.sum(np.diff(x) ** 2) / (n - 1))
    return np.array([
        rms, peak, peak / rms if rms > 1e-9 else 0.0, m4 / (m2 * m2) if m2 > 1e-12 else 0.0,
        goertzel_amplitude(x, ROTOR_HZ, fs), goertzel_amplitude(x, 2 * ROTOR_HZ, fs),
        goertzel_amplitude(x, BPFO_HZ, fs), hf,
    ], dtype=np.float32)
