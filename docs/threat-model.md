# Threat Model — STRIDE + OWASP IoT Top 10

## Assets
Vaccine integrity (the physical asset), telemetry integrity (regulatory evidence), the actuation channel
(compressor and commands), firmware integrity, device identities (private keys), driver personal data,
and platform availability.

## Trust boundaries
1. Device ↔ cellular/Wi-Fi WAN ↔ broker (untrusted network)
2. Broker ↔ backend services (Docker network)
3. Operator ↔ Node-RED API / Grafana / live UI (HTTP)
4. CI / signing host ↔ OTA server ↔ device (supply chain)

## STRIDE analysis
| Threat | Example attack | Control in this project | Evidence / test |
|---|---|---|---|
| **S**poofing | Fake van injects "all fine" readings; rogue broker | mTLS on every MQTT connection (`require_certificate`), certificate CN = MQTT username (`use_identity_as_username`), the device pins our private CA | `smoke_test.sh`: no-cert client rejected |
| **T**ampering | Modify telemetry in transit; malicious firmware | TLS 1.2+/1.3 integrity; OTA images signed with ECDSA-P256, SHA-256 checked before the boot slot switches | `ota_release.py --tamper` → device rejects |
| **R**epudiation | Operator denies silencing an alarm | Every command goes through the authenticated API and is written to the `audit` DB (365 d); Grafana webhooks audited; Node-RED admin audit log | audit table in Grafana |
| **I**nformation disclosure | Sniff driver identities / routes | TLS on every device and MQTT link; HMAC pseudonymisation of driver IDs; GPS coarsened to ~1 km; InfluxDB bound to localhost | `smoke_test.sh` checks no raw `DRV-` IDs stored |
| **D**enial of service | Flood broker; huge payloads | `message_size_limit 16 kB`, `max_inflight`, `max_queued`, `max_keepalive`; local FSM keeps the van safe with no network | FSM tests run without network |
| **E**levation of privilege | Compromised van publishes commands to other vans | Per-identity ACL: devices can only write their own subtree and read their own `cmd/#`; the dashboard is read-only | `smoke_test.sh`: spoofing and dashboard writes denied |

## OWASP IoT Top 10 (2018) mapping
| # | Risk | Mitigation |
|---|---|---|
| I1 | Weak/guessable/hard-coded passwords | No passwords on devices (X.509 only); random 96–256-bit secrets generated per installation |
| I2 | Insecure network services | Only TLS listeners exposed; no plaintext MQTT; no broker WebSocket listener; InfluxDB on 127.0.0.1 only |
| I3 | Insecure ecosystem interfaces | API-key guard (constant-time compare), command allow-list, device-ID validation, Grafana webhook bearer auth |
| I4 | Lack of secure update mechanism | Signed A/B OTA over HTTPS+mTLS, anti-downgrade, automatic rollback |
| I5 | Insecure/outdated components | Pinned current versions; Mosquitto 2.1.4 (fixes CVE-2026-110486); CI rebuilds everything |
| I6 | Insufficient privacy protection | Pseudonymisation, minimisation, retention (`gdpr.md`) |
| I7 | Insecure data transfer/storage | TLS in transit; secrets git-ignored and mounted read-only |
| I8 | Lack of device management | Retained status + LWT presence, OTA status reporting, CRL revocation (`pki/revoke.sh`) |
| I9 | Insecure default settings | `allow_anonymous false`, Grafana sign-up/anonymous off, Node-RED editor protected |
| I10 | Lack of physical hardening | Out of scope for simulation; production: flash encryption + secure boot v2 |

## Key custody (least privilege)
Each container receives only `ca.crt` and its own key pair (see the per-file mounts in `docker-compose.yml`).
The root CA key (`pki/out/ca.key`) and the OTA signing key (`pki/out/ota-signing/ota_sign.key`) stay on the
operator host: only the one-shot `setup` container (PKI generation, revocation) and `tools/ota_release.py`
use them. A compromised broker, Node-RED, dashboard or OTA server can therefore neither issue certificates
nor sign firmware. `tools/smoke_test.sh` asserts that no running service can see these keys. Tagged releases
are signed in GitHub Actions from the `OTA_SIGNING_KEY` repository secret.

## Known limitations (development trade-offs, stated honestly)
* **Key file permissions:** private keys are mode 644 so non-root containers can read them on Linux hosts.
  Production: per-service Docker secrets / Vault, keys generated on the device and never exported.
* **Certificate validity dates are not checked on the ESP32:** the prebuilt Arduino-ESP32 libraries ship
  with `MBEDTLS_HAVE_TIME_DATE` disabled. Mitigation: CA pinning + short-lived certificates + broker-side CRL.
  Production: enable the option in a custom ESP-IDF build.
* **The ESP32 uses MQTT 3.1.1:** the Arduino core ships esp-mqtt without `CONFIG_MQTT_PROTOCOL_5`. The
  simulator and the services use MQTT 5. The LWT, QoS and session semantics we rely on exist in both.
* **No flash encryption or secure boot in simulation:** keys are embedded in the firmware image. Production
  enables Secure Boot v2 + flash encryption so the image cannot be read out.
* **InfluxDB traffic is plain HTTP inside the private Docker network:** Node-RED and Grafana reach it with a
  bearer token, and its host port is bound to 127.0.0.1. Production: enable TLS on InfluxDB as well.
* **Node-RED HTTP API without TLS on localhost:** put it behind a TLS reverse proxy in deployment.

## Revocation-list lifetime
A CRL expires, and an expired CRL makes OpenSSL reject every client. The `setup` container re-signs it on each
`docker compose up` (validity 365 days), and `tools/smoke_test.sh` fails if it has less than 7 days left.

## Revocation demo
`bash tools/revoke.sh van-07` adds van-07 to the CRL and restarts the broker. The simulated van-07 then fails
its TLS handshake (`certificate revoked`) while every other van keeps working.
