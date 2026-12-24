"""How early does the int8 model see a fault, and how often would a healthy van raise a false alarm?

Uses the exported model and the same signal model as the firmware (dataset.synth). Two studies:
  1. detection rate per window against fault severity (0 = incipient, 1 = severe);
  2. false-alarm rate on healthy signals, before and after the firmware's debouncer
     (raise after 3 windows > 0.6, clear after 3 windows < 0.4; one window every 2 s).
Usage: python ml/train.py && python ml/robustness.py   -> ml/out/robustness.json
"""
import json
from pathlib import Path

import numpy as np
import tensorflow as tf

from dataset import synth
from features import extract_features

HERE = Path(__file__).resolve().parent
META = (HERE.parent / "firmware/lib/coldchain_model/src/model_meta.h").read_text()


def arr(name):
    line = next(x for x in META.splitlines() if name in x and "{" in x)
    return np.array([float(v.strip().rstrip("f")) for v in line.split("{")[1].split("}")[0].split(",")])


mu, sd = arr("kFeatMean"), arr("kFeatStd")
interp = tf.lite.Interpreter(model_path=str(HERE / "out/model_int8.tflite"))
interp.allocate_tensors()
inp, out = interp.get_input_details()[0], interp.get_output_details()[0]
(si, zi), (so, zo) = inp["quantization"], out["quantization"]


def scores(X):
    """Return class probabilities for a batch of feature vectors."""
    p = []
    for x in (X - mu) / sd:
        interp.set_tensor(inp["index"], np.clip(np.round(x / si + zi), -128, 127).astype(np.int8)[None])
        interp.invoke()
        p.append((interp.get_tensor(out["index"])[0].astype(int) - zo) * so)
    return np.array(p)


def debounce(s, need=3):
    """Same logic as firmware debounce.h (need=3 there); returns the number of raised alarms."""
    active, hits, raised = False, 0, 0
    for v in s:
        if not active:
            hits = hits + 1 if v > 0.6 else 0
            if hits >= need:
                active, hits, raised = True, 0, raised + 1
        else:
            hits = hits + 1 if v < 0.4 else 0
            if hits >= 3:
                active, hits = False, 0
    return raised


rng = np.random.default_rng(2026)
res = {"windows_per_point": 500, "severity": [], "imbalance": [], "bearing_wear": []}
for sev in (0.0, 0.05, 0.1, 0.15, 0.2, 0.3, 0.4, 0.6, 0.8, 1.0):
    res["severity"].append(sev)
    for mode, name in ((1, "imbalance"), (2, "bearing_wear")):
        X = np.stack([extract_features(synth(mode, sev, rng)) for _ in range(500)])
        res[name].append(float((1 - scores(X)[:, 0] > 0.6).mean()))
N = 43200                                          # 24 h of windows, one every 2 s
s = 1 - scores(np.stack([extract_features(synth(0, 0.0, rng)) for _ in range(N)]))[:, 0]
res["healthy_windows"] = N
res["false_positive_windows"] = int((s > 0.6).sum())
res["false_alarms_24h_by_windows_needed"] = {n: debounce(s, n) for n in (1, 2, 3, 4)}
(HERE / "out/robustness.json").write_text(json.dumps(res, indent=2))
print(json.dumps(res, indent=1))
