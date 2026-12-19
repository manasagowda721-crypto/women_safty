const state = {
  transport: 'none', // 'none' | 'serial' | 'wifi'
  host: '192.168.4.1',
  staConnected: false,
  apActive: false,
  serialPort: null,
  serialReader: null,
  serialWriter: null,
  serialReadLoopActive: false,
  ws: null,
};

const els = {
  transportBadge: document.getElementById('transport-badge'),
  transportLabel: document.getElementById('transport-label'),
  wifiBadge: document.getElementById('wifi-badge'),
  wifiLabel: document.getElementById('wifi-label'),
  internetBadge: document.getElementById('internet-badge'),
  internetLabel: document.getElementById('internet-label'),
  announcer: document.getElementById('live-announcer'),

  metaSsid: document.getElementById('meta-ssid'),
  metaIp: document.getElementById('meta-ip'),
  metaRssi: document.getElementById('meta-rssi'),
  metaLatency: document.getElementById('meta-latency'),
  metaAp: document.getElementById('meta-ap'),
  metaHeap: document.getElementById('meta-heap'),
  metaChip: document.getElementById('meta-chip'),
  metaUptime: document.getElementById('meta-uptime'),

  testInternetBtn: document.getElementById('test-internet-btn'),
  apOffBtn: document.getElementById('ap-off-btn'),
  forgetWifiBtn: document.getElementById('forget-wifi-btn'),

  wifiConnectForm: document.getElementById('wifi-connect-form'),
  espHostInput: document.getElementById('esp-host'),
  espHostError: document.getElementById('esp-host-error'),
  wifiConnectBtn: document.getElementById('wifi-connect-btn'),
  wifiDisconnectBtn: document.getElementById('wifi-disconnect-btn'),
  wifiRefreshBtn: document.getElementById('wifi-refresh-btn'),

  serialSupportNote: document.getElementById('serial-support-note'),
  serialConnectBtn: document.getElementById('serial-connect-btn'),
  serialDisconnectBtn: document.getElementById('serial-disconnect-btn'),

  scanWifiBtn: document.getElementById('scan-wifi-btn'),
  networkList: document.getElementById('network-list'),
  wifiProvisionForm: document.getElementById('wifi-provision-form'),
  routerSsidInput: document.getElementById('router-ssid'),
  routerSsidError: document.getElementById('router-ssid-error'),
  routerPassInput: document.getElementById('router-pass'),
  togglePassBtn: document.getElementById('toggle-pass-btn'),

  eventLog: document.getElementById('event-log'),
  clearLogBtn: document.getElementById('clear-log-btn'),
};

function announce(message) {
  els.announcer.textContent = '';
  requestAnimationFrame(() => {
    els.announcer.textContent = message;
  });
}

function appendLog(message) {
  const item = document.createElement('li');
  item.textContent = `[${new Date().toLocaleTimeString()}] ${message}`;
  els.eventLog.prepend(item);
  while (els.eventLog.children.length > 40) {
    els.eventLog.lastElementChild.remove();
  }
}

function setBadge(badgeEl, labelEl, iconChar, text, variant) {
  badgeEl.className = `badge ${variant}`;
  badgeEl.querySelector('.badge-icon').textContent = iconChar;
  labelEl.textContent = text;
}

function formatUptime(ms) {
  if (typeof ms !== 'number' || Number.isNaN(ms)) return '\u2014';
  const totalSec = Math.floor(ms / 1000);
  const mins = Math.floor(totalSec / 60);
  const secs = totalSec % 60;
  return mins > 0 ? `${mins}m ${secs}s` : `${secs}s`;
}

function setFieldError(inputEl, errorEl, message) {
  if (message) {
    inputEl.setAttribute('aria-invalid', 'true');
    errorEl.textContent = message;
  } else {
    inputEl.removeAttribute('aria-invalid');
    errorEl.textContent = '';
  }
}

function updateTransportChrome() {
  if (state.transport === 'serial') {
    setBadge(els.transportBadge, els.transportLabel, '\u25CF', 'Linked: USB Serial', 'badge-connected');
    els.serialConnectBtn.hidden = true;
    els.serialDisconnectBtn.hidden = false;
    els.wifiConnectBtn.hidden = false;
    els.wifiDisconnectBtn.hidden = true;
  } else if (state.transport === 'wifi') {
    setBadge(els.transportBadge, els.transportLabel, '\u25CF', `Linked: ${state.host}`, 'badge-connected');
    els.wifiConnectBtn.hidden = true;
    els.wifiDisconnectBtn.hidden = false;
    els.serialConnectBtn.hidden = false;
    els.serialDisconnectBtn.hidden = true;
  } else {
    setBadge(els.transportBadge, els.transportLabel, '\u25CB', 'Offline', 'badge-neutral');
    els.serialConnectBtn.hidden = false;
    els.serialDisconnectBtn.hidden = true;
    els.wifiConnectBtn.hidden = false;
    els.wifiDisconnectBtn.hidden = true;
    setBadge(els.wifiBadge, els.wifiLabel, '\u25CE', 'Wi-Fi: Not Linked', 'badge-warn');
    setBadge(els.internetBadge, els.internetLabel, '\u2601', 'Internet: Unknown', 'badge-warn');
    els.apOffBtn.hidden = true;
  }
}

function renderScannedNetworks(networks) {
  els.networkList.replaceChildren();
  if (!Array.isArray(networks) || networks.length === 0) {
    const li = document.createElement('li');
    li.className = 'hint';
    li.textContent = 'No Wi-Fi networks found. Click Scan Wi-Fi to search again.';
    els.networkList.appendChild(li);
    return;
  }

  networks.sort((a, b) => (b.rssi ?? -100) - (a.rssi ?? -100));
  networks.forEach((net) => {
    const li = document.createElement('li');
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'network-item-btn';

    const nameSpan = document.createElement('span');
    nameSpan.textContent = net.ssid;

    const metaSpan = document.createElement('span');
    metaSpan.className = 'network-meta';
    metaSpan.textContent = `${net.open ? 'Open' : 'Secured'} \u00B7 ${net.rssi} dBm`;

    btn.append(nameSpan, metaSpan);
    btn.addEventListener('click', () => {
      els.routerSsidInput.value = net.ssid;
      setFieldError(els.routerSsidInput, els.routerSsidError, '');
      els.routerPassInput.focus();
      announce(`Selected Wi-Fi network ${net.ssid}.`);
    });

    li.appendChild(btn);
    els.networkList.appendChild(li);
  });
}

function applyDevicePayload(payload) {
  if (!payload || typeof payload !== 'object') return;

  if (payload.event === 'error') {
    appendLog(`ESP32 error: ${payload.error || 'Unknown error'}`);
    return;
  }

  if (Array.isArray(payload.networks)) {
    renderScannedNetworks(payload.networks);
    appendLog(`Found ${payload.networks.length} Wi-Fi network(s).`);
    return;
  }

  const wifi = payload.wifi || {};
  const inet = payload.internet || {};
  const sys = payload.system || {};

  state.staConnected = Boolean(wifi.staConnected);
  state.apActive = Boolean(wifi.apActive);

  if (wifi.staConnected) {
    setBadge(els.wifiBadge, els.wifiLabel, '\u2713', `Wi-Fi: ${wifi.staSsid}`, 'badge-connected');
    els.metaSsid.textContent = wifi.staSsid;
    els.metaIp.textContent = `${wifi.staIp} (${wifi.mdns})`;
    els.metaRssi.textContent = `${wifi.rssi} dBm`;
  } else {
    setBadge(els.wifiBadge, els.wifiLabel, '!', 'Wi-Fi: Setup Portal Only', 'badge-warn');
    els.metaSsid.textContent = 'Not connected';
    els.metaIp.textContent = '\u2014';
    els.metaRssi.textContent = '\u2014';
  }

  if (inet.online) {
    setBadge(els.internetBadge, els.internetLabel, '\u2713', `Internet: Online (${inet.latencyMs} ms)`, 'badge-connected');
    els.metaLatency.textContent = `${inet.latencyMs} ms (${inet.testHost || 'online'})`;
  } else {
    setBadge(els.internetBadge, els.internetLabel, '!', 'Internet: Offline', 'badge-warn');
    els.metaLatency.textContent = 'Offline';
  }

  els.metaAp.textContent = wifi.apActive ? `${wifi.apSsid} (${wifi.apIp})` : 'Disabled (STA-only mode)';
  els.apOffBtn.hidden = !(wifi.staConnected && wifi.apActive);

  if (sys.freeHeap) {
    els.metaHeap.textContent = `${Math.round(sys.freeHeap / 1024)} KB`;
  }
  if (sys.chipModel) {
    els.metaChip.textContent = `${sys.chipModel} @ ${sys.cpuMhz || 240} MHz`;
  }
  if (typeof payload.uptimeMs === 'number') {
    els.metaUptime.textContent = formatUptime(payload.uptimeMs);
  }

  if (payload.event && payload.event !== 'heartbeat') {
    appendLog(
      `ESP32 [${payload.event}]: STA=${wifi.staConnected ? wifi.staSsid : 'none'}, Internet=${
        inet.online ? `${inet.latencyMs}ms` : 'offline'
      }`
    );
  }
}

async function sendCommand(commandObj, httpPath = null, method = 'POST') {
  const jsonLine = JSON.stringify(commandObj);

  if (state.transport === 'serial' && state.serialWriter) {
    await state.serialWriter.write(`${jsonLine}\n`);
    appendLog(`Sent over USB Serial: ${jsonLine}`);
    return null;
  }

  if (state.transport === 'wifi') {
    if (httpPath) {
      const opts = { method };
      if (method === 'POST') {
        opts.headers = { 'Content-Type': 'application/json' };
        opts.body = jsonLine;
      }
      const res = await fetch(`http://${state.host}${httpPath}`, opts);
      if (!res.ok) throw new Error(`HTTP ${res.status}`);
      const data = await res.json();
      applyDevicePayload(data);
      return data;
    }

    if (state.ws && state.ws.readyState === WebSocket.OPEN) {
      state.ws.send(jsonLine);
      appendLog(`Sent over WebSocket: ${jsonLine}`);
      return null;
    }
  }

  appendLog('Link to ESP32 first via Wi-Fi (192.168.4.1) or USB Serial.');
  return null;
}

// ============================================================================
// USB Web Serial Transport
// ============================================================================
async function connectSerial() {
  if (!('serial' in navigator)) return;
  try {
    await disconnectWifi();
    const port = await navigator.serial.requestPort();
    await port.open({ baudRate: 115200 });

    const textEncoder = new TextEncoderStream();
    const writableClosed = textEncoder.readable.pipeTo(port.writable);
    const writer = textEncoder.writable.getWriter();

    const textDecoder = new TextDecoderStream();
    const readableClosed = port.readable.pipeTo(textDecoder.writable);
    const reader = textDecoder.readable.getReader();

    state.serialPort = port;
    state.serialWriter = writer;
    state.serialReader = reader;
    state.serialWritableClosed = writableClosed;
    state.serialReadableClosed = readableClosed;
    state.serialReadLoopActive = true;
    state.transport = 'serial';

    updateTransportChrome();
    appendLog('USB Serial connected at 115200 baud.');
    await writer.write('{"cmd":"get_state"}\n');
    await writer.write('{"cmd":"scan_wifi"}\n');
    readSerialLoop();
  } catch (err) {
    if (err && err.name === 'NotFoundError') return;
    appendLog(`USB Serial connection failed: ${err.message}`);
    await disconnectSerial();
  }
}

async function readSerialLoop() {
  let buffer = '';
  try {
    while (state.serialReadLoopActive && state.serialReader) {
      const { value, done } = await state.serialReader.read();
      if (done) break;
      if (!value) continue;

      buffer += value;
      const lines = buffer.split('\n');
      buffer = lines.pop() ?? '';

      for (const rawLine of lines) {
        const trimmed = rawLine.trim();
        if (!trimmed || !trimmed.startsWith('{')) continue;
        try {
          applyDevicePayload(JSON.parse(trimmed));
        } catch {
          // Ignore non-JSON bootloader chatter
        }
      }
    }
  } catch (err) {
    if (state.serialReadLoopActive) appendLog(`USB Serial read ended: ${err.message}`);
  } finally {
    if (state.transport === 'serial') await disconnectSerial();
  }
}

async function disconnectSerial() {
  state.serialReadLoopActive = false;
  try { if (state.serialReader) await state.serialReader.cancel(); } catch {}
  try { if (state.serialWriter) await state.serialWriter.close(); } catch {}
  try {
    if (state.serialReadableClosed) await state.serialReadableClosed.catch(() => {});
    if (state.serialWritableClosed) await state.serialWritableClosed.catch(() => {});
    if (state.serialPort) await state.serialPort.close();
  } catch {}
  state.serialPort = null;
  state.serialReader = null;
  state.serialWriter = null;
  if (state.transport === 'serial') {
    state.transport = 'none';
    updateTransportChrome();
    appendLog('USB Serial disconnected.');
  }
}

// ============================================================================
// Wi-Fi HTTP + WebSocket Transport
// ============================================================================
function validateHostField() {
  const host = els.espHostInput.value.trim();
  if (!host) {
    setFieldError(els.espHostInput, els.espHostError, 'Enter the ESP32 IP address or hostname.');
    return null;
  }
  if (/[^a-zA-Z0-9.-]/.test(host)) {
    setFieldError(els.espHostInput, els.espHostError, 'Use only hostname characters, dots, or IPv4 digits.');
    return null;
  }
  setFieldError(els.espHostInput, els.espHostError, '');
  return host;
}

async function pollHttpStatus(host) {
  const res = await fetch(`http://${host}/api/status`);
  if (!res.ok) throw new Error(`HTTP ${res.status}`);
  const data = await res.json();
  applyDevicePayload(data);
  return data;
}

async function connectWifi(host) {
  if (window.location.protocol === 'https:') {
    appendLog(
      'Note: On an HTTPS page (such as GitHub Pages), browsers block local http:// and ws:// ESP32 calls. Connect to the ESP32 Wi-Fi ("WomenSafety-ESP32") to use its built-in Captive Portal directly, or use USB Serial here.'
    );
  }

  await disconnectSerial();
  await disconnectWifi();

  state.host = host;
  appendLog(`Connecting to ESP32 at ${host}...`);

  try {
    await pollHttpStatus(host);
    state.transport = 'wifi';
    updateTransportChrome();
    await sendCommand({ cmd: 'scan_wifi' }, '/api/scan', 'GET');
  } catch (err) {
    appendLog(`HTTP check failed (${err.message}); trying WebSocket...`);
  }

  const wsProto = window.location.protocol === 'https:' ? 'wss' : 'ws';
  const ws = new WebSocket(`${wsProto}://${host}:81`);
  state.ws = ws;

  ws.addEventListener('open', () => {
    state.transport = 'wifi';
    updateTransportChrome();
    appendLog(`WebSocket connected to ${wsProto}://${host}:81`);
    ws.send(JSON.stringify({ cmd: 'get_state' }));
  });

  ws.addEventListener('message', (event) => {
    try {
      applyDevicePayload(JSON.parse(event.data));
    } catch {
      appendLog(`WS message: ${event.data}`);
    }
  });

  ws.addEventListener('close', () => {
    if (state.ws === ws) {
      state.ws = null;
      if (state.transport === 'wifi') {
        state.transport = 'none';
        updateTransportChrome();
        appendLog('Wi-Fi WebSocket disconnected.');
      }
    }
  });

  ws.addEventListener('error', () => appendLog(`WebSocket error connecting to ${host}:81.`));
}

async function disconnectWifi() {
  if (state.ws) {
    const oldWs = state.ws;
    state.ws = null;
    oldWs.close();
  }
  if (state.transport === 'wifi') {
    state.transport = 'none';
    updateTransportChrome();
    appendLog('Disconnected from ESP32.');
  }
}

// ============================================================================
// Startup & Event Listeners
// ============================================================================
function init() {
  updateTransportChrome();

  if (!('serial' in navigator)) {
    els.serialSupportNote.hidden = false;
    els.serialSupportNote.textContent =
      'Web Serial is unavailable in this browser/context. Use Chrome/Edge over HTTPS or localhost, or connect directly to the ESP32 Captive Portal Wi-Fi.';
    els.serialConnectBtn.disabled = true;
  }

  els.serialConnectBtn.addEventListener('click', connectSerial);
  els.serialDisconnectBtn.addEventListener('click', disconnectSerial);

  let hostTouched = false;
  els.espHostInput.addEventListener('input', () => {
    hostTouched = true;
    setFieldError(els.espHostInput, els.espHostError, '');
  });
  els.espHostInput.addEventListener('blur', () => {
    if (hostTouched) validateHostField();
  });

  els.wifiConnectForm.addEventListener('submit', (e) => {
    e.preventDefault();
    const host = validateHostField();
    if (!host) {
      els.espHostInput.focus();
      return;
    }
    connectWifi(host);
  });

  els.wifiDisconnectBtn.addEventListener('click', disconnectWifi);
  els.wifiRefreshBtn.addEventListener('click', async () => {
    const host = validateHostField();
    if (!host) {
      els.espHostInput.focus();
      return;
    }
    try {
      await pollHttpStatus(host);
      state.host = host;
      state.transport = 'wifi';
      updateTransportChrome();
    } catch (err) {
      appendLog(`HTTP poll failed: ${err.message}`);
    }
  });

  els.scanWifiBtn.addEventListener('click', async () => {
    els.scanWifiBtn.disabled = true;
    els.scanWifiBtn.textContent = 'Scanning...';
    try {
      await sendCommand({ cmd: 'scan_wifi' }, '/api/scan', 'GET');
    } catch (err) {
      appendLog(`Wi-Fi scan failed: ${err.message}`);
    } finally {
      els.scanWifiBtn.disabled = false;
      els.scanWifiBtn.textContent = 'Scan Wi-Fi';
    }
  });

  els.testInternetBtn.addEventListener('click', async () => {
    els.testInternetBtn.disabled = true;
    try {
      await sendCommand({ cmd: 'internet_check' }, '/api/internet', 'GET');
    } catch (err) {
      appendLog(`Internet test failed: ${err.message}`);
    } finally {
      els.testInternetBtn.disabled = false;
    }
  });

  els.apOffBtn.addEventListener('click', () => {
    sendCommand({ cmd: 'disable_ap' }, '/api/ap/off', 'POST').catch((err) =>
      appendLog(`Disable AP failed: ${err.message}`)
    );
  });

  els.forgetWifiBtn.addEventListener('click', () => {
    sendCommand({ cmd: 'forget_wifi' }, '/api/wifi/forget', 'POST').catch((err) =>
      appendLog(`Forget Wi-Fi failed: ${err.message}`)
    );
  });

  els.togglePassBtn.addEventListener('click', () => {
    const show = els.routerPassInput.type === 'password';
    els.routerPassInput.type = show ? 'text' : 'password';
    els.togglePassBtn.setAttribute('aria-pressed', String(show));
    els.togglePassBtn.textContent = show ? 'Hide' : 'Show';
  });

  let ssidTouched = false;
  els.routerSsidInput.addEventListener('input', () => {
    ssidTouched = true;
    setFieldError(els.routerSsidInput, els.routerSsidError, '');
  });
  els.routerSsidInput.addEventListener('blur', () => {
    if (ssidTouched && !els.routerSsidInput.value.trim()) {
      setFieldError(els.routerSsidInput, els.routerSsidError, 'Select or enter a Wi-Fi SSID.');
    }
  });

  els.wifiProvisionForm.addEventListener('submit', async (e) => {
    e.preventDefault();
    const ssid = els.routerSsidInput.value.trim();
    if (!ssid) {
      setFieldError(els.routerSsidInput, els.routerSsidError, 'Select or enter a Wi-Fi SSID.');
      els.routerSsidInput.focus();
      return;
    }
    try {
      await sendCommand(
        { cmd: 'set_wifi', ssid, password: els.routerPassInput.value },
        '/api/wifi',
        'POST'
      );
      announce(`Sent Wi-Fi credentials for ${ssid}.`);
    } catch (err) {
      appendLog(`Wi-Fi connection failed: ${err.message}`);
    }
  });

  els.clearLogBtn.addEventListener('click', () => {
    els.eventLog.replaceChildren();
  });

  appendLog('Dashboard ready. Connect to ESP32 AP "WomenSafety-ESP32" or link over USB Serial.');
}

init();
