#!/usr/bin/env bash
# Revokes a device/service certificate, regenerates the CRL and restarts the broker
# so the revoked identity is rejected at the TLS handshake.
# Usage: pki/revoke.sh van-07
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
export PKI_OUT="${PKI_OUT:-$HERE/out}"
export SAN="DNS:unused"
CN="${1:?usage: revoke.sh <common-name>}"

CRT=""
for d in devices services servers; do
  [[ -f "$PKI_OUT/$d/$CN.crt" ]] && CRT="$PKI_OUT/$d/$CN.crt"
done
[[ -n "$CRT" ]] || { echo "no certificate for $CN"; exit 1; }

openssl ca -config "$HERE/openssl.cnf" -revoke "$CRT" -crl_reason keyCompromise 2>/dev/null || true
openssl ca -config "$HERE/openssl.cnf" -gencrl -out "$PKI_OUT/crl.pem" 2>/dev/null
echo "[pki] $CN revoked; CRL now lists:"
openssl crl -in "$PKI_OUT/crl.pem" -noout -text | grep -A1 "Serial Number" || true

if command -v docker >/dev/null && docker compose ps mosquitto >/dev/null 2>&1; then
  docker compose restart mosquitto >/dev/null && echo "[pki] broker restarted with new CRL"
fi
