# M3 · Abdullah (BSSE23070) — Docker stack, Node-RED, InfluxDB 3, Grafana, live UI

## You own
`docker-compose.yml`, `nodered/`, `grafana/`, `dashboard/`, `tools/setup/`. CLO-1, CLO-4.

## Compose design
* **Startup ordering with health checks:** `setup` (PKI + secrets, runs once) → `mosquitto` + `influxdb3`
  (healthy) → `influx-init` (databases + retention) → `nodered`, `grafana`, `dashboard`, `ota` → `fleet-sim`.
  It uses `depends_on: condition: service_healthy / service_completed_successfully`, so `docker compose up`
  is truly one command.
* Every image version is pinned. Log rotation (`x-logging`). InfluxDB is published on 127.0.0.1 only.
* Secrets are files in `./secrets` mounted read-only. Grafana reads them through `__FILE` / `$__file{}`.

## Node-RED (3 tabs)
1. **Ingestion:** `mqtt in` (mTLS, MQTT 5, persistent session) → validation (the device ID in the payload must
   match the authenticated topic) → **GDPR** (HMAC driver pseudonym, GPS rounding) → line protocol with
   explicit integer columns → `join` (batch 200 rows or 1 s) → `POST /api/v3/write_lp` → status check.
2. **Escalation engine:** QoS 2 alerts and LWT status open/close incidents in context storage (persisted to
   disk). A 10 s tick escalates unacknowledged incidents tier 1 → 2 (60 s) → 3 (180 s). Fan-out goes to MQTT
   (live UI) and InfluxDB (`notifications`).
3. **Operator API:** `POST /api/cmd/:device`, `POST /api/ack/:device`, `GET /api/incidents`, `X-API-Key`
   (constant-time compare), command allow-list, `audit` DB; Grafana webhook with Bearer auth.

## InfluxDB 3 Core
Rust rewrite, Apache Arrow / Parquet storage, SQL queries through **Flight SQL** (Flux is not in v3).
Tables: `telemetry`, `alerts`, `device_status`, `notifications`, `ota_events` (db `coldchain`, 30 d) and
`audit` (db `audit`, 365 d). Authentication uses an offline-generated admin token (`--admin-token-file`).

## Grafana
Provisioned as code: two SQL datasources, a 15-panel dashboard (`partitionByValues` turns long SQL rows into
one series per van), 2 multi-dimensional alert rules (temperature > 8 °C for 1 min; device silent 2 min, one
alert instance per van), and a webhook contact point into Node-RED.

## Live UI (FastAPI)
The browser never talks MQTT. FastAPI holds a *read-only* mTLS identity, keeps the fleet state in memory,
and pushes a snapshot followed by incremental updates over `/ws`. The broker therefore needs no WebSocket
listener (that is where CVE-2026-110486 was).

## Likely viva questions
* *Why batch writes?* One HTTP request per 200 rows instead of one per message: less overhead, and InfluxDB
  writes whole Parquet chunks.
* *Device shadow / digital twin?* The retained `status` topic plus Node-RED's incident state and the
  dashboard's fleet model together form the twin. Desired state (commands) flows down `cmd/*`.
* *What happens when InfluxDB is down?* The HTTP write fails and the catch node logs it. MQTT QoS 1 with
  Node-RED's persistent session buffers on the broker while Node-RED restarts.

## Run your part
```bash
docker compose up -d --build && docker compose ps
bash tools/smoke_test.sh
cd dashboard && pip install -r requirements.txt pytest && pytest
```
