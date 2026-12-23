"""Live fleet UI: MQTT (mTLS, read-only identity) -> in-memory fleet model -> WebSocket -> browser.

Why a separate service instead of MQTT-over-WebSockets on the broker?
  * the broker exposes no WebSocket listener at all (smaller attack surface; see CVE-2026-110486)
  * browsers never hold device/broker credentials
  * one fan-out point lets many browsers watch without extra broker connections
"""
from __future__ import annotations

import asyncio
import contextlib
import json
import logging
import os
import ssl
import time
from collections import deque
from pathlib import Path

import aiomqtt
from fastapi import FastAPI, WebSocket, WebSocketDisconnect
from fastapi.responses import FileResponse, JSONResponse
from fastapi.staticfiles import StaticFiles

log = logging.getLogger("dashboard")
logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(name)s: %(message)s")

PKI = Path(os.getenv("PKI_DIR", "/pki"))
MQTT_HOST = os.getenv("MQTT_HOST", "mosquitto")
MQTT_PORT = int(os.getenv("MQTT_PORT", "8883"))
STATIC = Path(__file__).parent / "static"
HISTORY = 120  # points kept per van for sparklines


class Fleet:
    """Latest state per van + short history; the single source the WebSocket pushes from."""

    def __init__(self) -> None:
        self.vans: dict[str, dict] = {}
        self.history: dict[str, deque] = {}
        self.events: deque = deque(maxlen=200)

    def apply(self, topic: str, payload: dict) -> dict | None:
        parts = topic.split("/")
        if parts[:2] == ["coldchain", "ops"]:
            ev = {"type": "notification", **payload}
            self.events.appendleft(ev)
            return ev
        if len(parts) < 4:
            return None
        dev, ch = parts[2], "/".join(parts[3:])
        van = self.vans.setdefault(dev, {"device": dev, "online": None})
        if ch == "telemetry":
            # Don't let replayed (buffered) points overwrite fresher live state
            if payload.get("buffered") and van.get("ts", 0) > payload.get("ts", 0):
                return None
            van.update({k: payload.get(k) for k in (
                "ts", "temp_c", "hum_pct", "door", "compressor", "state", "reason",
                "anomaly", "anomaly_score", "vib_rms", "fw", "buf_depth")})
            van["online"] = True
            self.history.setdefault(dev, deque(maxlen=HISTORY)).append([payload.get("ts"), payload.get("temp_c")])
            return {"type": "van", "van": van, "point": [payload.get("ts"), payload.get("temp_c")]}
        if ch == "status":
            van["online"] = bool(payload.get("online"))
            van["fw_status"] = payload.get("fw")
            return {"type": "van", "van": van}
        if ch == "alert":
            ev = {"type": "alert", **payload}
            self.events.appendleft(ev)
            return ev
        if ch == "ota/status":
            ev = {"type": "ota", "device": dev, **payload}
            self.events.appendleft(ev)
            return ev
        return None

    def snapshot(self) -> dict:
        return {"type": "snapshot", "vans": list(self.vans.values()),
                "history": {k: list(v) for k, v in self.history.items()},
                "events": list(self.events)[:50], "server_ts": int(time.time() * 1000)}


fleet = Fleet()
clients: set[WebSocket] = set()


async def broadcast(msg: dict) -> None:
    data = json.dumps(msg)
    dead = []
    for ws in list(clients):
        try:
            await ws.send_text(data)
        except Exception:  # noqa: BLE001 - client went away mid-send
            dead.append(ws)
    for ws in dead:
        clients.discard(ws)


def tls_context() -> ssl.SSLContext:
    ctx = ssl.create_default_context(ssl.Purpose.SERVER_AUTH, cafile=str(PKI / "ca.crt"))
    ctx.load_cert_chain(str(PKI / "services/dashboard.crt"), str(PKI / "services/dashboard.key"))
    ctx.minimum_version = ssl.TLSVersion.TLSv1_2
    return ctx


async def mqtt_worker() -> None:
    backoff = 1
    while True:
        try:
            async with aiomqtt.Client(MQTT_HOST, MQTT_PORT, identifier="dashboard",
                                      tls_context=tls_context(), protocol=aiomqtt.ProtocolVersion.V5,
                                      keepalive=30) as client:
                log.info("connected to %s:%s", MQTT_HOST, MQTT_PORT)
                backoff = 1
                for t in ("coldchain/v1/+/telemetry", "coldchain/v1/+/alert", "coldchain/v1/+/status",
                          "coldchain/v1/+/ota/status", "coldchain/ops/#"):
                    await client.subscribe(t, qos=1)
                async for m in client.messages:
                    try:
                        payload = json.loads(m.payload)
                    except (json.JSONDecodeError, TypeError):
                        continue
                    if not isinstance(payload, dict):
                        continue
                    out = fleet.apply(str(m.topic), payload)
                    if out:
                        await broadcast(out)
        except aiomqtt.MqttError as e:
            log.warning("MQTT error: %s (retry in %ss)", e, backoff)
            await asyncio.sleep(backoff)
            backoff = min(backoff * 2, 30)


@contextlib.asynccontextmanager
async def lifespan(_: FastAPI):
    task = asyncio.create_task(mqtt_worker())
    yield
    task.cancel()


app = FastAPI(title="SP-01 Live Fleet", lifespan=lifespan)
app.mount("/static", StaticFiles(directory=STATIC), name="static")


@app.get("/")
async def index() -> FileResponse:
    return FileResponse(STATIC / "index.html")


@app.get("/api/fleet")
async def api_fleet() -> JSONResponse:
    return JSONResponse(fleet.snapshot())


@app.get("/healthz")
async def healthz() -> dict:
    return {"ok": True, "vans": len(fleet.vans), "ws_clients": len(clients)}


@app.websocket("/ws")
async def ws_endpoint(ws: WebSocket) -> None:
    await ws.accept()
    clients.add(ws)
    try:
        await ws.send_text(json.dumps(fleet.snapshot()))
        while True:
            await ws.receive_text()  # keep-alive pings from the browser
    except WebSocketDisconnect:
        pass
    finally:
        clients.discard(ws)
