#!/usr/bin/env python3
"""Build, sign and roll out an OTA firmware update to an ESP32 van.

  python tools/ota_release.py van-01 1.1.0            # build v1.1.0, sign, publish
  python tools/ota_release.py van-01 1.2.0 --faulty   # broken build -> watch automatic rollback
  python tools/ota_release.py van-01 1.1.0 --no-build --bin path/to/firmware.bin
  python tools/ota_release.py van-01 1.1.0 --tamper   # flip a byte after signing -> device rejects

Steps: (1) `pio run` with FW_VERSION, (2) SHA-256 + ECDSA-P256 signature with the offline
OTA signing key (pki/out/ota-signing), (3) copy image to ota/www (served by nginx over
HTTPS+mTLS), (4) publish the signed manifest to coldchain/v1/<dev>/cmd/ota with the `ops`
identity, (5) stream the device's ota/status replies until committed/rolled back.
"""
from __future__ import annotations

import argparse
import base64
import hashlib
import json
import os
import shutil
import ssl
import subprocess
import sys
import time
from pathlib import Path

import paho.mqtt.client as mqtt
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec

ROOT = Path(__file__).resolve().parent.parent
PKI = ROOT / "pki" / "out"
WWW = ROOT / "ota" / "www"


def build(device: str, version: str, faulty: bool) -> Path:
    env_name = f"{device}-faulty" if faulty else device
    if faulty and device != "van-01":
        sys.exit("the fault-injected build is defined for van-01 only (env van-01-faulty)")
    print(f"[ota] building {env_name} FW_VERSION={version} ...")
    env = {**os.environ, "FW_VERSION": version}
    subprocess.run([sys.executable, "-m", "platformio", "run", "-e", env_name], cwd=ROOT / "firmware", env=env, check=True)
    return ROOT / "firmware" / ".pio" / "build" / env_name / "firmware.bin"


def sign(image: bytes) -> tuple[str, str]:
    key = serialization.load_pem_private_key((PKI / "ota-signing" / "ota_sign.key").read_bytes(), password=None)
    assert isinstance(key, ec.EllipticCurvePrivateKey)
    sig = key.sign(image, ec.ECDSA(hashes.SHA256()))          # DER-encoded (r,s), verified by mbedTLS
    pub = serialization.load_pem_public_key((PKI / "ota-signing" / "ota_sign.pub").read_bytes())
    pub.verify(sig, image, ec.ECDSA(hashes.SHA256()))          # self-check before rollout
    return hashlib.sha256(image).hexdigest(), base64.b64encode(sig).decode()


def mqtt_client() -> mqtt.Client:
    c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"ops-ota-{int(time.time())}", protocol=mqtt.MQTTv5)
    ctx = ssl.create_default_context(cafile=str(PKI / "ca.crt"))
    ctx.load_cert_chain(str(PKI / "services/ops.crt"), str(PKI / "services/ops.key"))
    c.tls_set_context(ctx)
    return c


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("device")
    ap.add_argument("version")
    ap.add_argument("--faulty", action="store_true", help="publish the fault-injected build (rollback demo)")
    ap.add_argument("--tamper", action="store_true", help="corrupt the image after signing (signature demo)")
    ap.add_argument("--no-build", action="store_true")
    ap.add_argument("--bin", type=Path)
    ap.add_argument("--broker", default=os.getenv("MQTT_HOST", "localhost"))
    ap.add_argument("--ota-port", type=int, default=int(os.getenv("OTA_PORT", "18443")),
                    help="host port of the OTA server (docker-compose maps 18443 -> nginx 8443)")
    ap.add_argument("--ota-host", default=os.getenv("OTA_HOST", "host.wokwi.internal"),
                    help="hostname the DEVICE uses to reach the OTA server")
    ap.add_argument("--wait", type=int, default=240, help="seconds to follow ota/status")
    a = ap.parse_args()

    binary = a.bin if a.no_build else build(a.device, a.version, a.faulty)
    if not binary or not binary.exists():
        sys.exit(f"firmware image not found: {binary}")
    image = binary.read_bytes()
    sha, sig = sign(image)
    if a.tamper:
        image = bytearray(image)
        image[len(image) // 2] ^= 0xFF
        image = bytes(image)
        print("[ota] TAMPER: flipped one byte after signing (device must reject)")

    WWW.mkdir(parents=True, exist_ok=True)
    name = f"{a.device}-{a.version}{'-faulty' if a.faulty else ''}.bin"
    (WWW / name).write_bytes(image)
    manifest = {"version": a.version, "url": f"https://{a.ota_host}:{a.ota_port}/firmware/{name}", "sha256": sha, "sig": sig,
                "size": len(image), "created": int(time.time())}
    (WWW / f"{name}.json").write_text(json.dumps(manifest, indent=2))
    print(f"[ota] image {name}: {len(image)} B  sha256={sha[:16]}...  signature {len(base64.b64decode(sig))} B")

    c = mqtt_client()
    done = {"flag": False}

    def on_msg(_c, _u, m):
        s = json.loads(m.payload)
        print(f"[device] {s.get('phase'):12s} v{s.get('version')} running={s.get('running')} slot={s.get('slot')} {s.get('detail')}")
        if s.get("phase") in ("committed", "rolled_back", "rejected", "failed"):
            done["flag"] = True

    c.on_message = on_msg
    c.connect(a.broker, 8883)
    c.subscribe(f"coldchain/v1/{a.device}/ota/status", qos=1)
    c.loop_start()
    time.sleep(0.5)
    c.publish(f"coldchain/v1/{a.device}/cmd/ota", json.dumps(manifest), qos=1).wait_for_publish(5)
    print(f"[ota] manifest published to coldchain/v1/{a.device}/cmd/ota; following status for {a.wait}s ...")
    t0 = time.time()
    while time.time() - t0 < a.wait and not done["flag"]:
        time.sleep(0.5)
    c.loop_stop()
    c.disconnect()


if __name__ == "__main__":
    main()
