"""Protocol benchmarks for the report (CLO-3 quantitative analysis).

Runs inside the `bench` container (NET_ADMIN capability) against the live mTLS broker:
  E1  end-to-end latency + delivery ratio for MQTT QoS 0/1/2 under 0/5/10/20 % packet loss
      (Linux tc-netem on the container's interface; skipped if the kernel lacks sch_netem)
  E4  delivery under intermittent cellular links: the publisher ("van") reaches the broker
      through a TCP proxy that adds 20 ms latency and abruptly kills the connection every
      ~5 s / 2 s / 1 s. TCP hides packet loss, but connection drops are where MQTT QoS and
      persistent sessions (clean_start=False + session expiry) actually matter.
      Outages are random, so every case is repeated BENCH_REPEATS times (default 5) and reported as
      mean and standard deviation. In each repeat all QoS levels use the same random seed.
  E2  mTLS handshake cost (ECDSA P-256, TLS 1.3) - connect + CONNACK time distribution
  E3  telemetry payload size (JSON) vs. an equivalent compact binary encoding (struct)
Outputs CSV + PNG plots + summary.json into /results (bench/results on the host).
"""
from __future__ import annotations

import json
import os
import ssl
import statistics
import struct
import subprocess
import threading
import time
from pathlib import Path

import paho.mqtt.client as mqtt

PKI = Path(os.getenv("PKI_DIR", "/pki"))
HOST = os.getenv("MQTT_HOST", "mosquitto")
OUT = Path(os.getenv("OUT_DIR", "/results"))
N_MSGS = int(os.getenv("BENCH_MSGS", "300"))
RATE_HZ = float(os.getenv("BENCH_RATE", "50"))
LOSSES = [int(x) for x in os.getenv("BENCH_LOSSES", "0,5,10,20").split(",")]
REPEATS = max(1, int(os.getenv("BENCH_REPEATS", "5")))
DELAY_MS = int(os.getenv("BENCH_DELAY_MS", "20"))   # emulated cellular RTT/2


def tls() -> ssl.SSLContext:
    ctx = ssl.create_default_context(cafile=str(PKI / "ca.crt"))
    ctx.load_cert_chain(str(PKI / "services/bench.crt"), str(PKI / "services/bench.key"))
    return ctx


def client(cid: str) -> mqtt.Client:
    c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=cid, protocol=mqtt.MQTTv5)
    c.tls_set_context(tls())
    c.max_inflight_messages_set(20)
    return c


def netem(loss: int) -> None:
    subprocess.run(["tc", "qdisc", "del", "dev", "eth0", "root"], stderr=subprocess.DEVNULL)
    args = ["tc", "qdisc", "add", "dev", "eth0", "root", "netem", "delay", f"{DELAY_MS}ms", "5ms"]
    if loss:
        args += ["loss", f"{loss}%"]
    subprocess.run(args, check=True)


def pct(v: list[float], p: float) -> float:
    if not v:
        return float("nan")
    s = sorted(v)
    return s[min(len(s) - 1, int(round(p / 100 * (len(s) - 1))))]


def run_latency(qos: int, loss: int) -> dict:
    topic = f"bench/latency/q{qos}/l{loss}/{time.time_ns()}"
    lat: dict[int, float] = {}
    done = threading.Event()
    sub, pub = client(f"bench-sub-{qos}-{loss}"), client(f"bench-pub-{qos}-{loss}")

    def on_msg(_c, _u, m):
        seq, t0 = struct.unpack("!Id", m.payload[:12])
        lat.setdefault(seq, (time.time() - t0) * 1000)
        if len(lat) >= N_MSGS:
            done.set()

    sub.on_message = on_msg
    sub.connect(HOST, 8883, keepalive=30)
    sub.subscribe(topic, qos=qos)
    sub.loop_start()
    pub.connect(HOST, 8883, keepalive=30)
    pub.loop_start()
    time.sleep(1.0)
    period = 1.0 / RATE_HZ
    t_start = time.time()
    for i in range(N_MSGS):
        payload = struct.pack("!Id", i, time.time()) + b"x" * 360   # ~ telemetry-sized
        pub.publish(topic, payload, qos=qos)
        time.sleep(max(0.0, t_start + (i + 1) * period - time.time()))
    done.wait(timeout=30)
    for c in (pub, sub):
        c.loop_stop()
        c.disconnect()
    v = list(lat.values())
    return {"qos": qos, "loss_pct": loss, "sent": N_MSGS, "received": len(v),
            "delivery_ratio": len(v) / N_MSGS, "p50_ms": pct(v, 50), "p95_ms": pct(v, 95),
            "p99_ms": pct(v, 99), "max_ms": max(v) if v else float("nan"),
            "mean_ms": statistics.fmean(v) if v else float("nan")}


# ---------------------------------------------------------------- E4: link interruptions
import asyncio  # noqa: E402
import random  # noqa: E402

PROXY_PORT = 18883


class FlakyLink:
    """Asyncio TCP proxy 127.0.0.1:18883 -> broker:8883 (TLS passes through untouched)."""

    def __init__(self, mean_up_s: float | None, delay_ms: int = 20, seed: int = 0):
        self.mean_up_s, self.delay = mean_up_s, delay_ms / 1000
        self.drops = 0
        self.rng = random.Random(seed)
        self.loop = asyncio.new_event_loop()
        self.ready = threading.Event()
        threading.Thread(target=self._run, daemon=True).start()
        self.ready.wait(5)

    def _run(self):
        asyncio.set_event_loop(self.loop)
        self.server = self.loop.run_until_complete(asyncio.start_server(self._handle, "127.0.0.1", PROXY_PORT))
        self.ready.set()
        self.loop.run_forever()

    async def _pump(self, r, w):
        try:
            while data := await r.read(4096):
                await asyncio.sleep(self.delay)
                w.write(data)
                await w.drain()
        except (ConnectionError, asyncio.CancelledError):
            pass

    async def _handle(self, cr, cw):
        br, bw = await asyncio.open_connection(HOST, 8883)
        tasks = [asyncio.create_task(self._pump(cr, bw)), asyncio.create_task(self._pump(br, cw))]
        if self.mean_up_s:
            await asyncio.wait(tasks, timeout=self.rng.expovariate(1 / self.mean_up_s))
        else:
            await asyncio.wait(tasks, return_when=asyncio.FIRST_COMPLETED)
        self.drops += 1 if self.mean_up_s else 0
        for t in tasks:
            t.cancel()
        await asyncio.gather(*tasks, return_exceptions=True)
        for w in (cw, bw):
            if w.transport:
                w.transport.abort()          # RST, no MQTT DISCONNECT -> like losing coverage

    def close(self):
        async def shutdown():
            self.server.close()
            pending = [t for t in asyncio.all_tasks() if t is not asyncio.current_task()]
            for t in pending:
                t.cancel()
            await asyncio.gather(*pending, return_exceptions=True)
        asyncio.run_coroutine_threadsafe(shutdown(), self.loop).result(10)
        self.loop.call_soon_threadsafe(self.loop.stop)


def run_interruptions(qos: int, mean_up_s: float | None, seed: int = 0) -> dict:
    from paho.mqtt.properties import Properties
    from paho.mqtt.packettypes import PacketTypes
    link = FlakyLink(mean_up_s, seed=seed)
    tag = "none" if mean_up_s is None else f"{mean_up_s:g}s"
    topic = f"bench/flaky/q{qos}/{tag}/{time.time_ns()}"
    lat: dict[int, float] = {}
    sub = client(f"bench-fsub-{qos}-{tag}")
    sub.on_message = lambda _c, _u, m: lat.setdefault(struct.unpack("!Id", m.payload[:12])[0],
                                                        (time.time() - struct.unpack("!Id", m.payload[:12])[1]) * 1000)
    sub.connect(HOST, 8883)
    sub.subscribe(topic, qos=qos)
    sub.loop_start()
    pub = client(f"bench-fpub-{qos}-{tag}")
    pub.reconnect_delay_set(min_delay=1, max_delay=2)
    props = Properties(PacketTypes.CONNECT)
    props.SessionExpiryInterval = 300               # persistent session survives the drop
    pub.connect("127.0.0.1", PROXY_PORT, keepalive=5, clean_start=False, properties=props)
    pub.loop_start()
    time.sleep(1.0)
    period = 1.0 / RATE_HZ
    t0 = time.time()
    for i in range(N_MSGS):
        pub.publish(topic, struct.pack("!Id", i, time.time()) + b"x" * 360, qos=qos)  # queued if offline
        time.sleep(max(0.0, t0 + (i + 1) * period - time.time()))
    drops_publishing = link.drops                   # resets while messages were being sent
    deadline = time.time() + float(os.getenv("BENCH_DRAIN_S", "60"))
    while len(lat) < N_MSGS and time.time() < deadline:
        time.sleep(0.2)
    for c in (pub, sub):
        c.loop_stop()
        c.disconnect()
    link.close()
    time.sleep(0.3)
    v = list(lat.values())
    return {"qos": qos, "mean_link_up_s": mean_up_s if mean_up_s else 0, "drops": link.drops,
            "drops_publishing": drops_publishing, "sent": N_MSGS,
            "received": len(v), "delivery_ratio": len(v) / N_MSGS, "p50_ms": pct(v, 50), "p95_ms": pct(v, 95),
            "p99_ms": pct(v, 99), "max_ms": max(v) if v else float("nan")}


def aggregate(runs: list[dict]) -> dict:
    """Mean and sample standard deviation over the repeats of one (QoS, link) case."""
    out = {"qos": runs[0]["qos"], "mean_link_up_s": runs[0]["mean_link_up_s"], "runs": len(runs)}
    for k in ("drops", "drops_publishing", "delivery_ratio", "p50_ms", "p95_ms", "p99_ms", "max_ms"):
        v = [r[k] for r in runs if r[k] == r[k]]      # skip NaN (nothing delivered)
        out[k] = statistics.fmean(v) if v else float("nan")
        out[k + "_sd"] = statistics.stdev(v) if len(v) > 1 else 0.0
    out["delivery_ratio_min"] = min(r["delivery_ratio"] for r in runs)
    out["delivery_ratio_max"] = max(r["delivery_ratio"] for r in runs)
    return out


def run_handshakes(n: int = 40) -> dict:
    times = []
    for i in range(n):
        c = client(f"bench-hs-{i}")
        connected = threading.Event()
        c.on_connect = lambda *_a, **_k: connected.set()
        t0 = time.perf_counter()
        c.connect(HOST, 8883, keepalive=10)
        c.loop_start()
        connected.wait(10)
        times.append((time.perf_counter() - t0) * 1000)
        c.loop_stop()
        c.disconnect()
    return {"n": n, "p50_ms": pct(times, 50), "p95_ms": pct(times, 95), "mean_ms": statistics.fmean(times),
            "min_ms": min(times), "max_ms": max(times), "emulated_delay_ms": 0}   # netem is removed before this test


def payload_sizes() -> dict:
    sample = {"v": 1, "device": "van-01", "seq": 1234, "ts": 1796570000123, "temp_c": 5.12, "hum_pct": 61.3,
              "door": False, "compressor": True, "state": "NORMAL", "reason": "OK", "vib_rms": 0.211,
              "anomaly": "normal", "anomaly_score": 0.031, "lat": 31.4697, "lon": 74.2728, "driver_id": "DRV-2301",
              "fw": "1.0.0", "buffered": False, "buf_depth": 0, "infer_us": 812}
    js = len(json.dumps(sample, separators=(",", ":")).encode())
    # equivalent fixed binary layout: ids/enums as small ints, floats as float32
    binary = struct.calcsize("!BBIqffBBBBfBfffIHi") + 3   # + 3 B device/driver/fw indices
    return {"json_bytes": js, "binary_bytes": binary, "json_overhead_x": round(js / binary, 2)}


def plot_interruptions(rows: list[dict]) -> None:
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    labels = ["stable"] + [f"drop ~{r:g}s" for r in sorted({x["mean_link_up_s"] for x in rows if x["mean_link_up_s"]}, reverse=True)]
    keys = [0] + sorted({x["mean_link_up_s"] for x in rows if x["mean_link_up_s"]}, reverse=True)
    fig, ax = plt.subplots(1, 2, figsize=(9, 3.4))
    w = 0.25
    for j, q in enumerate((0, 1, 2)):
        r = {x["mean_link_up_s"]: x for x in rows if x["qos"] == q}
        xs = [i + (j - 1) * w for i in range(len(keys))]
        ax[0].bar(xs, [100 * r[k]["delivery_ratio"] for k in keys], w, label=f"QoS {q}", capsize=2,
                  yerr=[[100 * (r[k]["delivery_ratio"] - r[k]["delivery_ratio_min"]) for k in keys],
                        [100 * (r[k]["delivery_ratio_max"] - r[k]["delivery_ratio"]) for k in keys]])
        ax[1].bar(xs, [r[k]["p95_ms"] for k in keys], w, label=f"QoS {q}")
    for a, yl in zip(ax, ("delivered (%)", "p95 latency (ms)")):
        a.set_xticks(range(len(keys)), labels)
        a.set_ylabel(yl)
        a.grid(axis="y", alpha=0.3)
    ax[0].set_ylim(0, 119)
    ax[0].legend(fontsize=8, ncol=3, loc="upper center")
    ax[1].legend(fontsize=8, ncol=3, loc="upper left")
    ax[1].set_ylim(20, 40000)
    ax[1].set_yscale("log")
    fig.suptitle(f"Intermittent link (abrupt TCP resets, 20 ms latency, persistent MQTT 5 session); "
                 f"mean of {rows[0]['runs']} runs, bars = min-max", fontsize=9)
    fig.tight_layout()
    fig.savefig(OUT / "qos_interruptions.png", dpi=200)


def plot(rows: list[dict], hs: dict) -> None:
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    fig, ax = plt.subplots(1, 2, figsize=(9, 3.4))
    for q, mk in zip((0, 1, 2), ("o", "s", "^")):
        r = [x for x in rows if x["qos"] == q]
        ax[0].plot([x["loss_pct"] for x in r], [x["p95_ms"] for x in r], marker=mk, label=f"QoS {q}")
        ax[1].plot([x["loss_pct"] for x in r], [100 * x["delivery_ratio"] for x in r], marker=mk, label=f"QoS {q}")
    ax[0].set(xlabel="packet loss (%)", ylabel="p95 end-to-end latency (ms)", title="Latency vs loss (mTLS, TCP)")
    ax[1].set(xlabel="packet loss (%)", ylabel="delivered (%)", title="Delivery ratio vs loss")
    ax[1].set_ylim(0, 105)
    for a in ax:
        a.grid(alpha=0.3)
        a.legend()
    fig.suptitle(f"{N_MSGS} msgs @ {RATE_HZ:.0f} Hz, netem delay {DELAY_MS}±5 ms; mTLS handshake p50 {hs['p50_ms']:.1f} ms",
                 fontsize=9)
    fig.tight_layout()
    fig.savefig(OUT / "qos_loss.png", dpi=200)


def netem_available() -> bool:
    try:
        netem(0)
        return True
    except subprocess.CalledProcessError:
        print("tc-netem not available in this kernel: skipping E1 (packet-loss sweep)", flush=True)
        return False


def write_csv(name: str, rows: list[dict]) -> None:
    with open(OUT / name, "w") as f:
        f.write(",".join(rows[0].keys()) + "\n")
        for r in rows:
            f.write(",".join(f"{v:.3f}" if isinstance(v, float) else str(v) for v in r.values()) + "\n")


def main() -> None:
    OUT.mkdir(parents=True, exist_ok=True)
    summary: dict = {"config": {"msgs": N_MSGS, "rate_hz": RATE_HZ, "delay_ms": DELAY_MS, "repeats": REPEATS}}
    has_netem = netem_available()
    rows = []
    if has_netem:
        for loss in LOSSES:
            netem(loss)
            for qos in (0, 1, 2):
                r = run_latency(qos, loss)
                print(f"E1 loss={loss:2d}%  QoS{qos}  delivered={r['delivery_ratio']*100:5.1f}%  "
                      f"p50={r['p50_ms']:7.1f}  p95={r['p95_ms']:7.1f}  p99={r['p99_ms']:7.1f} ms", flush=True)
                rows.append(r)
        subprocess.run(["tc", "qdisc", "del", "dev", "eth0", "root"], stderr=subprocess.DEVNULL)
        write_csv("qos_loss.csv", rows)
        summary["qos_loss"] = rows

    runs, irows = [], []
    for up in (None, 5.0, 2.0, 1.0):
        case: dict[int, list[dict]] = {0: [], 1: [], 2: []}
        for rep in range(REPEATS):
            for qos in (0, 1, 2):
                r = {"run": rep + 1, **run_interruptions(qos, up, seed=1000 * rep + int(10 * (up or 0)))}
                case[qos].append(r)
                runs.append(r)
        for qos, rs in case.items():
            a = aggregate(rs)
            irows.append(a)
            print(f"E4 link={'stable' if up is None else f'~{up:g}s up':9s} QoS{qos} runs={a['runs']} "
                  f"delivered={a['delivery_ratio']*100:5.1f}% (min {a['delivery_ratio_min']*100:.1f}, "
                  f"max {a['delivery_ratio_max']*100:.1f}, sd {a['delivery_ratio_sd']*100:.1f})  "
                  f"p50={a['p50_ms']:7.1f}  p95={a['p95_ms']:8.1f} ms", flush=True)
    write_csv("qos_interruptions_runs.csv", runs)
    write_csv("qos_interruptions.csv", irows)
    summary["qos_interruptions"] = irows
    plot_interruptions(irows)          # save now, so a later failure cannot lose these results

    hs = run_handshakes()
    print(f"E2 mTLS handshake (connect->CONNACK): p50={hs['p50_ms']:.1f} ms  p95={hs['p95_ms']:.1f} ms", flush=True)
    summary["mtls_handshake"] = hs
    summary["payload"] = payload_sizes()
    print(f"E3 payload: {summary['payload']}", flush=True)
    (OUT / "summary.json").write_text(json.dumps(summary, indent=2))
    if rows:
        plot(rows, hs)
    print("results written to", OUT)


if __name__ == "__main__":
    main()
