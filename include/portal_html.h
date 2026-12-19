#pragma once
#include <pgmspace.h>

// Self-contained Captive Portal & Local Device Console served directly by ESP32 (192.168.4.1)
const char PORTAL_HTML[] PROGMEM = R"rawliteral(<!DOCTYPE html>
<html lang="en">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <meta name="color-scheme" content="light dark">
  <title>ESP32-WROOM Local Setup &amp; Sensors</title>
  <style>
    :root {
      color-scheme: light dark;
      --bg: #f4f6f9;
      --card: #ffffff;
      --subtle: #eef2f6;
      --text: #131b26;
      --muted: #4a5568;
      --border: #cbd5e1;
      --brand: #0b57d0;
      --brand-fg: #ffffff;
      --ok-bg: #dcfce7;
      --ok-fg: #14532d;
      --warn-bg: #fef3c7;
      --warn-fg: #78350f;
      --err: #b91c1c;
      --sos-bg: #dc2626;
      --sos-fg: #ffffff;
    }
    @media (prefers-color-scheme: dark) {
      :root {
        --bg: #0e141b;
        --card: #161f2b;
        --subtle: #1e2938;
        --text: #edf2f7;
        --muted: #a0aec0;
        --border: #334155;
        --brand: #60a5fa;
        --brand-fg: #091322;
        --ok-bg: #052e16;
        --ok-fg: #bbf7d0;
        --warn-bg: #451a03;
        --warn-fg: #fde68a;
        --err: #fca5a5;
        --sos-bg: #ef4444;
        --sos-fg: #180404;
      }
    }
    * { box-sizing: border-box; }
    body {
      margin: 0;
      font-family: system-ui, -apple-system, "Segoe UI", Roboto, sans-serif;
      background: var(--bg);
      color: var(--text);
      line-height: 1.5;
    }
    .wrap { width: min(940px, 100% - 1.5rem); margin-inline: auto; }
    header {
      background: var(--card);
      border-bottom: 1px solid var(--border);
      padding: 1rem 0;
    }
    .header-row {
      display: flex; flex-wrap: wrap; justify-content: space-between; align-items: center; gap: 0.75rem;
    }
    h1 { margin: 0; font-size: 1.35rem; }
    h2 { margin: 0 0 0.65rem; font-size: 1.125rem; }
    .eyebrow { margin: 0 0 0.2rem; font-size: 0.8rem; color: var(--muted); font-weight: 600; }
    .badges { display: flex; flex-wrap: wrap; gap: 0.5rem; }
    .badge {
      padding: 0.3rem 0.7rem; border-radius: 999px; font-size: 0.85rem; font-weight: 600;
      border: 1px solid var(--border); background: var(--subtle);
    }
    .badge.ok { background: var(--ok-bg); color: var(--ok-fg); }
    .badge.warn { background: var(--warn-bg); color: var(--warn-fg); }
    main {
      display: grid; grid-template-columns: repeat(auto-fit, minmax(min(100%, 340px), 1fr));
      gap: 1rem; padding: 1.25rem 0 2rem;
    }
    .card {
      background: var(--card); border: 1px solid var(--border); border-radius: 0.75rem; padding: 1.1rem;
    }
    .wide { grid-column: 1 / -1; }
    .stats {
      display: grid; grid-template-columns: repeat(auto-fit, minmax(150px, 1fr));
      gap: 0.65rem; margin: 0;
    }
    .stat {
      background: var(--subtle); border: 1px solid var(--border); border-radius: 0.5rem; padding: 0.6rem 0.75rem;
    }
    .stat dt { font-size: 0.75rem; color: var(--muted); font-weight: 600; }
    .stat dd { margin: 0.15rem 0 0; font-weight: 700; word-break: break-word; }
    .field { display: flex; flex-direction: column; gap: 0.3rem; margin-bottom: 0.85rem; }
    label { font-weight: 600; font-size: 0.9rem; }
    input {
      font: inherit; font-size: 1rem; min-height: 46px; padding: 0.55rem 0.75rem;
      border-radius: 0.5rem; border: 1.5px solid var(--border); background: var(--card); color: var(--text);
    }
    .pw-row { display: flex; gap: 0.5rem; }
    .pw-row input { flex: 1; min-width: 0; }
    .btn-row { display: flex; flex-wrap: wrap; gap: 0.5rem; margin-top: 0.4rem; }
    button {
      font: inherit; font-weight: 600; min-height: 46px; padding: 0.55rem 0.95rem;
      border-radius: 0.5rem; border: 1.5px solid var(--border); cursor: pointer;
      background: var(--subtle); color: var(--text);
    }
    button.primary { background: var(--brand); border-color: var(--brand); color: var(--brand-fg); }
    button.sos { background: var(--sos-bg); border-color: var(--sos-bg); color: var(--sos-fg); }
    button:disabled { opacity: 0.6; cursor: not-allowed; }
    .net-list {
      list-style: none; margin: 0.65rem 0 0; padding: 0; display: flex; flex-direction: column; gap: 0.45rem;
      max-height: 260px; overflow-y: auto;
    }
    .net-btn {
      width: 100%; display: flex; justify-content: space-between; align-items: center; text-align: left;
      min-height: 46px; padding: 0.5rem 0.75rem;
    }
    .muted { color: var(--muted); font-size: 0.88rem; margin: 0.25rem 0 0; }
    .msg { margin-top: 0.65rem; font-weight: 600; font-size: 0.9rem; min-height: 1.3em; }
    .msg.err { color: var(--err); }
    footer {
      background: var(--card); border-top: 1px solid var(--border); padding: 1.1rem 0;
      font-size: 0.9rem; color: var(--muted);
    }
    .footer-row { display: flex; flex-wrap: wrap; justify-content: space-between; gap: 0.5rem 1rem; }
    .credits { color: var(--text); }
  </style>
</head>
<body>
  <header>
    <div class="wrap header-row">
      <div>
        <p class="eyebrow">ESP32-WROOM-32 &middot; Local Device Wi-Fi &amp; Sensor Portal</p>
        <h1>ESP32 Local Wi-Fi Setup</h1>
      </div>
      <div class="badges">
        <span id="wifi-badge" class="badge warn">Wi-Fi: Checking...</span>
        <span id="net-badge" class="badge warn">Internet: Checking...</span>
      </div>
    </div>
  </header>

  <main class="wrap">
    <section class="card wide" aria-labelledby="status-h">
      <div class="header-row" style="margin-bottom:0.75rem;">
        <h2 id="status-h" style="margin:0;">Local Status, Pulse, GPS &amp; SOS</h2>
        <div class="btn-row" style="margin:0;">
          <button id="sos-btn" type="button" class="sos">Trigger SOS</button>
          <button id="stop-sos-btn" type="button" hidden>Stop SOS (Playing)</button>
        </div>
      </div>
      <dl class="stats">
        <div class="stat"><dt>Connected Wi-Fi</dt><dd id="st-ssid">&mdash;</dd></div>
        <div class="stat"><dt>Station IP</dt><dd id="st-ip">&mdash;</dd></div>
        <div class="stat"><dt>Internet</dt><dd id="st-inet">&mdash;</dd></div>
        <div class="stat"><dt>GitHub Page Sync</dt><dd id="st-cloud">&mdash;</dd></div>
        <div class="stat"><dt>SOS Alarm</dt><dd id="st-sos">Idle</dd></div>
        <div class="stat"><dt>Buzzer Mode</dt><dd id="st-buzz">Active-High</dd></div>
        <div class="stat"><dt>Pulse Sensor</dt><dd id="st-bpm">&mdash;</dd></div>
        <div class="stat"><dt>GPS Coordinates</dt><dd id="st-gps">&mdash;</dd></div>
        <div class="stat"><dt>GPS Last Seen</dt><dd id="st-gps-seen">&mdash;</dd></div>
      </dl>
      <div class="btn-row" style="margin-top:0.9rem;">
        <button id="refresh-btn" type="button">Refresh</button>
        <button id="inet-btn" type="button">Test Internet</button>
        <button id="reconnect-btn" type="button" hidden>Reconnect Saved Wi-Fi</button>
        <button id="buzz-pol-btn" type="button">Flip Buzzer Polarity</button>
        <button id="ap-off-btn" type="button" hidden>Switch to STA-Only</button>
        <button id="forget-btn" type="button">Forget Saved Wi-Fi</button>
      </div>
    </section>

    <section class="card" aria-labelledby="scan-h">
      <div class="header-row">
        <h2 id="scan-h">1. Select Wi-Fi Network</h2>
        <button id="scan-btn" type="button" class="primary">Scan Wi-Fi</button>
      </div>
      <p class="muted">Tap any network below to fill in its SSID.</p>
      <ul id="net-list" class="net-list" aria-live="polite"></ul>
    </section>

    <section class="card" aria-labelledby="conn-h">
      <h2 id="conn-h">2. Enter Password &amp; Connect</h2>
      <form id="wifi-form">
        <div class="field">
          <label for="ssid">Wi-Fi Name (SSID)</label>
          <input id="ssid" name="ssid" type="text" required autocapitalize="none" autocorrect="off" spellcheck="false">
        </div>
        <div class="field">
          <label for="pass">Wi-Fi Password</label>
          <div class="pw-row">
            <input id="pass" name="password" type="password" autocomplete="off">
            <button id="toggle-pw" type="button" aria-pressed="false">Show</button>
          </div>
          <p class="muted">Leave password empty for open networks.</p>
        </div>
        <button id="save-btn" type="submit" class="primary">Connect &amp; Save Wi-Fi</button>
        <p id="form-msg" class="msg" role="status" aria-live="polite"></p>
      </form>
    </section>
  </main>

  <footer>
    <div class="wrap footer-row">
      <span>Women Safety Project &middot; ESP32-WROOM Local Portal</span>
      <span class="credits">Developed by <strong>Shruthi</strong>, <strong>Tejaswini</strong>, <strong>Manasa</strong>, and <strong>Varshini</strong></span>
    </div>
  </footer>

  <script>
    const $ = (id) => document.getElementById(id);
    let busyConnecting = false;
    let scanTimer = null;

    function renderStatus(d) {
      const w = d.wifi || {};
      const inet = d.internet || {};
      const p = d.pulse || {};
      const g = d.gps || {};

      const wb = $('wifi-badge');
      wb.className = 'badge ' + (w.staConnected ? 'ok' : 'warn');
      wb.textContent = w.staConnected ? `Wi-Fi: ${w.staSsid}` : (w.staConnecting ? 'Wi-Fi: Connecting...' : 'Wi-Fi: Setup Portal');

      const nb = $('net-badge');
      nb.className = 'badge ' + (inet.online ? 'ok' : 'warn');
      nb.textContent = inet.online ? `Internet: Online (${inet.latencyMs} ms)` : 'Internet: Offline';

      $('st-ssid').textContent = w.staConnected ? `${w.staSsid} (${w.rssi} dBm)` : (w.staConnecting ? 'Connecting...' : 'Not connected');
      $('st-ip').textContent = w.staConnected ? w.staIp : (w.apIp || '192.168.4.1');
      $('st-inet').textContent = inet.online ? `Online (${inet.latencyMs} ms)` : 'Offline';
      $('st-cloud').textContent = inet.cloudSynced ? `Synced (HTTP ${inet.cloudHttpCode})` : 'Not synced';

      const sosOn = Boolean(d.sosActive);
      $('st-sos').textContent = sosOn ? `PLAYING (${d.sosReason || 'SOS'})` : 'Idle (Safe)';
      $('sos-btn').hidden = sosOn;
      $('stop-sos-btn').hidden = !sosOn;

      $('st-buzz').textContent = d.buzzerActiveHigh === false ? 'Active-Low (LOW=ON)' : 'Active-High (HIGH=ON)';
      $('st-bpm').textContent = p.bpm > 0 ? `${p.bpm} BPM (Base ${p.baseline || 0})` : 'No finger / 0 BPM';
      $('st-gps').textContent = g.hasFix ? `${Number(g.lat).toFixed(6)}, ${Number(g.lng).toFixed(6)}` : 'No fix yet';
      $('st-gps-seen').textContent = g.hasFix ? (g.live ? 'Live now' : (g.lastFixIso || 'Saved fix')) : '—';
      $('ap-off-btn').hidden = !(w.staConnected && w.apActive);
      $('reconnect-btn').hidden = !(w.hasSavedWifi && !w.staConnected);
      if (w.savedSsid) {
        $('reconnect-btn').textContent = `Reconnect (${w.savedSsid})`;
      }

      if (busyConnecting && w.staConnected) {
        busyConnecting = false;
        $('save-btn').disabled = false;
        $('form-msg').className = 'msg';
        $('form-msg').textContent = `Connected! IP: ${w.staIp}`;
      }
    }

    async function loadStatus() {
      try {
        const res = await fetch('/api/status', { cache: 'no-store' });
        if (res.ok) renderStatus(await res.json());
      } catch {}
    }

    function renderNetworks(listData) {
      const list = $('net-list');
      list.replaceChildren();
      (listData || []).forEach((n) => {
        const li = document.createElement('li');
        const b = document.createElement('button');
        b.type = 'button';
        b.className = 'net-btn';
        const left = document.createElement('span');
        left.textContent = `${n.ssid} ${n.open ? '(Open)' : '(Secured)'}`;
        const right = document.createElement('span');
        right.textContent = `${n.rssi} dBm`;
        b.append(left, right);
        b.addEventListener('click', () => {
          $('ssid').value = n.ssid;
          $('pass').focus();
        });
        li.appendChild(b);
        list.appendChild(li);
      });
    }

    async function scanWifi(refresh = false) {
      const btn = $('scan-btn');
      btn.disabled = true;
      btn.textContent = 'Scanning...';
      try {
        const res = await fetch(refresh ? '/api/scan?refresh=1' : '/api/scan', { cache: 'no-store' });
        if (!res.ok) return;
        const data = await res.json();
        renderNetworks(data.networks || []);
        if (data.scanning) {
          clearTimeout(scanTimer);
          scanTimer = setTimeout(() => scanWifi(false), 900);
          return;
        }
      } catch {
      } finally {
        btn.disabled = false;
        btn.textContent = 'Scan Wi-Fi';
      }
    }

    $('toggle-pw').addEventListener('click', () => {
      const pw = $('pass');
      const show = pw.type === 'password';
      pw.type = show ? 'text' : 'password';
      $('toggle-pw').setAttribute('aria-pressed', String(show));
      $('toggle-pw').textContent = show ? 'Hide' : 'Show';
    });

    $('wifi-form').addEventListener('submit', async (e) => {
      e.preventDefault();
      const ssid = $('ssid').value.trim();
      const msg = $('form-msg');
      if (!ssid) {
        msg.className = 'msg err';
        msg.textContent = 'Please select or enter a Wi-Fi SSID.';
        return;
      }
      busyConnecting = true;
      $('save-btn').disabled = true;
      msg.className = 'msg';
      msg.textContent = `Connecting ESP32 to "${ssid}"...`;
      try {
        const res = await fetch('/api/wifi', {
          method: 'POST',
          headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify({ ssid, password: $('pass').value }),
        });
        const data = await res.json();
        renderStatus(data);
        setTimeout(() => {
          if (busyConnecting) {
            busyConnecting = false;
            $('save-btn').disabled = false;
            loadStatus();
          }
        }, 11000);
      } catch (err) {
        busyConnecting = false;
        $('save-btn').disabled = false;
        msg.className = 'msg err';
        msg.textContent = `Error: ${err.message}`;
      }
    });

    $('sos-btn').addEventListener('click', async () => {
      const res = await fetch('/api/sos', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ active: true, reason: 'Local Portal SOS' }),
      });
      if (res.ok) renderStatus(await res.json());
    });
    $('stop-sos-btn').addEventListener('click', async () => {
      const res = await fetch('/api/sos', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ active: false }),
      });
      if (res.ok) renderStatus(await res.json());
    });

    $('buzz-pol-btn').addEventListener('click', async () => {
      const res = await fetch('/api/buzzer/polarity', { method: 'POST' });
      if (res.ok) renderStatus(await res.json());
    });
    $('reconnect-btn').addEventListener('click', async () => {
      const res = await fetch('/api/wifi/reconnect', { method: 'POST' });
      if (res.ok) renderStatus(await res.json());
    });
    $('scan-btn').addEventListener('click', () => scanWifi(true));
    $('refresh-btn').addEventListener('click', loadStatus);
    $('inet-btn').addEventListener('click', async () => {
      const res = await fetch('/api/internet');
      if (res.ok) renderStatus(await res.json());
    });
    $('ap-off-btn').addEventListener('click', async () => {
      const res = await fetch('/api/ap/off', { method: 'POST' });
      if (res.ok) renderStatus(await res.json());
    });
    $('forget-btn').addEventListener('click', async () => {
      const res = await fetch('/api/wifi/forget', { method: 'POST' });
      if (res.ok) renderStatus(await res.json());
    });

    loadStatus();
    setTimeout(() => scanWifi(false), 350);
    setInterval(loadStatus, 2500);
  </script>
</body>
</html>
)rawliteral";
