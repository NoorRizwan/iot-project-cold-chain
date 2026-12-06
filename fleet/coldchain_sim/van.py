"""One simulated refrigerated van: thermal model + safety FSM + MQTT v5 over mTLS.

Implements the same device contract as the ESP32 firmware:
  publish  coldchain/v1/<id>/telemetry   QoS 1   every interval
  publish  coldchain/v1/<id>/alert       QoS 2   on every FSM transition (exactly-once)
  publish  coldchain/v1/<id>/status      QoS 1   retained; LWT = {"online": false}
  subscribe coldchain/v1/<id>/cmd/#      QoS 1   (ack, setpoint, reboot)
While disconnected, telemetry and alerts go to a bounded ring buffer and are replayed
in order (with original timestamps, flagged "buffered": true) after reconnect.
"""
from __future__ import annotations

import json
import logging
import random
import ssl
import threading
import time
from dataclasses import dataclass
from pathlib import Path

import paho.mqtt.client as mqtt
from paho.mqtt.packettypes import PacketTypes
from paho.mqtt.properties import Properties
from paho.mqtt.reasoncodes import ReasonCode

from . import __version__
from .fsm import ColdChainFSM, Inputs, State, Transition
from .physics import ThermalModel
from .ringbuffer import RingBuffer

log = logging.getLogger("van")

TOPIC = "coldchain/v1/{dev}/{ch}"
# Rough GT-Road / Ring-Road loop around Lahore used for fake GPS tracks
ROUTE = [(31.5204, 74.3587), (31.5497, 74.3436), (31.5820, 74.3294), (31.5546, 74.2730),
         (31.4697, 74.2728), (31.4504, 74.3570), (31.4815, 74.4030), (31.5204, 74.3587)]


def now_ms() -> int:
    return int(time.time() * 1000)


@dataclass
class TlsFiles:
    ca: Path
    cert: Path
    key: Path


class SimulatedVan:
    def __init__(self, device_id: str, broker: str, port: int, tls: TlsFiles,
                 interval_s: float = 2.0, chaos: bool = True, buffer_capacity: int = 500) -> None:
        self.id = device_id
        self.broker, self.port, self.tls = broker, port, tls
        self.interval_s = interval_s
        self.chaos = chaos
        self.fsm = ColdChainFSM()
        self.thermal = ThermalModel(temp_c=random.uniform(4.0, 6.0))
        self.buffer: RingBuffer[tuple[str, int, bytes]] = RingBuffer(buffer_capacity)
        self.seq = 0
        self.door_open = False
        self.anomaly = False
        self.anomaly_score = 0.02
        self.offline_until = 0.0
        self.driver_id = f"DRV-{random.randint(1000, 9999)}"   # personal data -> pseudonymised by Node-RED
        self._route_pos = random.uniform(0, len(ROUTE) - 1)
        self._connected = threading.Event()
        self._stop = threading.Event()
        self._client = self._make_client()

    # ---- MQTT -----------------------------------------------------------------
    def _make_client(self) -> mqtt.Client:
        c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=self.id, protocol=mqtt.MQTTv5)
        ctx = ssl.create_default_context(ssl.Purpose.SERVER_AUTH, cafile=str(self.tls.ca))
        ctx.load_cert_chain(str(self.tls.cert), str(self.tls.key))
        ctx.minimum_version = ssl.TLSVersion.TLSv1_2
        c.tls_set_context(ctx)
        will = json.dumps({"online": False, "reason": "lwt", "device": self.id}).encode()
        c.will_set(self._t("status"), will, qos=1, retain=True)
        c.on_connect = self._on_connect
        c.on_disconnect = self._on_disconnect
        c.on_message = self._on_message
        c.reconnect_delay_set(min_delay=1, max_delay=16)   # exponential back-off
        return c

    def _t(self, ch: str) -> str:
        return TOPIC.format(dev=self.id, ch=ch)

    def _on_connect(self, client, userdata, flags, rc, props=None):
        if rc.is_failure:
            log.warning("%s connect refused: %s", self.id, rc)
            return
        log.info("%s connected (session_present=%s)", self.id, flags.session_present)
        client.subscribe(self._t("cmd/#"), qos=1)
        status = {"online": True, "fw": f"sim-{__version__}", "ts": now_ms(), "device": self.id, "kind": "simulated"}
        client.publish(self._t("status"), json.dumps(status), qos=1, retain=True)
        self._connected.set()
        threading.Thread(target=self._flush_buffer, daemon=True).start()

    def _on_disconnect(self, client, userdata, flags, rc, props=None):
        self._connected.clear()
        log.info("%s disconnected: %s", self.id, rc)

    def _on_message(self, client, userdata, msg):
        cmd = msg.topic.rsplit("/", 1)[-1]
        try:
            body = json.loads(msg.payload or b"{}")
        except json.JSONDecodeError:
            log.warning("%s bad command payload", self.id)
            return
        log.info("%s command %s %s", self.id, cmd, body)
        if cmd == "ack":
            self.fsm.ack()
        elif cmd == "repair":            # demo helper: field technician fixed the compressor
            self.thermal.compressor_failed = False
            self.anomaly = False
            self.anomaly_score = 0.02

    def _publish(self, ch: str, payload: dict, qos: int) -> None:
        data = json.dumps(payload, separators=(",", ":")).encode()
        if self._connected.is_set() and time.time() >= self.offline_until:
            info = self._client.publish(self._t(ch), data, qos=qos)
            if info.rc == mqtt.MQTT_ERR_SUCCESS:
                return
        payload["buffered"] = True
        self.buffer.push((ch, qos, json.dumps(payload, separators=(",", ":")).encode()))

    def _flush_buffer(self) -> None:
        n = 0
        while len(self.buffer) and self._connected.is_set() and time.time() >= self.offline_until:
            ch, qos, data = self.buffer.pop()
            self._client.publish(self._t(ch), data, qos=qos)
            n += 1
            time.sleep(0.02)  # pace replay so the broker/inflight window is not flooded
        if n:
            log.info("%s replayed %d buffered messages (dropped=%d)", self.id, n, self.buffer.dropped)

    # ---- chaos / scenarios ------------------------------------------------------
    def _chaos(self) -> None:
        if not self.chaos:
            return
        r = random.random()
        if not self.door_open and r < 0.004:
            self.door_open = True
            threading.Timer(random.uniform(5, 40), self._close_door).start()
        elif r < 0.0045 and not self.thermal.compressor_failed:
            self.thermal.compressor_failed = True
            self.anomaly, self.anomaly_score = True, random.uniform(0.85, 0.99)
            threading.Timer(random.uniform(60, 120), self._repair).start()
        elif r < 0.0055 and time.time() >= self.offline_until:
            self.go_offline(random.uniform(15, 40))

    def _close_door(self) -> None:
        self.door_open = False

    def _repair(self) -> None:
        self.thermal.compressor_failed = False
        self.anomaly, self.anomaly_score = False, 0.02

    def go_offline(self, seconds: float) -> None:
        """Simulated cellular blackout: abrupt drop -> broker publishes our LWT."""
        log.info("%s WAN blackout for %.0fs", self.id, seconds)
        self.offline_until = time.time() + seconds
        if self._connected.is_set():
            # MQTT 5 reason 0x04 "Disconnect with Will Message" makes the broker emit the LWT
            self._client.disconnect(reasoncode=ReasonCode(PacketTypes.DISCONNECT, identifier=4))
        threading.Timer(seconds, self._reconnect).start()

    def _reconnect(self) -> None:
        # disconnect() ends paho's network-loop thread, so restart it around the reconnect
        for attempt in range(1, 6):
            try:
                self._client.loop_stop()
                self._client.reconnect()
                self._client.loop_start()
                return
            except OSError as e:
                log.warning("%s reconnect attempt %d failed: %s", self.id, attempt, e)
                time.sleep(2 * attempt)

    # ---- main loop -------------------------------------------------------------
    def _gps(self) -> tuple[float, float]:
        self._route_pos = (self._route_pos + 0.01) % (len(ROUTE) - 1)
        i = int(self._route_pos)
        f = self._route_pos - i
        (a_lat, a_lon), (b_lat, b_lon) = ROUTE[i], ROUTE[i + 1]
        return round(a_lat + (b_lat - a_lat) * f, 5), round(a_lon + (b_lon - a_lon) * f, 5)

    def tick(self, dt_s: float) -> None:
        self._chaos()
        self.thermal.step(dt_s, self.fsm.compressor, self.door_open)
        now = now_ms()
        inp = Inputs(self.thermal.temp_c, self.thermal.humidity_pct, self.door_open, self.anomaly)
        tr: Transition | None = self.fsm.step(inp, now)
        self.seq += 1
        lat, lon = self._gps()
        if tr:
            self._publish("alert", {
                "v": 1, "device": self.id, "seq": self.seq, "ts": now,
                "from": tr.from_state.value, "to": tr.to_state.value, "reason": tr.reason,
                "temp_c": round(self.thermal.temp_c, 2)}, qos=2)
        self._publish("telemetry", {
            "v": 1, "device": self.id, "seq": self.seq, "ts": now,
            "temp_c": round(self.thermal.temp_c, 2), "hum_pct": round(self.thermal.humidity_pct, 1),
            "door": self.door_open, "compressor": self.fsm.compressor,
            "state": self.fsm.state.value, "reason": self.fsm.reason,
            "vib_rms": round(random.uniform(0.18, 0.25) * (3.5 if self.anomaly else 1.0), 3),
            "anomaly": "bearing_wear" if self.anomaly else "normal",
            "anomaly_score": round(self.anomaly_score, 3),
            "lat": lat, "lon": lon, "driver_id": self.driver_id,
            "fw": f"sim-{__version__}", "buffered": False, "buf_depth": len(self.buffer)}, qos=1)

    def run(self) -> None:
        self._client.connect_async(self.broker, self.port, keepalive=30)
        self._client.loop_start()
        last = time.monotonic()
        while not self._stop.is_set():
            time.sleep(self.interval_s)
            t = time.monotonic()
            self.tick(t - last)
            last = t
        if self._connected.is_set():
            bye = json.dumps({"online": False, "reason": "shutdown", "device": self.id, "ts": now_ms()})
            self._client.publish(self._t("status"), bye, qos=1, retain=True).wait_for_publish(timeout=3)
        self._client.disconnect()
        self._client.loop_stop()

    def stop(self) -> None:
        self._stop.set()

    @property
    def state(self) -> State:
        return self.fsm.state
