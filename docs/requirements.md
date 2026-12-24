# Requirements & SLAs — SP-01 Cold-Chain Platform

## Context
Vaccines and biologics must be kept between **+2 °C and +8 °C** (WHO). Freezing permanently damages
adsorbed vaccines such as DTP and HepB, and longer warm excursions reduce potency. A refrigerated van in
Lahore runs at ambient temperatures of up to 45 °C and loses cellular coverage on routes such as GT Road
and the Ring Road.

## Functional requirements
| ID | Requirement | Implemented in |
|---|---|---|
| FR-1 | Sample compartment temperature and humidity every 1 s; door state; compressor vibration every 2 s | `firmware/src/main.cpp` control and vibration tasks |
| FR-2 | Local fail-safe control that works without network: thermostat hysteresis, alarm LED/buzzer, 4-state safety FSM (NORMAL / PRE_ALERT / BREACH / RECOVERY) | `lib/coldchain_core/src/fsm.cpp` |
| FR-3 | Treat a sensor fault (NaN, out of physical range, failed read) as BREACH, and hold the compressor in its last state | `fsm.cpp::sensor_fault`, `controller.h` |
| FR-4 | Detect compressor bearing wear and imbalance on the device (TinyML) and raise a maintenance PRE_ALERT | `lib/coldchain_model`, `ml/` |
| FR-5 | Publish telemetry (QoS 1), FSM transitions (QoS 2) and presence (retained + LWT) over MQTT | `src/net.cpp`, `fleet/` |
| FR-6 | Buffer up to 48 (ESP32) / 500 (simulator) messages during a WAN blackout and replay them in order with their original timestamps | `ring_buffer.h`, `net.cpp`, `fleet/.../ringbuffer.py` |
| FR-7 | Store time series, alerts, presence, notifications, OTA events and an audit log | Node-RED → InfluxDB 3 |
| FR-8 | Escalate unacknowledged breaches: tier 1 dispatcher → tier 2 QA manager (60 s) → tier 3 responsible pharmacist (180 s) | Node-RED tab 2 |
| FR-9 | Authenticated operator commands (ack, reboot, repair) with an audit trail | Node-RED tab 3 |
| FR-10 | Live fleet view (< 1 s) plus historical dashboards and fleet-level alert rules | `dashboard/`, `grafana/` |
| FR-11 | Signed A/B OTA updates with anti-downgrade and automatic rollback | `src/ota.cpp`, `tools/ota_release.py` |

## Non-functional requirements / SLAs
| ID | Metric | Target | Measured (see `bench/results`, Grafana) |
|---|---|---|---|
| NFR-1 | Local alarm reaction to a critical temperature | ≤ 1 s (one control period) — **hard real-time, on the device** | 1 s period (`kSensorPeriodMs`) |
| NFR-2 | End-to-end latency device → database (LAN) | p95 ≤ 500 ms | p95 ≈ 3–40 ms (Grafana panel) |
| NFR-3 | Dashboard update | ≤ 2 s — soft real-time | WebSocket push on every message |
| NFR-4 | Telemetry delivery across link interruptions | 100 % for QoS 1 data | 100 % in all E4 scenarios |
| NFR-5 | Breach notification to on-call staff | ≤ 10 s after the FSM transition | QoS 2 alert → Node-RED → notification in < 1 s |
| NFR-6 | Security | mutual TLS on every device-facing link (MQTT and OTA) and for every MQTT client, least privilege, no plaintext MQTT listener, signed firmware | see `threat-model.md` |
| NFR-7 | Privacy | no direct identifiers stored; 30-day telemetry retention | see `gdpr.md` |
| NFR-8 | Footprint | firmware < 1.9 MB OTA slot, RAM < 50 % | 1.27 MB flash (64.8 %), 97.7 kB RAM (29.8 %) |
| NFR-9 | TinyML | ≥ 90 % int8 accuracy, < 5 ms inference, < 16 kB arena | 97.9 % (test), 97.75 % on firmware signals, 3.6 kB model, 8 kB arena |

## Demo profile vs. production values
Time constants are scaled down so the behaviour can be shown live:

| Constant | Demo | Production (recommended) |
|---|---|---|
| Excursion before BREACH | 20 s | 30 min cumulative above 8 °C |
| Door ajar warning / breach | 10 s / 30 s | 2 min / 10 min |
| Recovery window | 15 s | 10 min stable in band |
| Escalation tier 2 / tier 3 | 60 s / 180 s | 15 min / 60 min |
