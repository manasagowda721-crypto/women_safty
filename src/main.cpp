#include <Arduino.h>
#include <ArduinoJson.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <TinyGPSPlus.h>
#include <WebServer.h>
#include <WebSocketsServer.h>
#include <WiFi.h>
#include <WiFiClient.h>
#include <WiFiClientSecure.h>
#include <time.h>

#include "config.h"
#include "portal_html.h"

namespace {

DNSServer dnsServer;
WebServer httpServer(HTTP_PORT);
WebSocketsServer wsServer(WS_PORT);
Preferences prefs;
TinyGPSPlus gps;

portMUX_TYPE stateMux = portMUX_INITIALIZER_UNLOCKED;

struct NetState {
  bool apActive = false;
  bool staConnecting = false;
  bool wasStaConnected = false;
  bool internetOnline = false;
  unsigned long internetLatencyMs = 0;
  bool cloudSynced = false;
  int cloudHttpCode = 0;
  bool ntpConfigured = false;
  String savedSsid = "";
  String savedPass = "";
  String pendingSsid = "";
  String pendingPass = "";
  bool pendingConnectRequest = false;
  unsigned long connectStartedMs = 0;
  unsigned long lastReconnectAttemptMs = 0;
} netState;

struct PulseState {
  int bpm = 0;
  int baseline = 0;
  int rawAdc = 0;
  float fastAvg = 0.0f;
  float dcAvg = 0.0f;
  float acPeak = 0.0f;
  bool initialized = false;
  bool inPulse = false;
  bool abnormal = false;
  unsigned long lastSampleMs = 0;
  unsigned long lastBeatMs = 0;
  unsigned long fingerSinceMs = 0;
  unsigned long abnormalSinceMs = 0;
  unsigned long lastBaselineTickMs = 0;
  unsigned long ibiBuf[5] = {0, 0, 0, 0, 0};
  uint8_t ibiCount = 0;
  uint8_t ibiWriteIdx = 0;
} pulse;

struct GpsState {
  bool hasFix = false;
  bool live = false;
  double lat = 0.0;
  double lng = 0.0;
  uint32_t satellites = 0;
  uint64_t lastFixEpoch = 0;
  String lastFixIso = "";
  unsigned long lastLiveUpdateMs = 0;
  unsigned long lastSavedMs = 0;
  double lastSavedLat = 0.0;
  double lastSavedLng = 0.0;
} gpsState;

struct SosState {
  bool active = false;
  String reason = "";
  String pendingMacroDroidMsg = "";
  unsigned long lastMacroDroidTryMs = 0;
} sos;

// Debounced push-button state machine (GPIO 4)
struct ButtonState {
  bool lastRaw = HIGH;
  bool stableState = HIGH;
  unsigned long lastChangeMs = 0;
} sosBtn;

enum RemoteCmd : uint8_t { CMD_NONE = 0, CMD_SOS_START = 1, CMD_SOS_STOP = 2 };
volatile RemoteCmd pendingRemoteCmd = CMD_NONE;
volatile bool cloudSyncRequested = false;

bool buzzerActiveHigh = DEFAULT_BUZZER_ACTIVE_HIGH;
bool buzzerOutputState = false;
String cachedScanNetworksJson = "[]";
bool asyncScanInProgress = false;

String serialRxBuffer;
unsigned long lastTelemetryMs = 0;
unsigned long bootBtnDownSince = 0;

void applyBuzzerOutput(bool on, bool forceWrite = false) {
  if (!forceWrite && buzzerOutputState == on) return;
  buzzerOutputState = on;
#if ACTIVE_BUZZER
  const uint8_t activeLevel = buzzerActiveHigh ? HIGH : LOW;
  const uint8_t idleLevel = buzzerActiveHigh ? LOW : HIGH;
  digitalWrite(BUZZER_PIN, on ? activeLevel : idleLevel);
#else
  if (on) {
    tone(BUZZER_PIN, 2700);
  } else {
    noTone(BUZZER_PIN);
  }
#endif
}

/**
 * Non-blocking "beep-beep" pattern while SOS is active.
 */
void updateBuzzerPattern() {
  if (!sos.active) {
    applyBuzzerOutput(false);
    return;
  }
  const unsigned long phase = millis() % 1000;
  const bool on = (phase < 160) || (phase >= 280 && phase < 440);
  applyBuzzerOutput(on);
}

void loadConfigFromNvs() {
  prefs.begin("cfg", true);
  buzzerActiveHigh = prefs.getBool("buzzHigh", DEFAULT_BUZZER_ACTIVE_HIGH);
  prefs.end();
}

void saveBuzzerPolarity(bool activeHigh) {
  buzzerActiveHigh = activeHigh;
  prefs.begin("cfg", false);
  prefs.putBool("buzzHigh", activeHigh);
  prefs.end();
  applyBuzzerOutput(buzzerOutputState, true);
}

uint64_t getCurrentUnixEpoch() {
  time_t nowSec = time(nullptr);
  if (nowSec >= 1700000000) {
    return static_cast<uint64_t>(nowSec);
  }
  if (gps.date.isValid() && gps.time.isValid() && gps.date.year() >= 2024) {
    struct tm t = {};
    t.tm_year = gps.date.year() - 1900;
    t.tm_mon = gps.date.month() - 1;
    t.tm_mday = gps.date.day();
    t.tm_hour = gps.time.hour();
    t.tm_min = gps.time.minute();
    t.tm_sec = gps.time.second();
    return static_cast<uint64_t>(mktime(&t));
  }
  return 0;
}

String formatIsoFromEpoch(uint64_t epoch) {
  if (epoch == 0) return "Saved (awaiting clock sync)";
  time_t t = static_cast<time_t>(epoch);
  struct tm tmUtc = {};
  gmtime_r(&t, &tmUtc);
  char buf[24];
  snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02dZ",
           tmUtc.tm_year + 1900, tmUtc.tm_mon + 1, tmUtc.tm_mday,
           tmUtc.tm_hour, tmUtc.tm_min, tmUtc.tm_sec);
  return String(buf);
}

void loadSavedGpsFix() {
  prefs.begin("gps", true);
  gpsState.hasFix = prefs.getBool("hasFix", false);
  if (gpsState.hasFix) {
    gpsState.lat = prefs.getDouble("lat", 0.0);
    gpsState.lng = prefs.getDouble("lng", 0.0);
    gpsState.satellites = prefs.getUInt("sats", 0);
    gpsState.lastFixEpoch = prefs.getULong64("epoch", 0);
    gpsState.lastFixIso = prefs.getString("iso", "");
    gpsState.lastSavedLat = gpsState.lat;
    gpsState.lastSavedLng = gpsState.lng;
  }
  prefs.end();
}

void saveGpsFixToNvs() {
  prefs.begin("gps", false);
  prefs.putBool("hasFix", true);
  prefs.putDouble("lat", gpsState.lat);
  prefs.putDouble("lng", gpsState.lng);
  prefs.putUInt("sats", gpsState.satellites);
  prefs.putULong64("epoch", gpsState.lastFixEpoch);
  prefs.putString("iso", gpsState.lastFixIso);
  prefs.end();
  gpsState.lastSavedMs = millis();
  gpsState.lastSavedLat = gpsState.lat;
  gpsState.lastSavedLng = gpsState.lng;
}

void readGPS() {
  while (Serial2.available() > 0) {
    gps.encode(static_cast<char>(Serial2.read()));
  }

  const unsigned long now = millis();
  if (gps.location.isValid() && gps.location.isUpdated()) {
    const double lat = gps.location.lat();
    const double lng = gps.location.lng();
    const uint32_t sats = gps.satellites.isValid() ? gps.satellites.value() : 0;
    const uint64_t epoch = getCurrentUnixEpoch();
    const String iso = formatIsoFromEpoch(epoch);

    portENTER_CRITICAL(&stateMux);
    gpsState.hasFix = true;
    gpsState.live = true;
    gpsState.lat = lat;
    gpsState.lng = lng;
    gpsState.satellites = sats;
    if (epoch > 0) {
      gpsState.lastFixEpoch = epoch;
      gpsState.lastFixIso = iso;
    } else if (gpsState.lastFixIso.isEmpty()) {
      gpsState.lastFixIso = "Live fix (clock syncing)";
    }
    gpsState.lastLiveUpdateMs = now;
    portEXIT_CRITICAL(&stateMux);

    const bool moved = (fabs(lat - gpsState.lastSavedLat) > 0.0001) ||
                       (fabs(lng - gpsState.lastSavedLng) > 0.0001);
    if (gpsState.lastSavedMs == 0 || moved || (now - gpsState.lastSavedMs >= 15000)) {
      saveGpsFixToNvs();
      cloudSyncRequested = true;
    }
  } else if (gpsState.live && (now - gpsState.lastLiveUpdateMs > 10000)) {
    portENTER_CRITICAL(&stateMux);
    gpsState.live = false;
    portEXIT_CRITICAL(&stateMux);
  }
}

void resetPulseTracking() {
  pulse.bpm = 0;
  pulse.ibiCount = 0;
  pulse.ibiWriteIdx = 0;
  pulse.fingerSinceMs = 0;
  pulse.abnormal = false;
  pulse.abnormalSinceMs = 0;
}

unsigned long computeMedianIbi(const unsigned long* buf, uint8_t count, unsigned long& minVal, unsigned long& maxVal) {
  unsigned long sorted[5];
  for (uint8_t i = 0; i < count; ++i) sorted[i] = buf[i];
  for (uint8_t i = 0; i < count; ++i) {
    for (uint8_t j = i + 1; j < count; ++j) {
      if (sorted[j] < sorted[i]) {
        unsigned long tmp = sorted[i];
        sorted[i] = sorted[j];
        sorted[j] = tmp;
      }
    }
  }
  minVal = sorted[0];
  maxVal = sorted[count - 1];
  return sorted[count / 2];
}

/**
 * 100 Hz AC-coupled PPG filter with hysteresis and 5-beat median IBI.
 * Eliminates dicrotic-notch double counting, DC drift, and floating-pin noise.
 */
void readPulse() {
  const unsigned long now = millis();
  if (now - pulse.lastSampleMs < 10) return;
  pulse.lastSampleMs = now;

  long sum = 0;
  for (int i = 0; i < 8; ++i) {
    sum += analogRead(PULSE_PIN);
  }
  const int raw = static_cast<int>(sum / 8);
  pulse.rawAdc = raw;

  if (!pulse.initialized) {
    pulse.fastAvg = static_cast<float>(raw);
    pulse.dcAvg = static_cast<float>(raw);
    pulse.initialized = true;
    return;
  }

  // Smooth fast PPG wave and track slow DC baseline
  pulse.fastAvg = (pulse.fastAvg * 0.72f) + (raw * 0.28f);
  pulse.dcAvg = (pulse.dcAvg * 0.97f) + (raw * 0.03f);
  const float ac = pulse.fastAvg - pulse.dcAvg;

  // Decay rolling peak slowly so threshold adapts smoothly to finger pressure
  pulse.acPeak *= 0.988f;
  if (ac > pulse.acPeak && ac < static_cast<float>(PULSE_MAX_AC_AMP)) {
    pulse.acPeak = (pulse.acPeak * 0.5f) + (ac * 0.5f);
  }

  const float trigHigh = max(static_cast<float>(PULSE_MIN_AC_AMP), pulse.acPeak * 0.55f);
  const float trigLow = max(8.0f, pulse.acPeak * 0.20f);

  // Reject motion spikes / unconnected railed signals
  if (ac > static_cast<float>(PULSE_MAX_AC_AMP) || ac < -static_cast<float>(PULSE_MAX_AC_AMP)) {
    pulse.inPulse = false;
    return;
  }

  if (!pulse.inPulse && ac > trigHigh && (now - pulse.lastBeatMs > 420)) {
    pulse.inPulse = true;
    const unsigned long gap = now - pulse.lastBeatMs;
    pulse.lastBeatMs = now;

    // Accept realistic human IBI (420ms..1400ms => 43..143 BPM)
    if (gap >= 420 && gap <= 1400) {
      pulse.ibiBuf[pulse.ibiWriteIdx] = gap;
      pulse.ibiWriteIdx = (pulse.ibiWriteIdx + 1) % 5;
      if (pulse.ibiCount < 5) pulse.ibiCount++;

      if (pulse.ibiCount >= 4) {
        unsigned long minIbi = 0;
        unsigned long maxIbi = 0;
        const unsigned long medIbi = computeMedianIbi(pulse.ibiBuf, pulse.ibiCount, minIbi, maxIbi);
        // Require consistent rhythm across recent beats before trusting BPM
        if (medIbi > 0 && (maxIbi - minIbi) <= (medIbi * 45 / 100)) {
          const int instantBpm = static_cast<int>(60000UL / medIbi);
          pulse.bpm = pulse.bpm ? (pulse.bpm * 3 + instantBpm) / 4 : instantBpm;
          if (pulse.fingerSinceMs == 0) pulse.fingerSinceMs = now;
        }
      }
    }
  } else if (pulse.inPulse && ac < trigLow) {
    pulse.inPulse = false;
  }

  if (now - pulse.lastBeatMs > 3000) {
    resetPulseTracking();
  }
}

String urlEncode(const String& s) {
  const char* hex = "0123456789ABCDEF";
  String out;
  for (size_t i = 0; i < s.length(); ++i) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    if (isalnum(c)) {
      out += static_cast<char>(c);
    } else {
      out += '%';
      out += hex[c >> 4];
      out += hex[c & 15];
    }
  }
  return out;
}

bool sendMacroDroidSms(const String& text) {
  if (WiFi.status() != WL_CONNECTED) return false;
  WiFiClient client;
  HTTPClient http;
  http.setTimeout(1500);
  const String url = "http://" + WiFi.gatewayIP().toString() + ":8080/sos?msg=" + urlEncode(text);
  if (!http.begin(client, url)) return false;
  const int code = http.GET();
  http.end();
  return code == 200;
}

String buildStateJson(const char* eventName = "net_state") {
  portENTER_CRITICAL(&stateMux);
  const bool sosActiveSnap = sos.active;
  const String sosReasonSnap = sos.reason;
  const int bpmSnap = pulse.bpm;
  const int baseSnap = pulse.baseline;
  const bool abnSnap = pulse.abnormal;
  const bool hasFixSnap = gpsState.hasFix;
  const bool liveSnap = gpsState.live;
  const double latSnap = gpsState.lat;
  const double lngSnap = gpsState.lng;
  const uint32_t satsSnap = gpsState.satellites;
  const uint64_t epochSnap = gpsState.lastFixEpoch;
  const String isoSnap = gpsState.lastFixIso;
  const bool apActiveSnap = netState.apActive;
  const bool staConnSnap = netState.staConnecting;
  const bool inetSnap = netState.internetOnline;
  const unsigned long latMsSnap = netState.internetLatencyMs;
  const bool cloudSnap = netState.cloudSynced;
  const int cloudCodeSnap = netState.cloudHttpCode;
  portEXIT_CRITICAL(&stateMux);

  JsonDocument doc;
  doc["event"] = eventName;
  doc["device"] = "ESP32-WROOM-32";
  doc["online"] = (WiFi.status() == WL_CONNECTED && inetSnap);
  doc["uptimeMs"] = millis();
  doc["sosActive"] = sosActiveSnap;
  doc["sosReason"] = sosReasonSnap;
  doc["buzzerActiveHigh"] = buzzerActiveHigh;

  JsonObject pObj = doc["pulse"].to<JsonObject>();
  pObj["bpm"] = bpmSnap;
  pObj["baseline"] = baseSnap;
  pObj["rawAdc"] = pulse.rawAdc;
  pObj["fingerDetected"] = (bpmSnap > 0);
  pObj["abnormal"] = abnSnap;

  JsonObject gObj = doc["gps"].to<JsonObject>();
  gObj["hasFix"] = hasFixSnap;
  gObj["live"] = liveSnap;
  gObj["lat"] = latSnap;
  gObj["lng"] = lngSnap;
  gObj["satellites"] = satsSnap;
  gObj["lastFixEpoch"] = epochSnap;
  gObj["lastFixIso"] = isoSnap;

  JsonObject wifi = doc["wifi"].to<JsonObject>();
  wifi["mode"] = (WiFi.getMode() == WIFI_STA) ? "STA" : "AP_STA";
  wifi["apActive"] = apActiveSnap;
  wifi["apSsid"] = AP_SSID;
  wifi["apIp"] = apActiveSnap ? WiFi.softAPIP().toString() : "";
  wifi["staConnected"] = (WiFi.status() == WL_CONNECTED);
  wifi["staConnecting"] = staConnSnap;
  wifi["hasSavedWifi"] = !netState.savedSsid.isEmpty();
  wifi["savedSsid"] = netState.savedSsid;
  wifi["staSsid"] = (WiFi.status() == WL_CONNECTED) ? WiFi.SSID() : "";
  wifi["staIp"] = (WiFi.status() == WL_CONNECTED) ? WiFi.localIP().toString() : "";
  wifi["rssi"] = (WiFi.status() == WL_CONNECTED) ? WiFi.RSSI() : 0;
  wifi["mdns"] = String(MDNS_HOSTNAME) + ".local";

  JsonObject inet = doc["internet"].to<JsonObject>();
  inet["online"] = inetSnap;
  inet["latencyMs"] = latMsSnap;
  inet["cloudSynced"] = cloudSnap;
  inet["cloudHttpCode"] = cloudCodeSnap;

  String out;
  serializeJson(doc, out);
  return out;
}

void broadcastLocalState(const char* eventName = "net_state") {
  String payload = buildStateJson(eventName);
  wsServer.broadcastTXT(payload);
  Serial.println(payload);
}

void triggerSos(const String& reason) {
  portENTER_CRITICAL(&stateMux);
  sos.active = true;
  sos.reason = reason;
  portEXIT_CRITICAL(&stateMux);

  digitalWrite(LED_ALERT_PIN, HIGH);
  digitalWrite(LED_OK_PIN, LOW);
  updateBuzzerPattern();

  String sms = "EMERGENCY! I need help. Reason: " + reason;
  if (gpsState.hasFix) {
    sms += " Location: https://maps.google.com/?q=" + String(gpsState.lat, 6) + "," + String(gpsState.lng, 6);
    if (!gpsState.live) sms += " (last known)";
  } else {
    sms += " Location: GPS not fixed yet.";
  }
  sos.pendingMacroDroidMsg = sms;
  sos.lastMacroDroidTryMs = 0;  // Send via non-blocking retry loop

  cloudSyncRequested = true;
  broadcastLocalState("sos_started");
}

void stopSos() {
  portENTER_CRITICAL(&stateMux);
  sos.active = false;
  sos.reason = "";
  pulse.abnormal = false;
  pulse.abnormalSinceMs = 0;
  pulse.baseline = 0;
  portEXIT_CRITICAL(&stateMux);

  sos.pendingMacroDroidMsg = "";
  applyBuzzerOutput(false, true);
  digitalWrite(LED_ALERT_PIN, LOW);
  digitalWrite(LED_OK_PIN, HIGH);

  cloudSyncRequested = true;
  broadcastLocalState("sos_stopped");
}

void sendCorsHeaders() {
  httpServer.sendHeader("Access-Control-Allow-Origin", "*");
  httpServer.sendHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
  httpServer.sendHeader("Access-Control-Allow-Headers", "Content-Type");
}

void runInternetCheckOnWorker() {
  if (WiFi.status() != WL_CONNECTED) {
    portENTER_CRITICAL(&stateMux);
    netState.internetOnline = false;
    netState.internetLatencyMs = 0;
    portEXIT_CRITICAL(&stateMux);
    return;
  }

  if (!netState.ntpConfigured) {
    configTime(0, 0, "pool.ntp.org", "time.nist.gov");
    netState.ntpConfigured = true;
  }

  WiFiClient client;
  const unsigned long startMs = millis();
  if (!client.connect(INTERNET_TEST_HOST, INTERNET_TEST_PORT, 3000)) {
    portENTER_CRITICAL(&stateMux);
    netState.internetOnline = false;
    netState.internetLatencyMs = 0;
    portEXIT_CRITICAL(&stateMux);
    return;
  }

  client.printf("HEAD %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n",
                INTERNET_TEST_PATH, INTERNET_TEST_HOST);
  unsigned long waitStart = millis();
  while (client.connected() && !client.available() && millis() - waitStart < 2500) {
    vTaskDelay(pdMS_TO_TICKS(10));
  }
  const bool ok = client.available() > 0;
  const unsigned long lat = ok ? (millis() - startMs) : 0;
  client.stop();

  portENTER_CRITICAL(&stateMux);
  netState.internetOnline = ok;
  netState.internetLatencyMs = lat;
  portEXIT_CRITICAL(&stateMux);
}

String buildCloudTelemetryPayload(bool onlineFlag) {
  portENTER_CRITICAL(&stateMux);
  const bool sosActiveSnap = sos.active;
  const String sosReasonSnap = sos.reason;
  const int bpmSnap = pulse.bpm;
  const int baseSnap = pulse.baseline;
  const bool abnSnap = pulse.abnormal;
  const bool hasFixSnap = gpsState.hasFix;
  const bool liveSnap = gpsState.live;
  const double latSnap = gpsState.lat;
  const double lngSnap = gpsState.lng;
  const uint32_t satsSnap = gpsState.satellites;
  const uint64_t epochSnap = gpsState.lastFixEpoch;
  const String isoSnap = gpsState.lastFixIso;
  const unsigned long latMsSnap = netState.internetLatencyMs;
  portEXIT_CRITICAL(&stateMux);

  JsonDocument doc;
  doc["device"] = "ESP32-WROOM-32";
  doc["online"] = onlineFlag;
  doc["ssid"] = WiFi.SSID();
  doc["rssi"] = WiFi.RSSI();
  doc["latencyMs"] = latMsSnap;
  doc["uptimeMs"] = millis();
  doc["sosActive"] = sosActiveSnap;
  doc["sosReason"] = sosReasonSnap;

  JsonObject pObj = doc["pulse"].to<JsonObject>();
  pObj["bpm"] = bpmSnap;
  pObj["baseline"] = baseSnap;
  pObj["rawAdc"] = pulse.rawAdc;
  pObj["fingerDetected"] = (bpmSnap > 0);
  pObj["abnormal"] = abnSnap;

  JsonObject gObj = doc["gps"].to<JsonObject>();
  gObj["hasFix"] = hasFixSnap;
  gObj["live"] = liveSnap;
  gObj["lat"] = latSnap;
  gObj["lng"] = lngSnap;
  gObj["satellites"] = satsSnap;
  gObj["lastFixEpoch"] = epochSnap;
  gObj["lastFixIso"] = isoSnap;

  String body;
  serializeJson(doc, body);
  return body;
}

bool postCloudHeartbeat(WiFiClientSecure& sharedClient, bool onlineFlag = true) {
  if (WiFi.status() != WL_CONNECTED) return false;

  HTTPClient https;
  https.setReuse(true);
  https.setTimeout(4000);

  if (!https.begin(sharedClient, CLOUD_HEARTBEAT_URL)) {
    portENTER_CRITICAL(&stateMux);
    netState.cloudHttpCode = -1;
    netState.cloudSynced = false;
    portEXIT_CRITICAL(&stateMux);
    return false;
  }

  https.addHeader("Content-Type", "text/plain");
  const int code = https.POST(buildCloudTelemetryPayload(onlineFlag));
  https.end();

  portENTER_CRITICAL(&stateMux);
  netState.cloudHttpCode = code;
  netState.cloudSynced = (code >= 200 && code < 300);
  portEXIT_CRITICAL(&stateMux);
  return (code >= 200 && code < 300);
}

void pollCloudCommands(WiFiClientSecure& sharedClient,
                       String& lastProcessedCmdId,
                       bool& baselineCaptured,
                       uint64_t cmdStartEpoch) {
  HTTPClient https;
  https.setReuse(true);
  https.setTimeout(3500);

  String url = String("https://") + CLOUD_CMD_HOST + "/" + CLOUD_CMD_TOPIC + "/json?poll=1&since=";
  if (!baselineCaptured) {
    url += "30s";
  } else if (!lastProcessedCmdId.isEmpty()) {
    url += lastProcessedCmdId;
  } else {
    url += "15s";
  }

  if (!https.begin(sharedClient, url)) return;
  const int code = https.GET();
  if (code == HTTP_CODE_OK) {
    String body = https.getString();
    int start = 0;
    while (start < static_cast<int>(body.length())) {
      int nl = body.indexOf('\n', start);
      if (nl < 0) nl = body.length();
      String line = body.substring(start, nl);
      line.trim();
      start = nl + 1;

      if (!line.startsWith("{")) continue;
      JsonDocument env;
      if (deserializeJson(env, line)) continue;

      const char* evt = env["event"] | "";
      const char* msgId = env["id"] | "";
      if (strcmp(evt, "message") != 0 || strlen(msgId) == 0) continue;

      if (!baselineCaptured) {
        lastProcessedCmdId = msgId;
        continue;
      }
      if (lastProcessedCmdId == msgId) continue;

      const uint64_t msgEpoch = env["time"] | 0ULL;
      if (cmdStartEpoch > 0 && msgEpoch > 0 && msgEpoch + 2 < cmdStartEpoch) {
        lastProcessedCmdId = msgId;
        continue;
      }

      lastProcessedCmdId = msgId;
      String inner = env["message"] | "";
      JsonDocument cmdDoc;
      if (!deserializeJson(cmdDoc, inner)) {
        String cmd = cmdDoc["cmd"] | "";
        if (cmd == "sos_start") {
          pendingRemoteCmd = CMD_SOS_START;
        } else if (cmd == "sos_stop") {
          pendingRemoteCmd = CMD_SOS_STOP;
        }
      }
    }
    baselineCaptured = true;
  }
  https.end();
}

/**
 * Core 0 FreeRTOS Task: uses a single reused WiFiClientSecure + HTTPClient
 * (proper Transfer-Encoding: chunked handling, minimal TLS RAM) to check Internet,
 * poll GitHub Page SOS commands every ~1.2s, and push live heartbeats.
 */
void cloudWorkerTask(void* /*param*/) {
  WiFiClientSecure sharedClient;
  sharedClient.setInsecure();
  String lastProcessedCmdId = "";
  bool baselineCaptured = false;
  uint64_t cmdStartEpoch = 0;
  unsigned long lastInetCheckMs = 0;
  unsigned long lastCmdPollMs = 0;
  unsigned long lastBeatMs = 0;

  for (;;) {
    if (WiFi.status() != WL_CONNECTED) {
      sharedClient.stop();
      portENTER_CRITICAL(&stateMux);
      netState.internetOnline = false;
      netState.internetLatencyMs = 0;
      netState.cloudSynced = false;
      portEXIT_CRITICAL(&stateMux);
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }

    const unsigned long now = millis();
    if (lastInetCheckMs == 0 || cloudSyncRequested || (now - lastInetCheckMs >= INTERNET_CHECK_MS)) {
      lastInetCheckMs = now;
      runInternetCheckOnWorker();
      if (netState.internetOnline && cmdStartEpoch == 0) {
        time_t t = time(nullptr);
        if (t >= 1700000000) cmdStartEpoch = static_cast<uint64_t>(t);
      }
    }

    if (!netState.internetOnline) {
      sharedClient.stop();
      vTaskDelay(pdMS_TO_TICKS(1000));
      continue;
    }

    if (now - lastCmdPollMs >= 1200) {
      lastCmdPollMs = now;
      pollCloudCommands(sharedClient, lastProcessedCmdId, baselineCaptured, cmdStartEpoch);
    }

    if (cloudSyncRequested || lastBeatMs == 0 || (now - lastBeatMs >= CLOUD_HEARTBEAT_MS)) {
      cloudSyncRequested = false;
      lastBeatMs = now;
      postCloudHeartbeat(sharedClient, true);
    }

    vTaskDelay(pdMS_TO_TICKS(100));
  }
}

void triggerAsyncWifiScan() {
  if (asyncScanInProgress) return;
  WiFi.scanDelete();
  if (WiFi.scanNetworks(true, false) == WIFI_SCAN_RUNNING) {
    asyncScanInProgress = true;
  }
}

void updateAsyncWifiScanCache() {
  if (!asyncScanInProgress) return;
  const int count = WiFi.scanComplete();
  if (count == WIFI_SCAN_RUNNING) return;

  asyncScanInProgress = false;
  if (count < 0) {
    WiFi.scanDelete();
    return;
  }

  JsonDocument doc;
  JsonArray arr = doc.to<JsonArray>();
  for (int i = 0; i < count; ++i) {
    String ssid = WiFi.SSID(i);
    if (ssid.isEmpty()) continue;
    bool duplicate = false;
    for (JsonObject existing : arr) {
      if (existing["ssid"] == ssid) {
        if (WiFi.RSSI(i) > existing["rssi"].as<int>()) existing["rssi"] = WiFi.RSSI(i);
        duplicate = true;
        break;
      }
    }
    if (duplicate) continue;
    JsonObject net = arr.add<JsonObject>();
    net["ssid"] = ssid;
    net["rssi"] = WiFi.RSSI(i);
    net["open"] = (WiFi.encryptionType(i) == WIFI_AUTH_OPEN);
  }
  WiFi.scanDelete();
  serializeJson(doc, cachedScanNetworksJson);
}

void startCaptivePortalAp() {
  if (!netState.apActive) {
    WiFi.mode(WIFI_AP_STA);
    WiFi.softAP(AP_SSID);
    delay(100);
    dnsServer.start(DNS_PORT, "*", WiFi.softAPIP());
    netState.apActive = true;
  }
  triggerAsyncWifiScan();
}

void stopCaptivePortalAp() {
  if (!netState.apActive) return;
  dnsServer.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  netState.apActive = false;
}

void startStationConnectNonBlocking(const String& ssid, const String& password) {
  netState.pendingSsid = ssid;
  netState.pendingPass = password;
  netState.pendingConnectRequest = true;
}

void processPendingWifiConnect() {
  if (netState.pendingConnectRequest) {
    netState.pendingConnectRequest = false;
    netState.staConnecting = true;
    netState.connectStartedMs = millis();
    netState.lastReconnectAttemptMs = millis();
    WiFi.setSleep(false);
    WiFi.setAutoReconnect(true);
    WiFi.begin(netState.pendingSsid.c_str(), netState.pendingPass.c_str());
    return;
  }

  if (!netState.staConnecting) return;

  if (WiFi.status() == WL_CONNECTED) {
    netState.staConnecting = false;
    netState.wasStaConnected = true;
    digitalWrite(STATUS_LED_PIN, HIGH);
    MDNS.begin(MDNS_HOSTNAME);
    cloudSyncRequested = true;
    broadcastLocalState("wifi_connected");
    return;
  }

  if (millis() - netState.connectStartedMs >= WIFI_CONNECT_TIMEOUT_MS) {
    netState.staConnecting = false;
    digitalWrite(STATUS_LED_PIN, LOW);
    broadcastLocalState("wifi_failed");
  }
}

/**
 * Automatically reconnects to saved Wi-Fi whenever a drop/router reboot occurs.
 */
void maintainWifiConnection() {
  const bool isConnected = (WiFi.status() == WL_CONNECTED);
  if (isConnected) {
    if (!netState.wasStaConnected) {
      netState.wasStaConnected = true;
      netState.staConnecting = false;
      digitalWrite(STATUS_LED_PIN, HIGH);
      MDNS.begin(MDNS_HOSTNAME);
      cloudSyncRequested = true;
      broadcastLocalState("wifi_reconnected");
    }
    return;
  }

  if (netState.wasStaConnected) {
    netState.wasStaConnected = false;
    digitalWrite(STATUS_LED_PIN, LOW);
    broadcastLocalState("wifi_lost");
  }

  if (!netState.staConnecting && !netState.pendingConnectRequest && !netState.savedSsid.isEmpty()) {
    const unsigned long now = millis();
    if (now - netState.lastReconnectAttemptMs >= WIFI_RECONNECT_INTERVAL_MS) {
      netState.lastReconnectAttemptMs = now;
      startStationConnectNonBlocking(netState.savedSsid, netState.savedPass);
    }
  }
}

void initWifiOnBoot() {
  WiFi.persistent(false);
  WiFi.setAutoReconnect(true);

  prefs.begin("wifi", true);
  netState.savedSsid = prefs.getString("ssid", "");
  netState.savedPass = prefs.getString("pass", "");
  prefs.end();

  if (!netState.savedSsid.isEmpty()) {
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);
    WiFi.begin(netState.savedSsid.c_str(), netState.savedPass.c_str());
    netState.lastReconnectAttemptMs = millis();
    const unsigned long startAttempt = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - startAttempt < WIFI_CONNECT_TIMEOUT_MS) {
      delay(100);
    }
    if (WiFi.status() == WL_CONNECTED) {
      netState.wasStaConnected = true;
      digitalWrite(STATUS_LED_PIN, HIGH);
      MDNS.begin(MDNS_HOSTNAME);
      netState.apActive = false;
      cloudSyncRequested = true;
      return;
    }
  }
  startCaptivePortalAp();
  MDNS.begin(MDNS_HOSTNAME);
}

bool handleCommandJson(const String& rawJson, String& errorOut) {
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, rawJson);
  if (err) {
    errorOut = String("Invalid JSON: ") + err.c_str();
    return false;
  }

  String cmd = doc["cmd"] | doc["action"] | "";
  if (cmd == "get_state" || cmd == "ping") {
    broadcastLocalState("net_state");
    return true;
  }
  if (cmd == "sos_start") {
    triggerSos(doc["reason"] | "Web SOS triggered");
    return true;
  }
  if (cmd == "sos_stop") {
    stopSos();
    return true;
  }
  if (cmd == "internet_check") {
    cloudSyncRequested = true;
    broadcastLocalState("internet_check_queued");
    return true;
  }
  if (cmd == "disable_ap") {
    if (WiFi.status() != WL_CONNECTED) {
      errorOut = "Connect to Wi-Fi before disabling setup AP";
      return false;
    }
    stopCaptivePortalAp();
    broadcastLocalState("ap_disabled");
    return true;
  }
  if (cmd == "forget_wifi") {
    prefs.begin("wifi", false);
    prefs.clear();
    prefs.end();
    netState.savedSsid = "";
    netState.savedPass = "";
    netState.wasStaConnected = false;
    WiFi.disconnect(true, true);
    portENTER_CRITICAL(&stateMux);
    netState.internetOnline = false;
    netState.internetLatencyMs = 0;
    netState.cloudSynced = false;
    portEXIT_CRITICAL(&stateMux);
    digitalWrite(STATUS_LED_PIN, LOW);
    startCaptivePortalAp();
    broadcastLocalState("wifi_forgotten");
    return true;
  }
  if (cmd == "reconnect_wifi") {
    if (netState.savedSsid.isEmpty()) {
      errorOut = "No saved Wi-Fi credentials";
      return false;
    }
    startStationConnectNonBlocking(netState.savedSsid, netState.savedPass);
    return true;
  }
  if (cmd == "set_wifi" || doc["ssid"].is<const char*>()) {
    String ssid = doc["ssid"] | "";
    String pass = doc["password"] | "";
    if (ssid.isEmpty()) {
      errorOut = "SSID cannot be empty";
      return false;
    }
    prefs.begin("wifi", false);
    prefs.putString("ssid", ssid);
    prefs.putString("pass", pass);
    prefs.end();
    netState.savedSsid = ssid;
    netState.savedPass = pass;
    startStationConnectNonBlocking(ssid, pass);
    return true;
  }

  errorOut = "Unknown command";
  return false;
}

String stripPortFromHost(String host) {
  int colonIdx = host.indexOf(':');
  if (colonIdx > 0) host = host.substring(0, colonIdx);
  host.toLowerCase();
  return host;
}

void servePortalPage() {
  sendCorsHeaders();
  httpServer.sendHeader("Cache-Control", "no-store, no-cache, must-revalidate");
  httpServer.send_P(200, "text/html", PORTAL_HTML);
}

void handleCaptiveRedirect() {
  const String host = stripPortFromHost(httpServer.hostHeader());
  const String apIp = WiFi.softAPIP().toString();
  const String staIp = (WiFi.status() == WL_CONNECTED) ? WiFi.localIP().toString() : "";
  const String mdnsHost = String(MDNS_HOSTNAME) + ".local";

  if (!netState.apActive || host == apIp || (!staIp.isEmpty() && host == staIp) || host == mdnsHost) {
    servePortalPage();
    return;
  }

  httpServer.sendHeader("Cache-Control", "no-store, no-cache, must-revalidate");
  httpServer.sendHeader("Location", String("http://") + apIp + "/", true);
  httpServer.send(302, "text/plain", "");
}

void setupHttpServer() {
  httpServer.on("/", HTTP_GET, servePortalPage);
  httpServer.on("/favicon.ico", HTTP_GET, []() { httpServer.send(204); });

  // Standard OS Captive Portal probes (Android, iOS/macOS, Windows)
  httpServer.on("/generate_204", HTTP_GET, handleCaptiveRedirect);
  httpServer.on("/gen_204", HTTP_GET, handleCaptiveRedirect);
  httpServer.on("/hotspot-detect.html", HTTP_GET, handleCaptiveRedirect);
  httpServer.on("/library/test/success.html", HTTP_GET, handleCaptiveRedirect);
  httpServer.on("/ncsi.txt", HTTP_GET, handleCaptiveRedirect);
  httpServer.on("/connecttest.txt", HTTP_GET, handleCaptiveRedirect);
  httpServer.on("/success.txt", HTTP_GET, handleCaptiveRedirect);
  httpServer.on("/canonical.html", HTTP_GET, handleCaptiveRedirect);
  httpServer.on("/redirect", HTTP_GET, handleCaptiveRedirect);
  httpServer.onNotFound(handleCaptiveRedirect);

  httpServer.on("/api/status", HTTP_OPTIONS, []() { sendCorsHeaders(); httpServer.send(204); });
  httpServer.on("/api/status", HTTP_GET, []() {
    sendCorsHeaders();
    httpServer.send(200, "application/json", buildStateJson("net_state"));
  });

  httpServer.on("/api/scan", HTTP_OPTIONS, []() { sendCorsHeaders(); httpServer.send(204); });
  httpServer.on("/api/scan", HTTP_GET, []() {
    sendCorsHeaders();
    if (httpServer.hasArg("refresh") || (!asyncScanInProgress && cachedScanNetworksJson == "[]")) {
      triggerAsyncWifiScan();
    }
    updateAsyncWifiScanCache();
    String out = "{\"scanning\":";
    out += asyncScanInProgress ? "true" : "false";
    out += ",\"networks\":" + cachedScanNetworksJson + "}";
    httpServer.send(200, "application/json", out);
  });

  httpServer.on("/api/internet", HTTP_OPTIONS, []() { sendCorsHeaders(); httpServer.send(204); });
  httpServer.on("/api/internet", HTTP_GET, []() {
    sendCorsHeaders();
    cloudSyncRequested = true;
    httpServer.send(200, "application/json", buildStateJson("internet_checked"));
  });

  httpServer.on("/api/buzzer/polarity", HTTP_OPTIONS, []() { sendCorsHeaders(); httpServer.send(204); });
  httpServer.on("/api/buzzer/polarity", HTTP_POST, []() {
    sendCorsHeaders();
    saveBuzzerPolarity(!buzzerActiveHigh);
    httpServer.send(200, "application/json", buildStateJson("buzzer_polarity_updated"));
  });

  httpServer.on("/api/sos", HTTP_OPTIONS, []() { sendCorsHeaders(); httpServer.send(204); });
  httpServer.on("/api/sos", HTTP_POST, []() {
    sendCorsHeaders();
    JsonDocument doc;
    if (deserializeJson(doc, httpServer.arg("plain"))) {
      httpServer.send(400, "application/json", "{\"ok\":false,\"error\":\"Invalid JSON\"}");
      return;
    }
    bool active = doc["active"] | false;
    if (active) {
      triggerSos(doc["reason"] | "Local Portal SOS");
    } else {
      stopSos();
    }
    httpServer.send(200, "application/json", buildStateJson("sos_updated"));
  });

  httpServer.on("/api/wifi", HTTP_OPTIONS, []() { sendCorsHeaders(); httpServer.send(204); });
  httpServer.on("/api/wifi", HTTP_POST, []() {
    sendCorsHeaders();
    JsonDocument doc;
    if (deserializeJson(doc, httpServer.arg("plain"))) {
      httpServer.send(400, "application/json", "{\"ok\":false,\"error\":\"Invalid JSON\"}");
      return;
    }
    doc["cmd"] = "set_wifi";
    String rewritten;
    serializeJson(doc, rewritten);
    String err;
    if (handleCommandJson(rewritten, err)) {
      // Respond FIRST while AP radio is undisturbed, then loop() initiates STA connect
      httpServer.send(200, "application/json", buildStateJson("wifi_connecting"));
    } else {
      httpServer.send(400, "application/json", "{\"ok\":false,\"error\":\"" + err + "\"}");
    }
  });

  httpServer.on("/api/wifi/reconnect", HTTP_OPTIONS, []() { sendCorsHeaders(); httpServer.send(204); });
  httpServer.on("/api/wifi/reconnect", HTTP_POST, []() {
    sendCorsHeaders();
    String err;
    if (handleCommandJson("{\"cmd\":\"reconnect_wifi\"}", err)) {
      httpServer.send(200, "application/json", buildStateJson("wifi_reconnecting"));
    } else {
      httpServer.send(400, "application/json", "{\"ok\":false,\"error\":\"" + err + "\"}");
    }
  });

  httpServer.on("/api/wifi/forget", HTTP_OPTIONS, []() { sendCorsHeaders(); httpServer.send(204); });
  httpServer.on("/api/wifi/forget", HTTP_POST, []() {
    sendCorsHeaders();
    String err;
    handleCommandJson("{\"cmd\":\"forget_wifi\"}", err);
    httpServer.send(200, "application/json", buildStateJson("wifi_forgotten"));
  });

  httpServer.on("/api/ap/off", HTTP_OPTIONS, []() { sendCorsHeaders(); httpServer.send(204); });
  httpServer.on("/api/ap/off", HTTP_POST, []() {
    sendCorsHeaders();
    String err;
    if (handleCommandJson("{\"cmd\":\"disable_ap\"}", err)) {
      httpServer.send(200, "application/json", buildStateJson("ap_disabled"));
    } else {
      httpServer.send(400, "application/json", "{\"ok\":false,\"error\":\"" + err + "\"}");
    }
  });

  httpServer.begin();
}

void onWebSocketEvent(uint8_t num, WStype_t type, uint8_t* payload, size_t length) {
  if (type == WStype_CONNECTED) {
    String state = buildStateJson("net_state");
    wsServer.sendTXT(num, state);
    return;
  }
  if (type == WStype_TEXT) {
    String msg;
    msg.reserve(length);
    for (size_t i = 0; i < length; ++i) msg += static_cast<char>(payload[i]);
    String err;
    handleCommandJson(msg, err);
  }
}

void pollSerialCommands() {
  while (Serial.available() > 0) {
    char c = static_cast<char>(Serial.read());
    if (c == '\r') continue;
    if (c == '\n') {
      serialRxBuffer.trim();
      if (serialRxBuffer.length() > 0) {
        String err;
        handleCommandJson(serialRxBuffer, err);
      }
      serialRxBuffer = "";
    } else if (serialRxBuffer.length() < 256) {
      serialRxBuffer += c;
    }
  }
}

/**
 * Single-press toggle on GPIO 4 with 80ms debounce & boot lockout to prevent EMI false triggers.
 */
void pollPhysicalButtons() {
  const unsigned long now = millis();
  if (now < BOOT_SAFETY_LOCKOUT_MS) {
    sosBtn.lastRaw = digitalRead(SOS_BUTTON_PIN);
    sosBtn.stableState = HIGH;
    sosBtn.lastChangeMs = now;
    return;
  }

  const bool raw = digitalRead(SOS_BUTTON_PIN);
  if (raw != sosBtn.lastRaw) {
    sosBtn.lastRaw = raw;
    sosBtn.lastChangeMs = now;
  } else if ((now - sosBtn.lastChangeMs >= BUTTON_DEBOUNCE_MS) && (raw != sosBtn.stableState)) {
    sosBtn.stableState = raw;
    // Trigger/stop ONLY on a clean debounced falling edge (HIGH -> LOW)
    if (sosBtn.stableState == LOW) {
      if (sos.active) {
        stopSos();
      } else if (pulse.abnormalSinceMs > 0) {
        pulse.abnormalSinceMs = 0;
        pulse.abnormal = false;
        pulse.baseline = 0;
      } else {
        triggerSos("SOS button pressed");
      }
    }
  }

  // BOOT button (GPIO 0) held 2s -> reopen Captive Portal AP
  if (digitalRead(BOOT_BUTTON_PIN) == LOW) {
    if (bootBtnDownSince == 0) {
      bootBtnDownSince = now;
    } else if (!netState.apActive && (now - bootBtnDownSince >= PORTAL_HOLD_MS)) {
      startCaptivePortalAp();
      broadcastLocalState("ap_enabled");
    }
  } else {
    bootBtnDownSince = 0;
  }
}

void evaluatePulseSafety() {
  if (sos.active) return;

  const unsigned long now = millis();
  const bool validFinger =
      (pulse.bpm > 0 && pulse.fingerSinceMs > 0 && (now - pulse.fingerSinceMs >= PULSE_SETTLE_MS));
  const bool abnormalNow =
      validFinger &&
      (pulse.bpm > PULSE_HIGH_BPM || pulse.bpm < PULSE_LOW_BPM ||
       (pulse.baseline > 0 && (pulse.bpm - pulse.baseline > PULSE_JUMP_BPM)));

  pulse.abnormal = abnormalNow;

  if (!abnormalNow) {
    pulse.abnormalSinceMs = 0;
    if (pulse.bpm > 0 && (now - pulse.lastBaselineTickMs >= 1000)) {
      pulse.lastBaselineTickMs = now;
      pulse.baseline = pulse.baseline ? (pulse.baseline * 19 + pulse.bpm) / 20 : pulse.bpm;
    }
    return;
  }

  if (pulse.abnormalSinceMs == 0) {
    pulse.abnormalSinceMs = now;
  } else if (now - pulse.abnormalSinceMs >= PULSE_ABNORMAL_HOLD_MS) {
    pulse.abnormalSinceMs = 0;
    triggerSos("Abnormal heart rate " + String(pulse.bpm) + " BPM");
  }
}

}  // namespace

void setup() {
  loadConfigFromNvs();

  pinMode(SOS_BUTTON_PIN, INPUT_PULLUP);
  pinMode(BOOT_BUTTON_PIN, INPUT_PULLUP);
  pinMode(BUZZER_PIN, OUTPUT);
  pinMode(LED_OK_PIN, OUTPUT);
  pinMode(LED_ALERT_PIN, OUTPUT);
  pinMode(STATUS_LED_PIN, OUTPUT);

  // Force explicit OFF level immediately so buzzer never floats/stays on at boot
  applyBuzzerOutput(false, true);
  digitalWrite(LED_OK_PIN, HIGH);
  digitalWrite(LED_ALERT_PIN, LOW);
  digitalWrite(STATUS_LED_PIN, LOW);

  Serial.begin(115200);
  Serial2.begin(GPS_BAUD, SERIAL_8N1, GPS_RX_PIN, GPS_TX_PIN);
  delay(100);

  loadSavedGpsFix();
  initWifiOnBoot();
  setupHttpServer();

  wsServer.begin();
  wsServer.onEvent(onWebSocketEvent);

  xTaskCreatePinnedToCore(cloudWorkerTask, "cloud_worker", 8192, nullptr, 1, nullptr, 0);

  broadcastLocalState("boot");
  lastTelemetryMs = millis();
}

void loop() {
  if (netState.apActive) {
    dnsServer.processNextRequest();
  }
  httpServer.handleClient();
  wsServer.loop();
  pollSerialCommands();
  updateAsyncWifiScanCache();
  processPendingWifiConnect();
  maintainWifiConnection();

  readGPS();
  readPulse();
  pollPhysicalButtons();
  evaluatePulseSafety();
  updateBuzzerPattern();

  if (pendingRemoteCmd == CMD_SOS_START) {
    pendingRemoteCmd = CMD_NONE;
    triggerSos("Remote SOS from GitHub Page");
  } else if (pendingRemoteCmd == CMD_SOS_STOP) {
    pendingRemoteCmd = CMD_NONE;
    stopSos();
  }

  if (sos.active && !sos.pendingMacroDroidMsg.isEmpty() &&
      (sos.lastMacroDroidTryMs == 0 || (millis() - sos.lastMacroDroidTryMs > 30000))) {
    sos.lastMacroDroidTryMs = millis();
    if (sendMacroDroidSms(sos.pendingMacroDroidMsg)) {
      sos.pendingMacroDroidMsg = "";
    }
  }

  if (millis() - lastTelemetryMs >= TELEMETRY_INTERVAL_MS) {
    lastTelemetryMs = millis();
    broadcastLocalState("heartbeat");
  }

  delay(5);
}
