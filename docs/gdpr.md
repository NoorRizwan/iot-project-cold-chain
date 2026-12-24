# GDPR / Privacy & Ethics

Pakistan's Personal Data Protection Bill follows GDPR principles. We design to GDPR as the stricter reference.

## Data inventory
| Data | Personal? | Purpose | Storage | Retention |
|---|---|---|---|---|
| Temperature, humidity, door, compressor, vibration | No | Cold-chain integrity (legal obligation: GDP/GMP traceability) | `coldchain.telemetry` | 30 days |
| Driver ID | **Yes** (identifies an employee) | Accountability for door events | Only as an HMAC-SHA256 pseudonym (`driver_pid`); raw ID never stored | 30 days |
| GPS position | **Yes** (location of an identifiable driver) | Route-level incident analysis | Rounded to 2 decimals (~1.1 km) | 30 days |
| Operator actions (ack, reboot …) | Yes (operator name) | Accountability (Art. 5(2)), regulator audits | `audit` DB | 365 days |
| Device certificates | No (machine identity) | Authentication | `pki/out` | until revoked |

## Principles → controls
| GDPR principle | Control |
|---|---|
| Lawfulness / purpose limitation (Art. 5(1)(a,b), 6(1)(c)) | Data is used only for cold-chain safety; no tracking dashboards for individual drivers |
| **Data minimisation** (Art. 5(1)(c)) | Node-RED keeps only allow-listed fields; GPS coarsened; driver ID pseudonymised at the edge gateway before storage |
| Storage limitation (Art. 5(1)(e)) | InfluxDB retention: 30 d telemetry, 365 d audit (`influx-init` service) |
| Integrity & confidentiality (Art. 5(1)(f), 32) | mTLS for every device and MQTT client, least-privilege ACL, signed firmware |
| Accountability (Art. 5(2)) | Separate audit DB with 365-day retention; Node-RED admin audit log; signed contribution matrix |
| **Privacy by design & default** (Art. 25) | Pseudonymisation happens *before* persistence; dashboards show no driver identities by default |
| Right to erasure (Art. 17) | **Crypto-shredding:** rotating `secrets/gdpr_pseudonym_key.txt` makes all past pseudonyms unlinkable; raw IDs are never stored |

## Pseudonymisation, not anonymisation
`driver_pid = HMAC-SHA256(secret_key, driver_id)[:16]`. The key lives only on the edge gateway. Whoever
holds the key can re-identify a driver for a legitimate investigation, so under GDPR (Recital 26) this is
pseudonymous personal data. We say so explicitly and protect the key like any other secret.

## Ethics reflection
* **Worker surveillance:** a cold-chain system could easily become a driver-tracking tool. We deliberately
  limit location precision and do not build per-driver performance views.
* **Alarm fatigue vs. safety:** the debounced TinyML flag and the PRE_ALERT stage reduce false alarms,
  but a sensor fault is always treated as a BREACH (fail-safe). Patient safety outranks convenience.
* **Automation and accountability:** the platform escalates to humans (QA manager, pharmacist) and never
  decides on its own to discard a vaccine batch. A qualified person makes that call.
* **Model limitations:** the TinyML model is trained on a physics-based synthetic dataset. It must be
  re-validated on real compressor data before deployment. We report this limitation in the paper.
