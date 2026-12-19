const TELEMETRY_URL = 'https://ntfy.sh/women_safty_manasa_esp32_live';
const COMMAND_URL = 'https://ntfy.sh/women_safty_manasa_esp32_cmd';
const STALE_TIMEOUT_MS = 35000;

const state = {
  lastHeartbeatMs: 0,
  lastPayload: null,
  eventSource: null,
  pendingSosOverride: null, // null | true | false while waiting for ESP32 confirmation
};

const els = {
  onlineBadge: document.getElementById('online-badge'),
  onlineIcon: document.getElementById('online-icon'),
  onlineLabel: document.getElementById('online-label'),
  sosStateBadge: document.getElementById('sos-state-badge'),
  sosStateIcon: document.getElementById('sos-state-icon'),
  sosStateLabel: document.getElementById('sos-state-label'),

  statusDescription: document.getElementById('status-description'),
  sosTriggerBtn: document.getElementById('sos-trigger-btn'),
  sosStopBtn: document.getElementById('sos-stop-btn'),
  refreshBtn: document.getElementById('refresh-status-btn'),
  sosFeedback: document.getElementById('sos-feedback'),
  announcer: document.getElementById('live-announcer'),

  metaState: document.getElementById('meta-state'),
  metaSos: document.getElementById('meta-sos'),
  metaSsid: document.getElementById('meta-ssid'),
  metaRssi: document.getElementById('meta-rssi'),
  metaLatency: document.getElementById('meta-latency'),
  metaLastSeen: document.getElementById('meta-last-seen'),

  pulseBadge: document.getElementById('pulse-badge'),
  pulseStatusText: document.getElementById('pulse-status-text'),
  pulseBpmValue: document.getElementById('pulse-bpm-value'),
  pulseBaseline: document.getElementById('pulse-baseline'),
  pulseFinger: document.getElementById('pulse-finger'),

  gpsBadge: document.getElementById('gps-badge'),
  gpsFixText: document.getElementById('gps-fix-text'),
  gpsLat: document.getElementById('gps-lat'),
  gpsLng: document.getElementById('gps-lng'),
  gpsSats: document.getElementById('gps-sats'),
  gpsLastSeen: document.getElementById('gps-last-seen'),
  gpsMapLink: document.getElementById('gps-map-link'),
};

function formatAgo(timestampMs) {
  if (!timestampMs) return 'Never';
  const diffSec = Math.max(0, Math.floor((Date.now() - timestampMs) / 1000));
  if (diffSec < 3) return 'Just now';
  if (diffSec < 60) return `${diffSec}s ago`;
  const mins = Math.floor(diffSec / 60);
  if (mins < 60) return `${mins}m ${diffSec % 60}s ago`;
  const hrs = Math.floor(mins / 60);
  return `${hrs}h ${mins % 60}m ago`;
}

function formatGpsLastSeen(gps) {
  if (!gps || !gps.hasFix) return '\u2014';
  if (gps.live) return 'Live now';

  const epoch = Number(gps.lastFixEpoch || 0);
  if (epoch >= 1700000000) {
    const dt = new Date(epoch * 1000);
    return `Last seen ${dt.toLocaleString()} (${formatAgo(epoch * 1000)})`;
  }
  return gps.lastFixIso ? `Last seen (${gps.lastFixIso})` : 'Saved last fix';
}

function announce(text) {
  els.announcer.textContent = '';
  requestAnimationFrame(() => {
    els.announcer.textContent = text;
  });
}

function setBadge(badgeEl, iconChar, textEl, text, variant) {
  badgeEl.className = `badge ${variant}`;
  badgeEl.querySelector('.badge-icon').textContent = iconChar;
  textEl.textContent = text;
}

function renderSosControls(isOnline, payload) {
  const confirmedActive = Boolean(payload && payload.sosActive);
  const sosActive = state.pendingSosOverride !== null ? state.pendingSosOverride : confirmedActive;

  els.sosTriggerBtn.disabled = !isOnline;
  els.sosStopBtn.disabled = !isOnline;
  els.sosTriggerBtn.hidden = sosActive;
  els.sosStopBtn.hidden = !sosActive;

  if (sosActive) {
    setBadge(els.sosStateBadge, '\u25B6', els.sosStateLabel, 'SOS: Playing (Beep-Beep)', 'badge-offline');
    els.metaSos.textContent = 'Playing (Beep-Beep)';
    els.sosFeedback.hidden = false;
    const reason = payload && payload.sosReason ? ` (${payload.sosReason})` : '';
    els.sosFeedback.textContent = `SOS Alarm Playing${reason} — Buzzer is beeping continuously. Press "Stop SOS" to silence.`;
  } else {
    setBadge(els.sosStateBadge, '\u25A0', els.sosStateLabel, 'SOS: Idle', 'badge-neutral');
    els.metaSos.textContent = 'Idle';
    els.sosFeedback.hidden = true;
    els.sosFeedback.textContent = '';
  }
}

function renderPulse(isOnline, payload) {
  const pulse = payload && payload.pulse ? payload.pulse : null;
  if (!isOnline || !pulse) {
    setBadge(els.pulseBadge, '\u2665', els.pulseStatusText, 'Offline', 'badge-neutral');
    els.pulseBpmValue.textContent = '--';
    els.pulseBaseline.textContent = '\u2014';
    els.pulseFinger.textContent = '\u2014';
    return;
  }

  const bpm = Number(pulse.bpm || 0);
  const baseline = Number(pulse.baseline || 0);

  if (bpm <= 0) {
    setBadge(els.pulseBadge, '\u2665', els.pulseStatusText, 'Place Finger', 'badge-warn');
    els.pulseBpmValue.textContent = '0';
    els.pulseBaseline.textContent = baseline > 0 ? `${baseline} BPM` : '\u2014';
    els.pulseFinger.textContent = 'No finger detected';
    return;
  }

  els.pulseBpmValue.textContent = String(bpm);
  els.pulseBaseline.textContent = baseline > 0 ? `${baseline} BPM` : 'Calibrating...';
  els.pulseFinger.textContent = 'Finger detected';

  if (pulse.abnormal) {
    setBadge(els.pulseBadge, '!', els.pulseStatusText, 'Abnormal Pulse', 'badge-offline');
  } else {
    setBadge(els.pulseBadge, '\u2665', els.pulseStatusText, 'Normal', 'badge-online');
  }
}

function renderGps(payload) {
  const gps = payload && payload.gps ? payload.gps : null;
  if (!gps || !gps.hasFix) {
    setBadge(els.gpsBadge, '\u25CE', els.gpsFixText, 'No Fix Yet', 'badge-warn');
    els.gpsLat.textContent = '\u2014';
    els.gpsLng.textContent = '\u2014';
    els.gpsSats.textContent = '0';
    els.gpsLastSeen.textContent = 'Waiting for satellites';
    els.gpsMapLink.hidden = true;
    return;
  }

  const lat = Number(gps.lat).toFixed(6);
  const lng = Number(gps.lng).toFixed(6);

  if (gps.live) {
    setBadge(els.gpsBadge, '\u25CF', els.gpsFixText, 'Live GPS Fix', 'badge-online');
  } else {
    setBadge(els.gpsBadge, '\u25CE', els.gpsFixText, 'Saved Last Fix', 'badge-warn');
  }

  els.gpsLat.textContent = lat;
  els.gpsLng.textContent = lng;
  els.gpsSats.textContent = String(gps.satellites ?? 0);
  els.gpsLastSeen.textContent = formatGpsLastSeen(gps);
  els.gpsMapLink.href = `https://maps.google.com/?q=${lat},${lng}`;
  els.gpsMapLink.hidden = false;
}

function renderAll() {
  const isFresh =
    state.lastPayload &&
    state.lastPayload.online === true &&
    state.lastHeartbeatMs > 0 &&
    Date.now() - state.lastHeartbeatMs <= STALE_TIMEOUT_MS;

  const wasOnline = els.onlineBadge.classList.contains('badge-online');

  if (isFresh) {
    els.onlineBadge.className = 'badge badge-online';
    els.onlineIcon.textContent = '\u25CF';
    els.onlineLabel.textContent = 'Online';
    els.statusDescription.textContent =
      'ESP32-WROOM is connected to Wi-Fi with active Internet access.';
    els.metaState.textContent = 'Online';
    els.metaSsid.textContent = state.lastPayload.ssid || '\u2014';
    els.metaRssi.textContent =
      typeof state.lastPayload.rssi === 'number' ? `${state.lastPayload.rssi} dBm` : '\u2014';
    els.metaLatency.textContent =
      typeof state.lastPayload.latencyMs === 'number' ? `${state.lastPayload.latencyMs} ms` : '\u2014';
    els.metaLastSeen.textContent = formatAgo(state.lastHeartbeatMs);
    if (!wasOnline) announce('ESP32 is now Online.');
  } else {
    els.onlineBadge.className = 'badge badge-offline';
    els.onlineIcon.textContent = '\u25CB';
    els.onlineLabel.textContent = 'Offline';
    els.statusDescription.textContent =
      'ESP32-WROOM is offline or does not currently have Wi-Fi / Internet access.';
    els.metaState.textContent = 'Offline';
    els.metaSsid.textContent = '\u2014';
    els.metaRssi.textContent = '\u2014';
    els.metaLatency.textContent = '\u2014';
    els.metaLastSeen.textContent = state.lastHeartbeatMs ? formatAgo(state.lastHeartbeatMs) : 'No active heartbeat';
    if (wasOnline) announce('ESP32 is now Offline.');
  }

  renderSosControls(isFresh, state.lastPayload);
  renderPulse(isFresh, state.lastPayload);
  renderGps(state.lastPayload);
}

function handleCloudEnvelope(envelope) {
  if (!envelope || envelope.event !== 'message' || !envelope.message) return;
  try {
    const payload = JSON.parse(envelope.message);
    if (!payload || typeof payload !== 'object') return;
    const msgTimeMs = typeof envelope.time === 'number' ? envelope.time * 1000 : Date.now();
    if (msgTimeMs >= state.lastHeartbeatMs) {
      state.lastHeartbeatMs = msgTimeMs;
      state.lastPayload = payload;
      if (state.pendingSosOverride !== null && Boolean(payload.sosActive) === state.pendingSosOverride) {
        state.pendingSosOverride = null;
      }
      renderAll();
    }
  } catch {
    // Ignore non-JSON messages
  }
}

async function pollRecentHeartbeats() {
  try {
    const res = await fetch(`${TELEMETRY_URL}/json?poll=1&since=60s`, { cache: 'no-store' });
    if (!res.ok) return;
    const text = await res.text();
    text
      .trim()
      .split('\n')
      .filter(Boolean)
      .forEach((line) => {
        try {
          handleCloudEnvelope(JSON.parse(line));
        } catch {
          // Ignore malformed frame
        }
      });
  } catch {
    // Network error in viewer browser
  } finally {
    renderAll();
  }
}

async function sendSosCommand(active) {
  state.pendingSosOverride = active;
  renderAll();
  els.sosFeedback.hidden = false;
  els.sosFeedback.textContent = active
    ? 'Sending SOS start command to ESP32...'
    : 'Sending SOS stop command to ESP32...';
  announce(els.sosFeedback.textContent);

  try {
    const body = active
      ? JSON.stringify({ cmd: 'sos_start', reason: 'GitHub Page SOS button' })
      : JSON.stringify({ cmd: 'sos_stop' });

    const res = await fetch(COMMAND_URL, {
      method: 'POST',
      headers: { 'Content-Type': 'text/plain' },
      body,
    });
    if (!res.ok) {
      throw new Error(`HTTP ${res.status}`);
    }
    setTimeout(() => {
      if (state.pendingSosOverride === active) {
        state.pendingSosOverride = null;
        renderAll();
      }
    }, 8000);
  } catch (err) {
    state.pendingSosOverride = null;
    renderAll();
    els.sosFeedback.hidden = false;
    els.sosFeedback.textContent = `Could not deliver SOS command (${err.message}). Check internet and retry.`;
  }
}

function startLiveStream() {
  if (state.eventSource) {
    state.eventSource.close();
  }
  const es = new EventSource(`${TELEMETRY_URL}/sse`);
  state.eventSource = es;

  es.addEventListener('message', (event) => {
    try {
      handleCloudEnvelope(JSON.parse(event.data));
    } catch {
      // Ignore malformed SSE frame
    }
  });
}

function init() {
  els.sosTriggerBtn.addEventListener('click', () => sendSosCommand(true));
  els.sosStopBtn.addEventListener('click', () => sendSosCommand(false));
  els.refreshBtn.addEventListener('click', async () => {
    els.refreshBtn.disabled = true;
    await pollRecentHeartbeats();
    els.refreshBtn.disabled = false;
  });

  renderAll();
  pollRecentHeartbeats();
  startLiveStream();
  setInterval(renderAll, 1000);
}

init();
