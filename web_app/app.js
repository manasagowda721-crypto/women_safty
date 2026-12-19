const CLOUD_CHANNEL_BASE = 'https://ntfy.sh/women_safty_manasa_esp32_live';
const STALE_TIMEOUT_MS = 40000;

const state = {
  lastHeartbeatMs: 0,
  lastPayload: null,
  eventSource: null,
};

const els = {
  onlineBadge: document.getElementById('online-badge'),
  onlineIcon: document.getElementById('online-icon'),
  onlineLabel: document.getElementById('online-label'),
  statusDescription: document.getElementById('status-description'),
  refreshBtn: document.getElementById('refresh-status-btn'),
  announcer: document.getElementById('live-announcer'),

  metaState: document.getElementById('meta-state'),
  metaSsid: document.getElementById('meta-ssid'),
  metaRssi: document.getElementById('meta-rssi'),
  metaLatency: document.getElementById('meta-latency'),
  metaUptime: document.getElementById('meta-uptime'),
  metaLastSeen: document.getElementById('meta-last-seen'),
};

function formatUptime(ms) {
  if (typeof ms !== 'number' || Number.isNaN(ms)) return '\u2014';
  const totalSec = Math.floor(ms / 1000);
  const mins = Math.floor(totalSec / 60);
  const secs = totalSec % 60;
  return mins > 0 ? `${mins}m ${secs}s` : `${secs}s`;
}

function formatAgo(timestampMs) {
  if (!timestampMs) return 'Never';
  const diffSec = Math.max(0, Math.floor((Date.now() - timestampMs) / 1000));
  if (diffSec < 3) return 'Just now';
  if (diffSec < 60) return `${diffSec}s ago`;
  return `${Math.floor(diffSec / 60)}m ${diffSec % 60}s ago`;
}

function announce(text) {
  els.announcer.textContent = '';
  requestAnimationFrame(() => {
    els.announcer.textContent = text;
  });
}

function renderStatus() {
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
    els.metaUptime.textContent = formatUptime(state.lastPayload.uptimeMs);
    els.metaLastSeen.textContent = formatAgo(state.lastHeartbeatMs);

    if (!wasOnline) {
      announce('ESP32 is now Online.');
    }
    return;
  }

  els.onlineBadge.className = 'badge badge-offline';
  els.onlineIcon.textContent = '\u25CB';
  els.onlineLabel.textContent = 'Offline';
  els.statusDescription.textContent =
    'ESP32-WROOM is offline or does not currently have Wi-Fi / Internet access.';
  els.metaState.textContent = 'Offline';
  els.metaSsid.textContent = '\u2014';
  els.metaRssi.textContent = '\u2014';
  els.metaLatency.textContent = '\u2014';
  els.metaUptime.textContent = '\u2014';
  els.metaLastSeen.textContent = state.lastHeartbeatMs ? formatAgo(state.lastHeartbeatMs) : 'No active heartbeat';

  if (wasOnline) {
    announce('ESP32 is now Offline.');
  }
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
      renderStatus();
    }
  } catch {
    // Ignore non-JSON messages
  }
}

async function pollRecentHeartbeats() {
  try {
    const res = await fetch(`${CLOUD_CHANNEL_BASE}/json?poll=1&since=60s`, { cache: 'no-store' });
    if (!res.ok) return;
    const text = await res.text();
    const lines = text.trim().split('\n').filter(Boolean);
    lines.forEach((line) => {
      try {
        handleCloudEnvelope(JSON.parse(line));
      } catch {
        // Ignore malformed line
      }
    });
  } catch {
    // Network unreachable from viewer browser; keep Offline state
  } finally {
    renderStatus();
  }
}

function startLiveStream() {
  if (state.eventSource) {
    state.eventSource.close();
  }
  const es = new EventSource(`${CLOUD_CHANNEL_BASE}/sse`);
  state.eventSource = es;

  es.addEventListener('message', (event) => {
    try {
      handleCloudEnvelope(JSON.parse(event.data));
    } catch {
      // Ignore invalid SSE frame
    }
  });
}

function init() {
  els.refreshBtn.addEventListener('click', async () => {
    els.refreshBtn.disabled = true;
    await pollRecentHeartbeats();
    els.refreshBtn.disabled = false;
  });

  renderStatus();
  pollRecentHeartbeats();
  startLiveStream();
  setInterval(renderStatus, 1000);
}

init();
