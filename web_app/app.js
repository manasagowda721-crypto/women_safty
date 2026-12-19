const LCD_COLS = 16;
const DEFAULT_LINES = ['Hi', 'LCD Connected'];

const state = {
  transport: 'none', // 'none' | 'serial' | 'wifi'
  lcdConnected: false,
  lines: [...DEFAULT_LINES],
  serialPort: null,
  serialReader: null,
  serialWriter: null,
  serialReadLoopActive: false,
  ws: null,
  host: '192.168.4.1',
};

const els = {
  transportBadge: document.getElementById('transport-badge'),
  transportLabel: document.getElementById('transport-label'),
  lcdBadge: document.getElementById('lcd-badge'),
  lcdLabel: document.getElementById('lcd-label'),
  lcdSyncSubtitle: document.getElementById('lcd-sync-subtitle'),
  lcdBezel: document.querySelector('.lcd-bezel'),
  lcdRows: [document.getElementById('lcd-row-0'), document.getElementById('lcd-row-1')],
  metaDisplayType: document.getElementById('meta-display-type'),
  metaLcdConnected: document.getElementById('meta-lcd-connected'),
  metaUpdateCount: document.getElementById('meta-update-count'),
  metaUptime: document.getElementById('meta-uptime'),
  wifiInfoPill: document.getElementById('wifi-info-pill'),
  announcer: document.getElementById('live-announcer'),

  themeLcdBtn: document.getElementById('theme-lcd-btn'),
  showHiBtn: document.getElementById('show-hi-btn'),
  clearLcdBtn: document.getElementById('clear-lcd-btn'),

  serialSupportNote: document.getElementById('serial-support-note'),
  serialConnectBtn: document.getElementById('serial-connect-btn'),
  serialDisconnectBtn: document.getElementById('serial-disconnect-btn'),

  wifiConnectForm: document.getElementById('wifi-connect-form'),
  espHostInput: document.getElementById('esp-host'),
  espHostError: document.getElementById('esp-host-error'),
  wifiConnectBtn: document.getElementById('wifi-connect-btn'),
  wifiDisconnectBtn: document.getElementById('wifi-disconnect-btn'),
  wifiRefreshBtn: document.getElementById('wifi-refresh-btn'),

  lcdWriteForm: document.getElementById('lcd-write-form'),
  line1Input: document.getElementById('line1-input'),
  line2Input: document.getElementById('line2-input'),
  line1Count: document.getElementById('line1-count'),
  line2Count: document.getElementById('line2-count'),
  line1Error: document.getElementById('line1-error'),
  line2Error: document.getElementById('line2-error'),

  wifiProvisionForm: document.getElementById('wifi-provision-form'),
  routerSsidInput: document.getElementById('router-ssid'),
  routerPassInput: document.getElementById('router-pass'),
  routerSsidError: document.getElementById('router-ssid-error'),

  pinRs: document.getElementById('pin-rs'),
  pinE: document.getElementById('pin-e'),
  pinD4: document.getElementById('pin-d4'),
  pinD5: document.getElementById('pin-d5'),
  pinD6: document.getElementById('pin-d6'),
  pinD7: document.getElementById('pin-d7'),
  pinRw: document.getElementById('pin-rw'),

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
  const time = new Date().toLocaleTimeString();
  item.textContent = `[${time}] ${message}`;
  els.eventLog.prepend(item);
  while (els.eventLog.children.length > 40) {
    els.eventLog.lastElementChild.remove();
  }
}

function buildLcdGrid() {
  els.lcdRows.forEach((rowEl) => {
    rowEl.replaceChildren();
    for (let col = 0; col < LCD_COLS; col += 1) {
      const cell = document.createElement('span');
      cell.className = 'lcd-cell';
      cell.textContent = ' ';
      rowEl.appendChild(cell);
    }
  });
}

function renderLcdLines(line1, line2) {
  const rows = [String(line1 ?? '').slice(0, LCD_COLS), String(line2 ?? '').slice(0, LCD_COLS)];
  state.lines = rows;

  rows.forEach((text, rowIdx) => {
    const padded = text.padEnd(LCD_COLS, ' ');
    const cells = els.lcdRows[rowIdx].children;
    for (let col = 0; col < LCD_COLS; col += 1) {
      cells[col].textContent = padded[col] === ' ' ? '\u00A0' : padded[col];
    }
  });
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

function updateConnectionChrome() {
  if (state.transport === 'serial') {
    setBadge(els.transportBadge, els.transportLabel, '\u25CF', 'Connected: USB Serial', 'badge-connected');
    els.serialConnectBtn.hidden = true;
    els.serialDisconnectBtn.hidden = false;
  } else if (state.transport === 'wifi') {
    setBadge(els.transportBadge, els.transportLabel, '\u25CF', `Connected: Wi-Fi (${state.host})`, 'badge-connected');
    els.wifiConnectBtn.hidden = true;
    els.wifiDisconnectBtn.hidden = false;
  } else {
    setBadge(els.transportBadge, els.transportLabel, '\u25CB', 'Offline Preview', 'badge-neutral');
    els.serialConnectBtn.hidden = false;
    els.serialDisconnectBtn.hidden = true;
    els.wifiConnectBtn.hidden = false;
    els.wifiDisconnectBtn.hidden = true;
  }

  if (state.lcdConnected) {
    setBadge(els.lcdBadge, els.lcdLabel, '\u2713', '16x2 LCD Connected', 'badge-connected');
    els.metaLcdConnected.textContent = 'Connected (ESP32 Active)';
    els.lcdSyncSubtitle.textContent = 'Live mirror synchronized with your ESP32-WROOM 16x2 parallel LCD.';
  } else {
    setBadge(els.lcdBadge, els.lcdLabel, '\u25A1', 'LCD: Awaiting ESP32', 'badge-warn');
    els.metaLcdConnected.textContent = 'Preview (Not Linked)';
    els.lcdSyncSubtitle.textContent =
      'Showing boot state from src/main.cpp. Connect via USB Web Serial or Wi-Fi for live hardware sync.';
  }
}

function applyDevicePayload(payload) {
  if (!payload || typeof payload !== 'object') return;

  if (payload.event === 'error') {
    appendLog(`ESP32 error: ${payload.error || 'Unknown error'}`);
    return;
  }

  if (typeof payload.lcdConnected === 'boolean') {
    state.lcdConnected = payload.lcdConnected;
  }

  if (Array.isArray(payload.lines)) {
    const l1 = payload.lines[0] ?? '';
    const l2 = payload.lines[1] ?? '';
    renderLcdLines(l1, l2);
    if (document.activeElement !== els.line1Input) {
      els.line1Input.value = l1;
      updateCharCount(els.line1Input, els.line1Count);
    }
    if (document.activeElement !== els.line2Input) {
      els.line2Input.value = l2;
      updateCharCount(els.line2Input, els.line2Count);
    }
  }

  if (payload.displayType) {
    els.metaDisplayType.textContent = payload.displayType;
  }
  if (typeof payload.updateCount === 'number') {
    els.metaUpdateCount.textContent = String(payload.updateCount);
  }
  if (typeof payload.uptimeMs === 'number') {
    els.metaUptime.textContent = formatUptime(payload.uptimeMs);
  }

  if (payload.pins) {
    els.pinRs.textContent = `GPIO ${payload.pins.rs}`;
    els.pinE.textContent = `GPIO ${payload.pins.e}`;
    els.pinD4.textContent = `GPIO ${payload.pins.d4}`;
    els.pinD5.textContent = `GPIO ${payload.pins.d5}`;
    els.pinD6.textContent = `GPIO ${payload.pins.d6}`;
    els.pinD7.textContent = `GPIO ${payload.pins.d7}`;
    els.pinRw.textContent = String(payload.pins.rw || 'GND');
  }

  if (payload.wifi) {
    const staPart = payload.wifi.staConnected
      ? `STA: ${payload.wifi.staSsid} (${payload.wifi.staIp})`
      : 'STA: Not connected';
    els.wifiInfoPill.textContent = `AP: ${payload.wifi.apSsid} (${payload.wifi.apIp}) | ${staPart}`;
  }

  updateConnectionChrome();

  if (payload.event && payload.event !== 'heartbeat') {
    appendLog(`ESP32 [${payload.event}]: "${state.lines[0]}" / "${state.lines[1]}"`);
  }
}

function updateCharCount(inputEl, countEl) {
  countEl.textContent = `${inputEl.value.length} / ${LCD_COLS}`;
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

async function sendCommand(commandObj) {
  const jsonLine = JSON.stringify(commandObj);

  if (state.transport === 'serial' && state.serialWriter) {
    await state.serialWriter.write(`${jsonLine}\n`);
    appendLog(`Sent over USB Serial: ${jsonLine}`);
    return true;
  }

  if (state.transport === 'wifi') {
    if (state.ws && state.ws.readyState === WebSocket.OPEN) {
      state.ws.send(jsonLine);
      appendLog(`Sent over WebSocket: ${jsonLine}`);
      return true;
    }

    const res = await fetch(`http://${state.host}/api/lcd`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: jsonLine,
    });
    if (!res.ok) {
      throw new Error(`HTTP ${res.status}`);
    }
    const updated = await res.json();
    applyDevicePayload(updated);
    return true;
  }

  // Offline preview fallback
  if (commandObj.cmd === 'show_hi') {
    renderLcdLines(...DEFAULT_LINES);
  } else if (commandObj.cmd === 'clear') {
    renderLcdLines('', '');
  } else if (commandObj.cmd === 'set_lcd') {
    renderLcdLines(commandObj.line1 ?? '', commandObj.line2 ?? '');
  }
  appendLog('Preview updated locally (connect ESP32 via USB or Wi-Fi to update hardware).');
  return false;
}

// ============================================================================
// USB Web Serial Transport
// ============================================================================
async function connectSerial() {
  if (!('serial' in navigator)) {
    appendLog('Web Serial API is unavailable in this browser.');
    return;
  }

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

    updateConnectionChrome();
    appendLog('USB Serial connected at 115200 baud.');
    announce('USB Serial connected to ESP32.');

    // Ask ESP32 for immediate state snapshot
    await writer.write('{"cmd":"get_state"}\n');
    readSerialLoop();
  } catch (err) {
    if (err && err.name === 'NotFoundError') {
      appendLog('USB Serial selection cancelled.');
      return;
    }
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
          const parsed = JSON.parse(trimmed);
          applyDevicePayload(parsed);
        } catch {
          // Ignore partial or non-JSON boot output
        }
      }
    }
  } catch (err) {
    if (state.serialReadLoopActive) {
      appendLog(`USB Serial read ended: ${err.message}`);
    }
  } finally {
    if (state.transport === 'serial') {
      await disconnectSerial();
    }
  }
}

async function disconnectSerial() {
  state.serialReadLoopActive = false;

  try {
    if (state.serialReader) {
      await state.serialReader.cancel();
      state.serialReader.releaseLock();
    }
  } catch {
    // Ignore close errors
  }

  try {
    if (state.serialWriter) {
      await state.serialWriter.close();
    }
  } catch {
    // Ignore close errors
  }

  try {
    if (state.serialReadableClosed) await state.serialReadableClosed.catch(() => {});
    if (state.serialWritableClosed) await state.serialWritableClosed.catch(() => {});
    if (state.serialPort) await state.serialPort.close();
  } catch {
    // Ignore close errors
  }

  state.serialPort = null;
  state.serialReader = null;
  state.serialWriter = null;
  if (state.transport === 'serial') {
    state.transport = 'none';
    state.lcdConnected = false;
    updateConnectionChrome();
    appendLog('USB Serial disconnected.');
    announce('USB Serial disconnected.');
  }
}

// ============================================================================
// Wi-Fi WebSocket + HTTP Transport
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
  if (!res.ok) {
    throw new Error(`HTTP ${res.status}`);
  }
  const data = await res.json();
  applyDevicePayload(data);
  return data;
}

async function connectWifi(host) {
  if (window.location.protocol === 'https:') {
    appendLog(
      'Note: On an HTTPS page (such as GitHub Pages), browsers block local http:// and ws:// ESP32 connections. Use USB Web Serial here, or run web_app locally over http://localhost for Wi-Fi.'
    );
  }

  await disconnectSerial();
  await disconnectWifi();

  state.host = host;
  appendLog(`Connecting to ESP32 over Wi-Fi at ${host}...`);

  try {
    await pollHttpStatus(host);
    state.transport = 'wifi';
    updateConnectionChrome();
    announce(`Connected to ESP32 over Wi-Fi at ${host}.`);
  } catch (err) {
    appendLog(`HTTP status check failed (${err.message}); trying WebSocket...`);
  }

  const wsProto = window.location.protocol === 'https:' ? 'wss' : 'ws';
  const ws = new WebSocket(`${wsProto}://${host}:81`);
  state.ws = ws;

  ws.addEventListener('open', () => {
    state.transport = 'wifi';
    updateConnectionChrome();
    appendLog(`WebSocket connected to ${wsProto}://${host}:81`);
    ws.send(JSON.stringify({ cmd: 'get_state' }));
  });

  ws.addEventListener('message', (event) => {
    try {
      const parsed = JSON.parse(event.data);
      applyDevicePayload(parsed);
    } catch {
      appendLog(`Received non-JSON WS message: ${event.data}`);
    }
  });

  ws.addEventListener('close', () => {
    if (state.ws === ws) {
      state.ws = null;
      if (state.transport === 'wifi') {
        state.transport = 'none';
        state.lcdConnected = false;
        updateConnectionChrome();
        appendLog('Wi-Fi WebSocket disconnected.');
      }
    }
  });

  ws.addEventListener('error', () => {
    appendLog(`WebSocket error connecting to ${host}:81.`);
  });
}

async function disconnectWifi() {
  if (state.ws) {
    const oldWs = state.ws;
    state.ws = null;
    oldWs.close();
  }
  if (state.transport === 'wifi') {
    state.transport = 'none';
    state.lcdConnected = false;
    updateConnectionChrome();
    appendLog('Wi-Fi disconnected.');
    announce('Wi-Fi disconnected.');
  }
}

// ============================================================================
// Event Wiring & Startup
// ============================================================================
function init() {
  buildLcdGrid();
  renderLcdLines(...DEFAULT_LINES);
  updateCharCount(els.line1Input, els.line1Count);
  updateCharCount(els.line2Input, els.line2Count);
  updateConnectionChrome();

  if (!('serial' in navigator)) {
    els.serialSupportNote.hidden = false;
    els.serialSupportNote.textContent =
      'Web Serial is not supported in this browser or context. Open in Chrome/Edge (localhost or HTTPS) for USB Serial, or use Wi-Fi below.';
    els.serialConnectBtn.disabled = true;
  }

  els.themeLcdBtn.addEventListener('click', () => {
    const isBlue = els.lcdBezel.dataset.backlight === 'blue';
    els.lcdBezel.dataset.backlight = isBlue ? 'green' : 'blue';
    els.themeLcdBtn.setAttribute('aria-pressed', String(!isBlue));
    els.themeLcdBtn.textContent = isBlue ? 'Blue Backlight' : 'Green Backlight';
  });

  els.showHiBtn.addEventListener('click', () => {
    sendCommand({ cmd: 'show_hi' }).catch((err) => appendLog(`Show Hi failed: ${err.message}`));
  });

  els.clearLcdBtn.addEventListener('click', () => {
    sendCommand({ cmd: 'clear' }).catch((err) => appendLog(`Clear failed: ${err.message}`));
  });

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
      updateConnectionChrome();
      appendLog(`Polled http://${host}/api/status successfully.`);
    } catch (err) {
      appendLog(`HTTP poll failed: ${err.message}`);
    }
  });

  [
    [els.line1Input, els.line1Count, els.line1Error],
    [els.line2Input, els.line2Count, els.line2Error],
  ].forEach(([inputEl, countEl, errorEl]) => {
    inputEl.addEventListener('input', () => {
      updateCharCount(inputEl, countEl);
      setFieldError(inputEl, errorEl, '');
    });
  });

  els.lcdWriteForm.addEventListener('submit', async (e) => {
    e.preventDefault();
    const l1 = els.line1Input.value;
    const l2 = els.line2Input.value;
    try {
      await sendCommand({ cmd: 'set_lcd', line1: l1, line2: l2 });
      announce(`Updated LCD to ${l1 || 'blank'} and ${l2 || 'blank'}.`);
    } catch (err) {
      appendLog(`Failed to update LCD: ${err.message}`);
    }
  });

  let ssidTouched = false;
  els.routerSsidInput.addEventListener('input', () => {
    ssidTouched = true;
    setFieldError(els.routerSsidInput, els.routerSsidError, '');
  });
  els.routerSsidInput.addEventListener('blur', () => {
    if (ssidTouched && !els.routerSsidInput.value.trim()) {
      setFieldError(els.routerSsidInput, els.routerSsidError, 'Enter the Wi-Fi SSID.');
    }
  });

  els.wifiProvisionForm.addEventListener('submit', async (e) => {
    e.preventDefault();
    const ssid = els.routerSsidInput.value.trim();
    if (!ssid) {
      setFieldError(els.routerSsidInput, els.routerSsidError, 'Enter the Wi-Fi SSID.');
      els.routerSsidInput.focus();
      return;
    }
    try {
      await sendCommand({
        cmd: 'set_wifi',
        ssid,
        password: els.routerPassInput.value,
      });
      appendLog(`Sent Wi-Fi credentials for "${ssid}" to ESP32.`);
    } catch (err) {
      appendLog(`Wi-Fi provisioning failed: ${err.message}`);
    }
  });

  els.clearLogBtn.addEventListener('click', () => {
    els.eventLog.replaceChildren();
  });

  appendLog('Dashboard ready. Boot preview shows "Hi" / "LCD Connected".');
}

init();
