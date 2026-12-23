# SP-01 · Zero-Trust Cold-Chain Vaccine Monitoring Platform

**SE461T Internet of Things — Fall 2026 · ITU Lahore · Semester project (Track A, SP-01)**

| Role | Member | ID | Owns |
|---|---|---|---|
| M1 Firmware + TinyML | Noor Rizwan | BSSE23042 | `firmware/`, `ml/` |
| M2 Networking | Tehreem | BSSE23086 | `fleet/`, MQTT topics/QoS/LWT, offline buffering, `bench/` |
| M3 Backend | Abdullah | BSSE23070 | `docker-compose.yml`, `nodered/`, `grafana/`, `dashboard/` |
| M4 Security / DevOps | Menahil | BSSE23071 | `pki/`, `broker/`, `ota/`, `tools/`, `.github/`, `docs/threat-model.md`, `docs/gdpr.md` |

An end-to-end platform that monitors refrigerated vaccine vans. Each van keeps vaccines inside the WHO
2–8 °C band using an on-device safety state machine. It detects compressor wear with an int8 TinyML model,
keeps working through cellular blackouts (store-and-forward plus MQTT Last Will), and streams mTLS-authenticated
telemetry to a containerised edge stack: Mosquitto → Node-RED → InfluxDB 3 → Grafana, plus a live WebSocket
UI. Firmware is updated with signed A/B over-the-air (OTA) updates that roll back automatically if the new
version fails its self-test.

**100 % simulated, no hardware needed:** 2 ESP32 vans run in Wokwi and 8 more vans come from a Python fleet
simulator that uses the same protocol and the same certificates.

```mermaid
flowchart LR
  subgraph Edge["Perception / edge layer"]
    W1["ESP32 van-01 (Wokwi)<br/>FreeRTOS · HAL · FSM · TinyML"]
    W2["ESP32 van-02 (Wokwi)"]
    S["Fleet simulator<br/>van-03 … van-10"]
  end
  subgraph Net["Network layer (zero trust)"]
    B["Mosquitto 2.1.4<br/>mTLS :8883 · ACL · CRL"]
    O["OTA server (nginx)<br/>HTTPS + mTLS :18443"]
  end
  subgraph Proc["Processing / storage"]
    N["Node-RED 5<br/>ingest · GDPR · escalation · API"]
    I[("InfluxDB 3 Core<br/>coldchain 30 d · audit 365 d")]
  end
  subgraph App["Application layer"]
    G["Grafana 13<br/>dashboards + alert rules"]
    D["Live UI (FastAPI)<br/>WebSocket"]
  end
  W1 & W2 & S -- "MQTT QoS1 telemetry / QoS2 alerts / LWT" --> B
  W1 & W2 -- "signed image" --> O
  B --> N --> I --> G
  B --> D
  G -- webhook --> N
  N -- "cmd/* (ack, OTA)" --> B
```

## Versions (all pinned, no `latest` tags)

| Component | Version | Note |
|---|---|---|
| Eclipse Mosquitto | **2.1.4** | 2.1.0–2.1.2 carry CVE-2026-110486 (critical, pre-auth RCE over WebSockets) |
| InfluxDB | **3 Core 3.12.2** (`influxdb:3.12.2-core`) | SQL / Flight SQL. Flux is not part of InfluxDB 3 |
| Node-RED | **5.0.9** | Node.js 24 |
| Grafana | **13.3.2** | newest self-managed image on Docker Hub |
| ESP32 toolchain | **pioarduino 55.03.39** = Arduino-ESP32 **3.3.9** on ESP-IDF **5.5.4** | official PlatformIO platform is frozen on core 2.x |
| TinyML | TensorFlow **2.22** → int8 TFLite → TFLite Micro (`ESP_TF` 2.1.2) | |
| Python | 3.13 · paho-mqtt 2.2 · FastAPI 0.165 · aiomqtt 2.5 | |
| CI | GitHub Actions (`checkout@v7`, `setup-python@v7`, `cache@v6`, `upload-artifact@v7`) | |

---

## 1 · Quick start: one command

Prerequisites: **Docker Desktop** (macOS, Windows or Linux) and **Git**.

```bash
git clone https://github.com/NoorRizwan/iot-project-cold-chain.git
cd iot-project-cold-chain
docker compose up -d --build
docker compose logs setup        # prints the generated passwords (also stored in ./secrets/)
```

The first start generates a fresh PKI (root CA, broker, OTA server, 10 device and 4 service certificates, CRL,
OTA signing key) and every password and token. Nothing secret is stored in git. Each container mounts only
the CA certificate and its own key pair; the CA key and the OTA signing key are never mounted into a service.

| Service | URL | Login |
|---|---|---|
| Grafana dashboard | http://localhost:3000 | `admin` / `secrets/grafana_admin_password.txt` |
| Live fleet UI (WebSocket) | http://localhost:8080 | — |
| Node-RED flows | http://localhost:1880 | `admin` / `secrets/nodered_admin_password.txt` |
| MQTT broker | `mqtts://localhost:8883` | client certificate only |
| OTA server | `https://localhost:18443` | device certificate only |

Within about 30 seconds, 8 simulated vans are streaming data. The simulator randomly injects door openings,
compressor failures and WAN blackouts, so the FSM, the escalation chain and the offline buffering are all
visible without any manual steps.

Verify everything with the end-to-end test (23 checks):

```bash
bash tools/smoke_test.sh
```

Stop with `docker compose down`. Add `-v` to also wipe the stored data.

### Windows notes
Run every command in **Git Bash** (installed with Git for Windows), not CMD. Clone into a short path such as
`C:\sp01` and enable long paths once (the TFLite Micro sources have deep folders):
`git config --global core.longpaths true`, plus in an *administrator* PowerShell
`New-ItemProperty -Path "HKLM:\SYSTEM\CurrentControlSet\Control\FileSystem" -Name LongPathsEnabled -Value 1 -PropertyType DWORD -Force`.
Use `python` instead of `python3` if `python3` opens the Microsoft Store.

## 2 · Run the ESP32 vans in Wokwi

1. Install VS Code with the **PlatformIO IDE** and **Wokwi for VS Code** extensions. Then press F1 →
   **"Wokwi: Request a new License"** (a free 30-day license).
2. Start the stack first (step 1). The firmware build embeds the device certificate from `pki/out/`.
3. Build:
   ```bash
   cd firmware
   pio run -e van-01        # first build ≈ 5 min (compiles TFLite Micro), then incremental
   ```
4. In VS Code: F1 → **"Wokwi: Select Config File"** → `firmware/wokwi/van-01/wokwi.toml` → F1 →
   **"Wokwi: Start Simulator"**.
5. The serial monitor shows `MQTT connected (mTLS) to host.wokwi.internal`, and **van-01** appears in Grafana
   and the live UI.

Inside the simulator:

| Control | Effect |
|---|---|
| Click the **DHT22** and set the temperature to 9 °C | PRE_ALERT, then BREACH after 20 s (EXCURSION); set 13 °C for an immediate BREACH |
| **door** switch to the right | door open: DOOR_AJAR after 10 s, DOOR_BREACH after 30 s |
| **compressor wear** knob | ⅓–⅔ = imbalance, > ⅔ = bearing wear → the TinyML model flags `COMPRESSOR_ANOMALY` |
| **ACK ALARM** button | silences the buzzer (the red LED stays on until conditions recover) |
| **WAN link** switch to the right | cellular blackout: data is buffered (`b` counter on the OLED), the broker fires the LWT after about 22 s, and the buffer is replayed in order on reconnect |

> **If van-01 never connects** (serial shows `MQTT transport error`), your Wokwi extension is not using the
> bundled private gateway. Download `wokwigw` from https://github.com/wokwi/wokwigw/releases, run it, and add
> these lines to `firmware/wokwi/van-01/wokwi.toml`:
> ```toml
> [net]
> gateway = "ws://localhost:9011"
> ```

## 3 · Demonstrations for the viva

```bash
pip install -r tools/requirements.txt
KEY=$(cat secrets/ops_api_key.txt)

# Acknowledge an alarm through the operator API (written to the audit log)
curl -X POST localhost:1880/api/ack/van-04 -H "X-API-Key: $KEY" -H "content-type: application/json" -d '{"actor":"menahil"}'

# Signed OTA update to the Wokwi ESP32 (it must be running): build 1.1.0, sign, publish, follow status
python tools/ota_release.py van-01 1.1.0
# Tampered image: the device rejects it ("invalid ECDSA signature")
python tools/ota_release.py van-01 1.1.1 --tamper
# Broken firmware: the device boots it, fails the 90 s self-test, and the bootloader rolls back
python tools/ota_release.py van-01 1.2.0 --faulty
# Windows without a local PlatformIO build: publish the prebuilt images instead (py = Python launcher)
#   py tools\ota_release.py van-01 1.1.0 --no-build --bin firmware\.pio\ota-images\van-01-1.1.0.bin
#   py tools\ota_release.py van-01 1.2.0 --no-build --bin firmware\.pio\ota-images\van-01-1.2.0-faulty.bin --faulty
# Keep the VS Code window visible during an update: Wokwi pauses the simulation when it is hidden.

# Certificate revocation: van-07 is cut off at the TLS layer
bash tools/revoke.sh van-07
```

The full 10-minute live-defence script is in [`docs/demo-script.md`](docs/demo-script.md).

## 4 · Tests and quality assurance

| What | Command | Where it runs |
|---|---|---|
| Firmware unit tests: FSM, controller with **mocked sensors and fault injection**, ring buffer, TinyML feature parity with Python, JSON contract, OTA anti-downgrade (25 tests) | `cd firmware && pio test -e native` | CI + local (Linux/macOS) |
| Firmware builds (van-01, van-02, fault-injected) | `pio run -e van-01 -e van-02 -e van-01-faulty` | CI |
| Fleet simulator + dashboard unit tests | `cd fleet && pytest` · `cd dashboard && pytest` | CI |
| TinyML retrain + int8 accuracy gate (≥ 90 %) + validation on firmware-generated signals | `python ml/train.py` | CI |
| Whole-stack end-to-end (mTLS, ACL, ingestion, GDPR, API auth, audit, OTA mTLS, Grafana) | `bash tools/smoke_test.sh` | CI + local |
| Protocol benchmarks (QoS × packet loss, link interruptions, mTLS handshake, payload size) | `docker compose --profile bench run --rm bench` | local |

## 5 · Repository map

```
broker/       Mosquitto config (mTLS-only listener, CRL) and least-privilege ACL
pki/          OpenSSL CA scripts: gen_pki.sh, revoke.sh (output in pki/out/, git-ignored)
tools/setup/  one-shot container that generates the PKI and secrets on first `docker compose up`
firmware/     ESP32 PlatformIO project
  lib/coldchain_core/   hardware-independent: FSM, HAL interfaces, controller, ring buffer, features, JSON
  lib/coldchain_model/  TFLite Micro classifier and generated int8 model
  src/                  FreeRTOS tasks, ESP32 HAL drivers, Wi-Fi/SNTP/esp-mqtt, signed OTA, OLED
  test/test_native/     Unity tests with mocked HAL
  wokwi/van-0X/         Wokwi circuits (diagram.json, wokwi.toml)
ml/           dataset generator, feature extractor (Python mirror), training + int8 export
fleet/        Python fleet simulator (MQTT 5, mTLS, LWT, offline ring buffer)
nodered/      Node-RED settings and flows (ingest, GDPR, escalation, operator API)
grafana/      provisioned datasources, dashboard, alert rules, contact point
dashboard/    FastAPI + WebSocket live fleet UI
ota/          nginx HTTPS+mTLS firmware server
bench/        protocol benchmark harness and results
tools/        ota_release.py, smoke_test.sh
docs/         requirements, threat model, GDPR, demo script, viva notes per member
report/       IEEE-format LaTeX report (upload this folder to Overleaf)
```

## 6 · Troubleshooting

| Symptom | Fix |
|---|---|
| `docker compose up` fails with a port in use | something else uses 1880/3000/8080/18443/8883: stop it or change the left side of the port mapping |
| Firmware build: `PKI material not found` | run `docker compose up -d --build` first (it creates `pki/out/`) |
| A Grafana panel says "table not found" | wait for the first data (about 30 s after start) |
| Windows: `bad interpreter` / `\r` errors | clone with Git ≥ 2.40 (`.gitattributes` forces LF), or run `git config core.autocrlf false` and re-clone |
| OTA fails with `ESP_ERR_HTTP_CONNECT` / `mbedtls_ssl_handshake returned -0x7280` | another program holds `[::1]:<port>`: check with `netstat -ano \| findstr :18443` and move the OTA port (`docker-compose.yml`, `--ota-port`) |
| OTA stops at 75 % with `ESP_FAIL` | the simulation was paused (window hidden) or nginx closed the connection; keep Wokwi visible (nginx already paces downloads) |
| Reset everything | `docker compose down -v && rm -rf pki/out secrets/*.txt secrets/*.json` |
