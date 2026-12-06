#!/usr/bin/env bash
# End-to-end smoke test of the running stack (used by CI and runnable locally):
#   bash tools/smoke_test.sh
# Checks: health of every service, telemetry ingestion from the simulated fleet,
# mTLS rejection, ACL anti-spoofing, operator API auth + audit trail, OTA server mTLS,
# Grafana datasource and the live dashboard API.
set -uo pipefail
cd "$(dirname "$0")/.."
# Git Bash on Windows rewrites /container/paths into C:/... paths: disable that
export MSYS_NO_PATHCONV=1
# python3 may be a Microsoft Store stub on Windows: pick a working interpreter
if python3 -c 1 >/dev/null 2>&1; then PY=python3; else PY=python; fi

PASS=0; FAIL=0
ok()   { echo "  PASS  $1"; PASS=$((PASS+1)); }
bad()  { echo "  FAIL  $1"; FAIL=$((FAIL+1)); }
check(){ if eval "$2"; then ok "$1"; else bad "$1"; fi; }

echo "== waiting for services to become healthy (max 300 s)"
for svc in mosquitto influxdb3 nodered grafana dashboard ota; do
  for _ in $(seq 1 60); do
    st=$(docker inspect -f '{{.State.Health.Status}}' "$(docker compose ps -q "$svc")" 2>/dev/null || echo none)
    [[ "$st" == "healthy" ]] && break
    sleep 5
  done
  check "$svc healthy" '[[ "$st" == "healthy" ]]'
done

echo "== waiting for fleet telemetry (max 120 s)"
TOKEN=$(cat secrets/influx_token.txt)
q() { docker compose exec -T influxdb3 influxdb3 query --database "$1" --token "$TOKEN" --format csv "$2" 2>/dev/null | tail -n +2; }
for _ in $(seq 1 24); do
  ROWS=$(q coldchain "SELECT count(*) FROM telemetry WHERE time > now() - interval '5 minutes'" | tr -d '\r')
  DEVS=$(q coldchain "SELECT count(DISTINCT device) FROM telemetry WHERE time > now() - interval '5 minutes'" | tr -d '\r')
  [[ "${ROWS:-0}" -ge 50 && "${DEVS:-0}" -ge 6 ]] && break
  sleep 5
done
check "telemetry ingested (rows=$ROWS)" '[[ "${ROWS:-0}" -ge 50 ]]'
check "fleet reporting (devices=$DEVS)" '[[ "${DEVS:-0}" -ge 6 ]]'
check "driver id pseudonymised (no raw DRV- ids stored)" \
  '[[ "$(q coldchain "SELECT count(*) FROM telemetry WHERE driver_pid LIKE '"'"'DRV-%'"'"'" | tr -d "\r")" == "0" ]]'

echo "== broker security"
# Test client in its own container: the broker container holds no other identities
MS="docker compose run --rm --no-deps -T mqtt-cli"
check "no private CA/signing key mounted in any running service" \
  '! docker compose exec -T mosquitto test -e /pki/ca.key && ! docker compose exec -T ota test -e /pki/ota-signing/ota_sign.key && ! docker compose exec -T nodered test -e /pki/ca.key'
check "client without certificate is rejected" \
  '! $MS mosquitto_pub -h mosquitto -p 8883 --cafile /pki/ca.crt -t x -m y -q 1 >/dev/null 2>&1'
check "van-03 cannot spoof van-04 (ACL)" \
  '$MS mosquitto_pub -V 5 -h mosquitto -p 8883 --cafile /pki/ca.crt --cert /pki/devices/van-03.crt --key /pki/devices/van-03.key -t coldchain/v1/van-04/telemetry -m spoof -q 1 2>&1 | grep -q "Not authorized"'
check "dashboard identity is read-only (cannot send commands)" \
  '$MS mosquitto_pub -V 5 -h mosquitto -p 8883 --cafile /pki/ca.crt --cert /pki/services/dashboard.crt --key /pki/services/dashboard.key -t coldchain/v1/van-03/cmd/reboot -m x -q 1 2>&1 | grep -q "Not authorized"'

echo "== operator API + audit"
KEY=$(cat secrets/ops_api_key.txt)
check "API rejects missing key (401)" \
  '[[ "$(curl -s -o /dev/null -w "%{http_code}" -X POST localhost:1880/api/cmd/van-03 -H "content-type: application/json" -d "{\"cmd\":\"ack\"}")" == "401" ]]'
check "API rejects unknown command (400)" \
  '[[ "$(curl -s -o /dev/null -w "%{http_code}" -X POST localhost:1880/api/cmd/van-03 -H "X-API-Key: $KEY" -H "content-type: application/json" -d "{\"cmd\":\"rm -rf\"}")" == "400" ]]'
check "API accepts authorised ack (202)" \
  '[[ "$(curl -s -o /dev/null -w "%{http_code}" -X POST localhost:1880/api/cmd/van-03 -H "X-API-Key: $KEY" -H "content-type: application/json" -d "{\"cmd\":\"ack\",\"actor\":\"ci\"}")" == "202" ]]'
sleep 3
check "command recorded in audit DB" '[[ "$(q audit "SELECT count(*) FROM audit WHERE actor = '"'"'ci'"'"'" | tr -d "\r")" -ge 1 ]]'

echo "== OTA server mTLS"
check "OTA server rejects clients without certificate" \
  '[[ "$(curl -sk -o /dev/null -w "%{http_code}" https://localhost:18443/firmware/x.bin)" == "400" ]]'
check "OTA server rejects non-device identity (403)" \
  '[[ "$(curl -s --cacert pki/out/ca.crt --cert pki/out/services/ops.crt --key pki/out/services/ops.key -o /dev/null -w "%{http_code}" https://localhost:18443/firmware/x.bin)" == "403" ]]'

echo "== Grafana + live dashboard"
GPW=$(cat secrets/grafana_admin_password.txt)
check "Grafana SQL datasource returns data" \
  'curl -s -u admin:$GPW -H "content-type: application/json" localhost:3000/api/ds/query -d "{\"queries\":[{\"refId\":\"A\",\"datasource\":{\"uid\":\"influx-coldchain\"},\"rawQuery\":true,\"rawSql\":\"SELECT count(*) AS n FROM telemetry\",\"format\":\"table\"}],\"from\":\"now-15m\",\"to\":\"now\"}" | grep -q "\"values\":\[\[[1-9]"'
check "live dashboard sees the fleet" \
  '[[ "$(curl -s localhost:8080/api/fleet | $PY -c "import sys,json;print(len(json.load(sys.stdin)[\"vans\"]))")" -ge 6 ]]'

echo
echo "RESULT: $PASS passed, $FAIL failed"
[[ $FAIL -eq 0 ]]
