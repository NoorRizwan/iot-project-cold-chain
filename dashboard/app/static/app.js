// Live fleet view: one WebSocket, snapshot on connect, incremental updates afterwards.
"use strict";
const grid = document.getElementById("grid");
const events = document.getElementById("events");
const tpl = document.getElementById("card-tpl");
const conn = document.getElementById("conn");
const cards = new Map();     // device -> element
const history = new Map();   // device -> [[ts, temp], ...]
const MAX_POINTS = 120;

const fmtTime = (ts) => new Date(ts || Date.now()).toLocaleTimeString();
const esc = (s) => String(s ?? "").replace(/[&<>"]/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;" }[c]));

function card(dev) {
  if (cards.has(dev)) return cards.get(dev);
  const el = tpl.content.firstElementChild.cloneNode(true);
  el.querySelector(".name").textContent = dev;
  cards.set(dev, el);
  const sorted = [...cards.keys()].sort();
  const next = cards.get(sorted[sorted.indexOf(dev) + 1]);
  grid.insertBefore(el, next || null);
  return el;
}

function spark(canvas, pts) {
  const ctx = canvas.getContext("2d");
  const w = canvas.width, h = canvas.height;
  ctx.clearRect(0, 0, w, h);
  const ys = pts.map((p) => p[1]).filter((v) => typeof v === "number");
  if (ys.length < 2) return;
  const lo = Math.min(0, ...ys), hi = Math.max(12, ...ys);
  const y = (v) => h - ((v - lo) / (hi - lo)) * (h - 4) - 2;
  ctx.fillStyle = "rgba(46,160,67,.10)";                       // WHO 2–8 °C safe band
  ctx.fillRect(0, y(8), w, y(2) - y(8));
  ctx.strokeStyle = "rgba(248,81,73,.5)"; ctx.setLineDash([3, 3]);
  ctx.beginPath(); ctx.moveTo(0, y(8)); ctx.lineTo(w, y(8)); ctx.stroke(); ctx.setLineDash([]);
  ctx.strokeStyle = "#79c0ff"; ctx.lineWidth = 1.6; ctx.beginPath();
  ys.forEach((v, i) => { const x = (i / (ys.length - 1)) * w; i ? ctx.lineTo(x, y(v)) : ctx.moveTo(x, y(v)); });
  ctx.stroke();
}

function render(v) {
  const el = card(v.device);
  const offline = v.online === false;
  const state = offline ? "OFFLINE" : (v.state || "NORMAL");
  el.className = `card ${offline ? "offline" : state}`;
  const st = el.querySelector(".state");
  st.className = `state ${state}`; st.textContent = state.replace("_", "-");
  const t = el.querySelector(".temp");
  t.querySelector(".t").textContent = typeof v.temp_c === "number" ? v.temp_c.toFixed(1) : "–";
  t.className = "temp" + (v.temp_c > 8 ? " hot" : v.temp_c < 2 ? " cold" : "");
  el.querySelector(".hum").textContent = v.hum_pct != null ? `${Number(v.hum_pct).toFixed(0)} %` : "–";
  el.querySelector(".door").textContent = v.door ? "OPEN" : "closed";
  el.querySelector(".comp").textContent = v.compressor ? "ON" : "off";
  const vib = el.querySelector(".vib");
  vib.textContent = v.anomaly ? `${v.anomaly} (${Number(v.anomaly_score ?? 0).toFixed(2)})` : "–";
  vib.className = "vib" + (v.anomaly && v.anomaly !== "normal" ? " anom" : "");
  el.querySelector(".buf").textContent = v.buf_depth ?? 0;
  el.querySelector(".fw").textContent = v.fw || v.fw_status || "–";
  el.querySelector(".reason").textContent = offline ? "connection lost (LWT) — device buffering locally"
    : (v.reason && v.reason !== "OK" ? `reason: ${v.reason}` : "");
  spark(el.querySelector("canvas"), history.get(v.device) || []);
}

function summary() {
  let on = 0, br = 0, pre = 0;
  for (const el of cards.values()) {
    if (!el.classList.contains("offline")) on++;
    if (el.classList.contains("BREACH")) br++;
    if (el.classList.contains("PRE_ALERT")) pre++;
  }
  document.getElementById("sum-online").textContent = `${on}/${cards.size} online`;
  document.getElementById("sum-breach").textContent = `${br} breach`;
  document.getElementById("sum-pre").textContent = `${pre} pre-alert`;
}

function addEvent(e, prepend = true) {
  const li = document.createElement("li");
  let cls, text;
  if (e.type === "alert") { cls = e.to; text = `<span class="tag ${esc(e.to)}">${esc(e.device)}</span>${esc(e.from)} → ${esc(e.to)} (${esc(e.reason)})`; }
  else if (e.type === "notification") { cls = e.kind; text = `<span class="tag ${esc(e.kind)}">T${esc(e.tier)}</span>${esc(e.message)}`; }
  else if (e.type === "ota") { cls = "ota"; text = `<span class="tag ota">${esc(e.device)}</span>OTA ${esc(e.phase)} ${esc(e.version || "")} ${esc(e.detail || "")}`; }
  else return;
  li.innerHTML = `<time>${fmtTime(e.ts)}</time>${text}`;
  li.className = cls || "";
  prepend ? events.prepend(li) : events.append(li);
  while (events.children.length > 200) events.lastChild.remove();
}

function connect() {
  const ws = new WebSocket(`${location.protocol === "https:" ? "wss" : "ws"}://${location.host}/ws`);
  let ping;
  ws.onopen = () => { conn.textContent = "● live"; conn.className = "conn live"; ping = setInterval(() => ws.send("ping"), 20000); };
  ws.onclose = () => { conn.textContent = "reconnecting…"; conn.className = "conn"; clearInterval(ping); setTimeout(connect, 2000); };
  ws.onmessage = (m) => {
    const msg = JSON.parse(m.data);
    if (msg.type === "snapshot") {
      for (const [dev, pts] of Object.entries(msg.history)) history.set(dev, pts);
      msg.vans.forEach(render);
      events.innerHTML = ""; msg.events.forEach((e) => addEvent(e, false));
    } else if (msg.type === "van") {
      if (msg.point) {
        const h = history.get(msg.van.device) || [];
        h.push(msg.point); if (h.length > MAX_POINTS) h.shift();
        history.set(msg.van.device, h);
      }
      render(msg.van);
    } else addEvent(msg);
    summary();
  };
}
connect();
