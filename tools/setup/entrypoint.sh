#!/usr/bin/env bash
# Idempotent first-run setup. Mounted paths:
#   /work/pki      -> ./pki        (scripts + generated ./pki/out)
#   /work/secrets  -> ./secrets    (generated credentials, git-ignored)
set -euo pipefail
cd /work

PKI_OUT=/work/pki/out bash /work/pki/gen_pki.sh

S=/work/secrets
mkdir -p "$S"

rand() { openssl rand "$1" | base64 | tr '+/' '-_' | tr -d '=\n'; }

new_secret() { # new_secret <file> <value>
  if [[ ! -s "$S/$1" ]]; then printf '%s' "$2" > "$S/$1"; echo "[setup] created secrets/$1"; fi
}

# InfluxDB 3 Core offline admin token (loaded by `influxdb3 serve --admin-token-file`)
if [[ ! -s "$S/influx_token.txt" ]]; then
  TOKEN="apiv3_$(rand 48)"
  printf '%s' "$TOKEN" > "$S/influx_token.txt"
  printf '{"token":"%s","name":"_admin"}' "$TOKEN" > "$S/influx_admin_token.json"
  echo "[setup] created InfluxDB admin token"
fi

new_secret grafana_admin_password.txt "$(rand 12)"
new_secret nodered_admin_password.txt "$(rand 12)"
new_secret nodered_credential_secret.txt "$(rand 32)"
new_secret gdpr_pseudonym_key.txt "$(rand 32)"
new_secret ops_api_key.txt "$(rand 24)"

# Containers run as non-root users; secrets are local-dev files (see docs/threat-model.md)
chmod 644 "$S"/*

cat <<EOF

=====================================================================
 SP-01 Cold-Chain platform — credentials (also stored in ./secrets/)
---------------------------------------------------------------------
 Grafana    http://localhost:3000   user: admin  pass: $(cat "$S/grafana_admin_password.txt")
 Node-RED   http://localhost:1880   user: admin  pass: $(cat "$S/nodered_admin_password.txt")
 Live UI    http://localhost:8080
 Ops API key (X-API-Key for /api/cmd, /api/ack): $(cat "$S/ops_api_key.txt")
=====================================================================
EOF
