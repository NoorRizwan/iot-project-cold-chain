#!/usr/bin/env bash
# Generates the complete X.509 PKI for the cold-chain platform.
#   - Root CA (ECDSA P-256)
#   - Server certs: Mosquitto broker, OTA HTTPS server
#   - Client certs: van-01..van-10 (devices), nodered, dashboard, ops, bench
#   - Empty CRL (populated by revoke.sh)
#   - OTA firmware-signing key pair (separate from TLS, never leaves the CI/ops host)
#
# Idempotent: existing keys and certificates are kept unless --force is given; only the CRL is renewed.
# Usage: pki/gen_pki.sh [--force]
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
export PKI_OUT="${PKI_OUT:-$HERE/out}"
CNF="$HERE/openssl.cnf"
DEVICES="${DEVICES:-van-01 van-02 van-03 van-04 van-05 van-06 van-07 van-08 van-09 van-10}"
SERVICES="nodered dashboard ops bench"
CURVE="prime256v1"
export SAN="DNS:placeholder"   # overridden per server cert

if [[ "${1:-}" == "--force" ]]; then
  rm -rf "$PKI_OUT"
fi

if [[ -f "$PKI_OUT/ca.crt" ]]; then
  echo "[pki] existing PKI found in $PKI_OUT (use --force to regenerate)"
  # A CRL has an expiry date: once it passes, the broker and the OTA server reject EVERY client.
  # Re-sign it on each start; revoked certificates stay listed (they are recorded in ca/index.txt).
  # Written with cp, not mv, so files already bind-mounted into containers keep the same inode.
  openssl ca -config "$CNF" -gencrl -out "$PKI_OUT/crl.pem.new" 2>/dev/null
  cp "$PKI_OUT/crl.pem.new" "$PKI_OUT/crl.pem" && rm -f "$PKI_OUT/crl.pem.new"
  echo "[pki] CRL renewed: $(openssl crl -in "$PKI_OUT/crl.pem" -noout -nextupdate)"
  exit 0
fi

mkdir -p "$PKI_OUT"/{ca/newcerts,devices,services,servers,ota-signing}
touch "$PKI_OUT/ca/index.txt"
echo 1000 > "$PKI_OUT/ca/serial"
echo 1000 > "$PKI_OUT/ca/crlnumber"

echo "[pki] creating root CA"
openssl ecparam -name "$CURVE" -genkey -noout -out "$PKI_OUT/ca.key"
openssl req -config "$CNF" -new -x509 -sha256 -days 3650 \
  -key "$PKI_OUT/ca.key" -out "$PKI_OUT/ca.crt" \
  -subj "/O=ITU SE461T SP-01/CN=ColdChain Root CA" -extensions v3_ca

issue() { # issue <dir> <cn> <ext> [san]
  local dir="$1" cn="$2" ext="$3" san="${4:-DNS:$2}"
  local base="$PKI_OUT/$dir/$cn"
  openssl ecparam -name "$CURVE" -genkey -noout -out "$base.key.tmp"
  # PKCS#8 for broad compatibility (mbedTLS, Python ssl, nginx, Node.js)
  openssl pkcs8 -topk8 -nocrypt -in "$base.key.tmp" -out "$base.key"
  rm -f "$base.key.tmp"
  openssl req -config "$CNF" -new -sha256 -key "$base.key" -out "$base.csr" \
    -subj "/O=ITU SE461T SP-01/OU=$dir/CN=$cn"
  SAN="$san" openssl ca -config "$CNF" -batch -notext -extensions "$ext" \
    -in "$base.csr" -out "$base.crt" 2>/dev/null
  rm -f "$base.csr"
}

echo "[pki] issuing server certificates"
issue servers broker server_ext "DNS:mosquitto,DNS:broker,DNS:localhost,DNS:host.wokwi.internal,DNS:host.docker.internal,IP:127.0.0.1"
issue servers ota    server_ext "DNS:ota,DNS:localhost,DNS:host.wokwi.internal,DNS:host.docker.internal,IP:127.0.0.1"

echo "[pki] issuing device certificates: $DEVICES"
for d in $DEVICES; do issue devices "$d" client_ext; done

echo "[pki] issuing service certificates: $SERVICES"
for s in $SERVICES; do issue services "$s" client_ext; done

echo "[pki] generating initial CRL"
openssl ca -config "$CNF" -gencrl -out "$PKI_OUT/crl.pem" 2>/dev/null

echo "[pki] generating OTA firmware-signing key (ECDSA P-256)"
openssl ecparam -name "$CURVE" -genkey -noout -out "$PKI_OUT/ota-signing/ota_sign.key.tmp"
openssl pkcs8 -topk8 -nocrypt -in "$PKI_OUT/ota-signing/ota_sign.key.tmp" -out "$PKI_OUT/ota-signing/ota_sign.key"
rm -f "$PKI_OUT/ota-signing/ota_sign.key.tmp"
openssl ec -in "$PKI_OUT/ota-signing/ota_sign.key" -pubout -out "$PKI_OUT/ota-signing/ota_sign.pub" 2>/dev/null

# Containers run as non-root users (mosquitto uid 1883, grafana 472, node-red 1000).
# Keys must be readable by them on Linux hosts. This is a development-only trade-off,
# documented in docs/threat-model.md (production: per-service secrets / HSM / Vault).
chmod 644 "$PKI_OUT"/servers/*.key "$PKI_OUT"/services/*.key "$PKI_OUT"/devices/*.key
chmod 600 "$PKI_OUT/ca.key" "$PKI_OUT/ota-signing/ota_sign.key"

echo "[pki] verifying chain"
for c in "$PKI_OUT"/servers/*.crt "$PKI_OUT"/devices/*.crt "$PKI_OUT"/services/*.crt; do
  openssl verify -CAfile "$PKI_OUT/ca.crt" "$c" >/dev/null
done
echo "[pki] done -> $PKI_OUT"
