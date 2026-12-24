"""CLI:  python -m coldchain_sim --broker localhost --pki ../pki/out --vans van-03..van-10"""
from __future__ import annotations

import argparse
import logging
import os
import signal
import threading
from pathlib import Path

from .van import SimulatedVan, TlsFiles


def expand(spec: str) -> list[str]:
    """'van-03..van-10' -> ['van-03', ..., 'van-10'];  'van-03,van-05' -> list."""
    out: list[str] = []
    for part in spec.split(","):
        if ".." in part:
            a, b = part.split("..")
            prefix = a.rstrip("0123456789")
            width = len(a) - len(prefix)
            for n in range(int(a[len(prefix):]), int(b[len(prefix):]) + 1):
                out.append(f"{prefix}{n:0{width}d}")
        elif part:
            out.append(part)
    return out


def main() -> None:
    p = argparse.ArgumentParser(description="Simulated cold-chain van fleet")
    p.add_argument("--broker", default=os.getenv("MQTT_HOST", "localhost"))
    p.add_argument("--port", type=int, default=int(os.getenv("MQTT_PORT", "8883")))
    p.add_argument("--pki", type=Path, default=Path(os.getenv("PKI_DIR", "../pki/out")))
    p.add_argument("--vans", default=os.getenv("VANS", "van-03..van-10"))
    p.add_argument("--interval", type=float, default=float(os.getenv("INTERVAL_S", "2")))
    p.add_argument("--no-chaos", action="store_true", default=os.getenv("CHAOS", "1") == "0")
    p.add_argument("-v", "--verbose", action="store_true")
    a = p.parse_args()

    logging.basicConfig(level=logging.DEBUG if a.verbose else logging.INFO,
                        format="%(asctime)s %(levelname)s %(name)s: %(message)s")
    vans = [SimulatedVan(v, a.broker, a.port,
                         TlsFiles(a.pki / "ca.crt", a.pki / "devices" / f"{v}.crt", a.pki / "devices" / f"{v}.key"),
                         interval_s=a.interval, chaos=not a.no_chaos)
            for v in expand(a.vans)]
    threads = [threading.Thread(target=v.run, name=v.id, daemon=True) for v in vans]
    for t in threads:
        t.start()
    stop = threading.Event()
    signal.signal(signal.SIGTERM, lambda *_: stop.set())
    signal.signal(signal.SIGINT, lambda *_: stop.set())
    stop.wait()
    for v in vans:
        v.stop()
    for t in threads:
        t.join(timeout=5)


if __name__ == "__main__":
    main()
