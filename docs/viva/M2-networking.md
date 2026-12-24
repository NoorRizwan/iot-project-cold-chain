# M2 · Tehreem (BSSE23086) — MQTT, QoS, LWT, offline buffering, fleet simulator, benchmarks

## You own
`fleet/`, the MQTT contract (topics, QoS, LWT, sessions), `firmware/src/net.cpp` (jointly with M1), `bench/`. CLO-1, CLO-3.

## Topic design
```
coldchain/v1/<device>/telemetry    QoS 1   every 2 s
coldchain/v1/<device>/alert        QoS 2   on every FSM transition
coldchain/v1/<device>/status       QoS 1   retained; birth {"online":true}, LWT {"online":false,"reason":"lwt"}
coldchain/v1/<device>/ota/status   QoS 1
coldchain/v1/<device>/cmd/<name>   QoS 1   ack | reboot | repair | ota   (device subscribes to cmd/#)
coldchain/ops/notifications        QoS 1   escalation events for the live UI
```
A version prefix (`v1`) allows schema evolution. Putting the device ID in the topic lets the broker ACL
(`pattern write coldchain/v1/%u/...`) enforce identity per topic.

## QoS choice (backed by our measurements: `bench/results`)
| | Stable link | Link drops every ~1 s |
|---|---|---|
| QoS 0 | 100 %, p50 31 ms | **62–82 % delivered** (drops at 5 s/2 s/1 s link up-time: 64 / 82 / 62 %) |
| QoS 1 | 100 %, p50 50 ms | **100 % in every scenario** (p95 rises to 1–4 s while queued; dups de-duplicated by `seq`) |
| QoS 2 | 100 %, p50 153 ms | 75–86 %: the paho client resends more in-flight QoS 2 messages than the broker's MQTT 5 *Receive Maximum* (20) on reconnect; Mosquitto drops the excess and logs "exceeded its receive-maximum quota" |

So telemetry uses QoS 1 (cheap and reliable), and QoS 2 is used only for low-rate, critical alerts where
exactly-once matters and bursts never come near the receive maximum. TCP hides packet loss (it retransmits).
MQTT QoS only matters when the **connection** drops, which is why experiment E4 injects connection resets.

## LWT and presence
Retained birth message on connect; the LWT is registered in CONNECT. On an abrupt drop (no DISCONNECT) the
broker publishes the LWT after 1.5 × keepalive (ESP32 keepalive 15 s → ~22 s). The simulator uses MQTT 5
reason code 0x04 *"Disconnect with Will Message"* to trigger the same behaviour on demand. Node-RED opens a
`DEVICE_OFFLINE` incident and closes it on the next birth message.

## Store-and-forward
`RingBuffer<OutMsg,48>` on the ESP32 (static memory, drop-oldest, FIFO replay of max 10 messages per 50 ms so
the control loop stays responsive). Replayed messages carry `"buffered":true` and their **original**
timestamp, so InfluxDB stores them at the correct time, and the live UI ignores stale replays.

## Likely viva questions
* *QoS 0 delivered more at ~2 s link up-time (82 %) than at ~5 s (64 %). Why isn't it monotonic?* Each
  setting was run once with random (exponential) up-times, so the number of in-flight messages lost per cut
  varies run to run; QoS 0 loss depends on how many messages happen to be in flight when the link drops, not
  only on how often it drops. The robust conclusion is the comparison: QoS 0 always loses some, QoS 1 never
  did. With more time we would repeat each setting and report mean ± standard deviation.
* *Are the two Wokwi vans one simulation?* No, each ESP32 runs in its own Wokwi instance with its own
  identity; they only meet at the broker, exactly like real vans.
* *Why not CoAP?* Pub/sub fan-out to several consumers (Node-RED, dashboard), retained state, LWT and
  broker-side ACLs. CoAP over DTLS would suit very constrained, sleepy nodes; our vans have continuous power.
* *Clean session?* Node-RED uses a persistent session (`cleansession=false`, expiry 3600 s) so it doesn't miss
  QoS 1/2 messages during restarts.
* *Why is JSON 313 B vs 56 B binary?* Readability and Node-RED/Grafana compatibility. At 0.5 msg/s per van
  that is 0.15 kB/s, which is negligible on LTE. CBOR would be the choice for LoRaWAN.

## Run your part
```bash
cd fleet && pip install paho-mqtt==2.2.0 pytest && pytest
python -m coldchain_sim --pki ../pki/out --vans van-09 -v          # extra van from your laptop
docker compose --profile bench run --rm bench                       # benchmarks -> bench/results/
```
