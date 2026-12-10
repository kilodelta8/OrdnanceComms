/**
 * @file        docs/app.js
 * @brief       Interactive PACE failover simulator and live BrevityCodec binary/CW wire inspector.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Implements client-side CRC-16-CCITT, "OC" v1 compact binary frame packing (<=180 bytes)
 * with OPSEC coordinate zeroing, and HF CW prosign formatting (<=120 chars) in pure vanilla JS.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

(function () {
  "use strict";

  let emconLevel = "NORMAL";

  function crc16Ccitt(bytes) {
    let crc = 0xffff;
    for (let i = 0; i < bytes.length; i++) {
      crc ^= (bytes[i] << 8) & 0xffff;
      for (let b = 0; b < 8; b++) {
        crc = (crc & 0x8000) ? (((crc << 1) ^ 0x1021) & 0xffff) : ((crc << 1) & 0xffff);
      }
    }
    return crc;
  }

  function sanitizeCw(str) {
    return String(str || "")
      .toUpperCase()
      .replace(/[^A-Z0-9 \-\/]/g, "")
      .replace(/\s+/g, " ")
      .trim();
  }

  function pushU16BE(arr, v) {
    arr.push((v >>> 8) & 0xff, v & 0xff);
  }

  function pushU32BE(arr, v) {
    arr.push((v >>> 24) & 0xff, (v >>> 16) & 0xff, (v >>> 8) & 0xff, v & 0xff);
  }

  function pushBoundedStr(arr, s, maxLen) {
    const clean = String(s || "").slice(0, maxLen);
    arr.push(clean.length & 0xff);
    for (let i = 0; i < clean.length; i++) {
      arr.push(clean.charCodeAt(i) & 0x7f);
    }
  }

  function encodeSitrepBinary(state) {
    const statusMap = { GREEN: 0, AMBER: 1, RED: 2, BLACK: 3 };
    const flags = state.opsec ? 0x01 : 0x02;
    const ts = Math.floor(Date.now() / 1000) >>> 0;
    const latE7 = state.opsec ? 0 : Math.round(39.1031 * 1e7);
    const lonE7 = state.opsec ? 0 : Math.round(-84.5120 * 1e7);

    const frame = [0x4f, 0x43, 0x01, 0x01, 0x00, flags];
    pushU32BE(frame, ts);
    pushU32BE(frame, latE7 >>> 0);
    pushU32BE(frame, lonE7 >>> 0);
    pushBoundedStr(frame, state.callsign, 16);
    pushBoundedStr(frame, state.opsec ? "REDACTED" : state.grid, 10);
    frame.push(statusMap[state.status] ?? 0);
    pushU16BE(frame, state.pers & 0xffff);
    frame.push(Math.min(100, Math.max(0, state.fuel)));
    frame.push(Math.min(100, Math.max(0, state.h2o)));
    frame.push(95);
    pushBoundedStr(frame, state.comms, 24);
    pushBoundedStr(frame, state.notes, 80);

    const crc = crc16Ccitt(frame);
    pushU16BE(frame, crc);
    return frame;
  }

  function encodeSitrepCw(state) {
    const cs = sanitizeCw(state.callsign) || "NOCALL";
    const grd = state.opsec ? "REDACT" : (sanitizeCw(state.grid) || "EM79PR");
    const pers = String(state.pers).padStart(2, "0");
    const notes = sanitizeCw(state.notes);
    let body = `DE ${cs} SITREP P1 GRD ${grd} PERS ${pers} STAT ${state.status} FUEL ${state.fuel} H2O ${state.h2o} COMMS ${sanitizeCw(state.comms)}`;
    if (notes) {
      body += ` MSG ${notes}`;
    }
    const suffix = " AR K";
    if (body.length + suffix.length > 120) {
      body = body.slice(0, 120 - suffix.length).trimEnd();
    }
    return body + suffix;
  }

  function updateSimulator() {
    const links = [
      { id: "IP_MANET", tag: "[P] IP_MANET", up: document.getElementById("tr-ip").checked },
      { id: "MESHTASTIC", tag: "[A] MESHTASTIC", up: document.getElementById("tr-mesh").checked },
      { id: "MESHCORE", tag: "[C] MESHCORE", up: document.getElementById("tr-mc").checked },
      { id: "HF_CW", tag: "[E] KiloCW (HF_CW)", up: document.getElementById("tr-cw").checked }
    ];

    const commsSummary = [
      links[0].up ? "P-OK" : "P-DN",
      links[1].up ? "A-OK" : "A-DN"
    ].join(" ");

    const state = {
      callsign: document.getElementById("in-cs").value,
      grid: document.getElementById("in-grid").value,
      status: document.getElementById("in-stat").value,
      pers: parseInt(document.getElementById("in-pers").value, 10) || 1,
      fuel: parseInt(document.getElementById("in-fuel").value, 10) || 0,
      h2o: parseInt(document.getElementById("in-h2o").value, 10) || 0,
      notes: document.getElementById("in-notes").value,
      opsec: document.getElementById("in-opsec").checked,
      comms: commsSummary
    };

    const decisionEl = document.getElementById("route-decision");
    if (emconLevel === "SILENT") {
      decisionEl.className = "decision-box blocked";
      decisionEl.textContent = "TX HARD-BLOCKED (BLOCKED_EMCON) — EMCON_SILENT LOCKOUT ACTIVE";
    } else {
      const selected = links.find((l) => l.up);
      if (!selected) {
        decisionEl.className = "decision-box blocked";
        decisionEl.textContent = "NO LINK AVAILABLE — QUEUED IN SQLITE OUTBOX FOR RETRY";
      } else if (selected.id === "HF_CW") {
        decisionEl.className = "decision-box warn";
        decisionEl.textContent = `EMERGENCY FAILOVER -> ${selected.tag} (${emconLevel}) — SENDING CW PROSIGN BURST`;
      } else {
        decisionEl.className = emconLevel === "LOW" ? "decision-box warn" : "decision-box ok";
        decisionEl.textContent = `ROUTING VIA ${selected.tag} (${emconLevel}) — BINARY FRAME + ACK READY`;
      }
    }

    const bin = encodeSitrepBinary(state);
    const hex = bin.map((b) => b.toString(16).toUpperCase().padStart(2, "0")).join(" ");
    document.getElementById("bin-meter").textContent = `${bin.length} / 180 B`;
    document.getElementById("bin-hex").textContent = hex;

    const cw = encodeSitrepCw(state);
    document.getElementById("cw-meter").textContent = `${cw.length} / 120 chars`;
    document.getElementById("cw-out").textContent = cw;
  }

  document.querySelectorAll(".pill-btn").forEach((btn) => {
    btn.addEventListener("click", () => {
      document.querySelectorAll(".pill-btn").forEach((b) => b.classList.remove("active"));
      btn.classList.add("active");
      emconLevel = btn.getAttribute("data-emcon");
      updateSimulator();
    });
  });

  ["tr-ip", "tr-mesh", "tr-mc", "tr-cw", "in-cs", "in-grid", "in-stat", "in-pers", "in-fuel", "in-h2o", "in-notes", "in-opsec"]
    .forEach((id) => {
      const el = document.getElementById(id);
      el.addEventListener("input", updateSimulator);
      el.addEventListener("change", updateSimulator);
    });

  updateSimulator();
})();
