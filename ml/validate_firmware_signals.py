"""Evaluates the exported int8 model on features produced by the firmware's own C++ code
(VibSynth + extract_features), compiled for the host. Usage (repo root):
    g++ -std=c++17 -O2 -Ifirmware/lib/coldchain_core/src ml/tools/dump_cpp_features.cpp \
        firmware/lib/coldchain_core/src/vib_synth.cpp firmware/lib/coldchain_core/src/vib_features.cpp -o /tmp/dumpf
    /tmp/dumpf > ml/out/cpp_features.csv && python ml/validate_firmware_signals.py
"""
import json
from pathlib import Path

import numpy as np
import tensorflow as tf

HERE = Path(__file__).resolve().parent
data = np.loadtxt(HERE / "out/cpp_features.csv", delimiter=",")
y, X = data[:, 0].astype(int), data[:, 1:].astype(np.float32)
meta = (HERE.parent / "firmware/lib/coldchain_model/src/model_meta.h").read_text()


def arr(name):
    line = next(l for l in meta.splitlines() if name in l and "{" in l)
    return np.array([float(v.strip().rstrip("f")) for v in line.split("{")[1].split("}")[0].split(",")], dtype=np.float32)


mu, sd = arr("kFeatMean"), arr("kFeatStd")
interp = tf.lite.Interpreter(model_path=str(HERE / "out/model_int8.tflite"))
interp.allocate_tensors()
i, o = interp.get_input_details()[0], interp.get_output_details()[0]
s, z = i["quantization"]
pred = []
for x in (X - mu) / sd:
    interp.set_tensor(i["index"], np.clip(np.round(x / s + z), -128, 127).astype(np.int8)[None])
    interp.invoke()
    pred.append(int(np.argmax(interp.get_tensor(o["index"])[0])))
pred = np.array(pred)
acc = float((pred == y).mean())
cm = np.zeros((3, 3), int)
for t, p in zip(y, pred):
    cm[t, p] += 1
print(f"accuracy on firmware-generated signals: {acc:.4f}\n{cm}")
m = json.loads((HERE / "out/metrics.json").read_text())
m["firmware_signal_accuracy"] = acc
m["firmware_signal_confusion_matrix"] = cm.tolist()
(HERE / "out/metrics.json").write_text(json.dumps(m, indent=2))
