# M1 · Noor Rizwan (BSSE23042) — Firmware, HAL, FSM, TinyML

## You own
`firmware/` (all of it) and `ml/`. CLO-1, CLO-2.

## How it works (explain in this order)
1. **Layers.** `lib/coldchain_core` has no Arduino dependency: FSM, HAL *interfaces* (`hal.h`), `Controller`,
   ring buffer, vibration features, JSON. `src/` binds the HAL to real drivers (`hal_esp32.cpp`: DHT22,
   switches, relay, LEDC buzzer, ADC). The same core runs in the native unit tests with mocks
   (`test/test_native/mocks.h`). That is the whole point of a HAL.
2. **FreeRTOS tasks** (`main.cpp`) — the task watchdog is reconfigured (30 s, idle tasks not monitored) because the TLS handshake is CPU-bound for seconds on the simulator: control (prio 4, 1 s, core 1), vibration/TinyML (prio 3, 2 s, core 1),
   display (prio 1), comms (prio 2, core 0 next to Wi-Fi). Periodic work uses `vTaskDelayUntil` (no drift,
   no `delay()`). Data moves through queues (`g_out`, `g_cmds`) and a mutex-protected snapshot. `loop()`
   deletes itself.
   The MQTT library's own task is pinned to core 0 (`--wrap` in `platformio.ini`, code in `net.cpp`). Without that it
   sometimes ran on core 1 at priority 23 (priority inheritance) and stopped the safety loop during the handshake.
3. **FSM** (`fsm.cpp`): NORMAL → PRE_ALERT (out of 2–8 °C, door ajar, compressor anomaly) → BREACH
   (excursion > 20 s, ≥ 12 °C, ≤ 0 °C, door > 30 s, sensor fault) → RECOVERY (must stay clear for 15 s)
   → NORMAL. A temperature/door violation during RECOVERY goes straight back to BREACH (hysteresis, no flapping); a compressor anomaly alone is maintenance → PRE_ALERT, never BREACH.
   It is deterministic: `step(inputs, now_ms)`. Timer arithmetic is `uint32` subtraction, which is safe across
   the 49-day `millis()` wrap (there is a test for it).
4. **Fail-safe:** 3 consecutive failed/NaN DHT22 reads mean BREACH `SENSOR_FAULT` (one glitch or the 2 s power-up delay is tolerated), and the compressor **holds** its last
   state (never switched blindly). Freezing (≤ 0 °C) forces the compressor OFF. The compressor thermostat uses
   hysteresis (ON ≥ 6 °C, OFF ≤ 3.5 °C) to avoid short-cycling.
5. **TinyML pipeline:** 256 samples @ 1 kHz → 8 features (RMS, peak, crest, kurtosis, Goertzel amplitudes at
   1× = 50 Hz, 2×, bearing defect BPFO = 157 Hz, high-frequency energy) → standardise → int8 quantise
   → TFLite Micro (FullyConnected + Softmax only) → 3 classes. Anomaly score = 1 − P(normal), debounced
   (3 windows above 0.6 to set, 3 below 0.4 to clear).
6. **Model:** Dense 16-12-3, trained on 4 500 synthetic windows, full-int8 post-training quantisation with a
   representative dataset. **97.9 %** on an independent test set, **97.75 %** on windows produced by the
   *firmware's own* C++ code, 3.6 kB, 8 kB arena. The golden-vector test proves the C++ features equal the
   Python features.
7. **Why synthetic vibration?** Wokwi's MPU6050 gives static values. `KnobVibration` implements
   `IVibrationSensor` with a physics model (imbalance = strong 1×; bearing wear = impacts at BPFO exciting a
   400 Hz resonance). A real build swaps in an MPU6050 driver; nothing above the HAL changes.

## Likely viva questions
* *The catalog lists Edge Impulse; why TensorFlow?* Edge Impulse is a hosted front-end to the same
  toolchain (Keras → int8 TFLite → TFLite Micro). Training directly in TensorFlow 2.22 keeps the pipeline
  reproducible in CI (retrain + accuracy gate on every push) and lets a golden-vector test prove the C++
  features match Python. The deployed artefact is the same kind Edge Impulse would export.
* *Why FreeRTOS tasks instead of `loop()`?* Deterministic periods, priorities (safety above comms), and a
  slow TLS reconnect can't block the alarm.
* *Why int8?* About 4× smaller than float32, uses integer DSP paths on the ESP32, and accuracy loss here is 0.0 pp.
* *What if Wi-Fi dies?* The FSM and alarm are 100 % local. Telemetry is buffered (48 msgs, drop-oldest).
* *Where is the HAL used in tests?* `test_controller_sensor_failure_is_failsafe` injects a failed read with `MockClimate`.
* *Hard or soft real-time?* Local alarm = hard (≤ 1 s, on the device); dashboard = soft.
* *Which firmware bugs did you find in the simulator?* (1) The TLS handshake could block the safety loop for 8-10 s,
  fixed by pinning the MQTT task to core 0; the control task now warns if a cycle is late. (2) On some boots the display
  task printed a null text pointer in its first frame and never returned, fixed with printable defaults in `DisplayModel`.

## Run your part
```bash
cd firmware
pio test -e native          # 25 unit tests
pio run -e van-01           # build, then start Wokwi
python ../ml/train.py       # retrain + export the model (needs: pip install -r ../ml/requirements.txt)
```
