#!/usr/bin/env bash
# Revoke a device/service certificate (cross-platform: OpenSSL runs inside the setup container).
#   bash tools/revoke.sh van-07
set -euo pipefail
cd "$(dirname "$0")/.."
export MSYS_NO_PATHCONV=1   # Git Bash on Windows
CN="${1:?usage: tools/revoke.sh <common-name>}"
docker compose run --rm --no-deps --entrypoint bash setup /work/pki/revoke.sh "$CN"
docker compose restart mosquitto ota >/dev/null
echo "[revoke] broker and OTA server reloaded the CRL: $CN can no longer complete a TLS handshake"
