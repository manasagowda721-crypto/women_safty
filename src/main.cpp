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

// Shared state protected by stateMux when accessed from Core 0 cloud task
portMUX_TYPE stateMux = portMUX_INITIALIZER_UNLOCKED;

struct NetState {
  bool apActive = false;
  bool internetOnline = false;
  unsigned long internetLatencyMs = 0;
  unsigned long lastInternetCheckMs = 0;
  bool cloudSynced = false;
  int cloudHttpCode = 0;
  bool ntpConfigured = false;
} netState;

struct PulseState {
  int bpm = 0;
  int baseline = 0;
  int sigMin = 4095;
  int sigMax = 0;
  int threshold = 2000;
  bool above = false;
  bool abnormal = false;
  unsigned long lastBeatMs = 0;
  unsigned long lastWindowMs = 0;
  unsigned long abnormalSinceMs = 0;
  unsigned long lastBaselineTickMs = 0;
} pulse;

struct GpsState {
  bool hasFix = false;
  bool live = false;
  double lat = 0.0;
  double lng = 0.0;
  uint32_t satellites = 0;
  uint64_t lastFixEpoch = 0;  // Unix seconds when fix was recorded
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
  unsigned long sosBtnDownSince = 0;
  bool sosBtnHandledHold = false;
} sos;

enum RemoteCmd : uint8_t { CMD_NONE = 0, CMD_SOS_START = 1, CMD_SOS_STOP = 2 };
volatile RemoteCmd pendingRemoteCmd = CMD_NONE;
volatile bool cloudSyncRequested = false;

String serialRxBuffer;
unsigned long lastTelemetryMs = 0;
unsigned long bootBtnDownSince = 0;
bool buzzerOutputState = false;

void buzz(bool on) {
  if (buzzerOutputState == on) return;
  buzzerOutputState = on;
#if ACTIVE_BUZZER
  digitalWrite(BUZZER_PIN, on ? HIGH : LOW);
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
    buzz(false);
    return;
  }
  const unsigned long phase = millis() % 1000;
  const bool on = (phase < 160) || (phase >= 280 && phase < 440);
  buzz(on);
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

void readPulse() {
  const int s = analogRead(PULSE_PIN);
  const unsigned long now = millis();

  pulse.sigMin = min(pulse.sigMin, s);
  pulse.sigMax = max(pulse.sigMax, s);

  if (now - pulse.lastWindowMs > 2000) {
    if (pulse.sigMax - pulse.sigMin > 100) {
      pulse.threshold = pulse.sigMin + (pulse.sigMax - pulse.sigMin) * 6 / 10;
    } else {
      pulse.bpm = 0;
      pulse.threshold = 4095;
    }
    pulse.sigMin = 4095;
    pulse.sigMax = 0;
    pulse.lastWindowMs = now;
  }

  if (!pulse.above && s > pulse.threshold && (now - pulse.lastBeatMs > 300)) {
    pulse.above = true;
    const unsigned long gap = now - pulse.lastBeatMs;
    pulse.lastBeatMs = now;
    if (gap < 1500) {
      const int instantBpm = static_cast<int>(60000 / gap);
      pulse.bpm = pulse.bpm ? (pulse.bpm * 3 + instantBpm) / 4 : instantBpm;
    }
  }
  if (s < pulse.threshold - 50) {
    pulse.above = false;
  }
  if (now - pulse.lastBeatMs > 3000) {
    pulse.bpm = 0;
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

  JsonObject pObj = doc["pulse"].to<JsonObject>();
  pObj["bpm"] = bpmSnap;
  pObj["baseline"] = baseSnap;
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

  if (!sendMacroDroidSms(sms)) {
    sos.pendingMacroDroidMsg = sms;
    sos.lastMacroDroidTryMs = millis();
  } else {
    sos.pendingMacroDroidMsg = "";
  }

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
  buzz(false);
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

void runInternetCheck() {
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
    delay(10);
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

bool postCloudHeartbeat(bool onlineFlag = true) {
  if (WiFi.status() != WL_CONNECTED) return false;

  WiFiClientSecure secureClient;
  secureClient.setInsecure();
  HTTPClient https;
  https.setTimeout(4000);

  if (!https.begin(secureClient, CLOUD_HEARTBEAT_URL)) {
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

/**
 * Core 0 FreeRTOS Task: streams remote SOS commands from GitHub Pages & sends heartbeats.
 */
void cloudWorkerTask(void* /*param*/) {
  WiFiClientSecure cmdStream;
  cmdStream.setInsecure();
  String lastProcessedCmdId = "";
  String lineBuf = "";
  unsigned long lastBeatMs = 0;

  for (;;) {
    if (WiFi.status() != WL_CONNECTED || !netState.internetOnline) {
      if (cmdStream.connected()) cmdStream.stop();
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }

    // Keep persistent HTTPS command stream open for sub-second SOS response
    if (!cmdStream.connected()) {
      if (cmdStream.connect(CLOUD_CMD_HOST, 443)) {
        String query = lastProcessedCmdId.isEmpty() ? "since=10s" : ("since=" + lastProcessedCmdId);
        cmdStream.printf("GET /%s/json?%s HTTP/1.1\r\nHost: %s\r\nAccept: application/x-ndjson\r\nConnection: keep-alive\r\n\r\n",
                         CLOUD_CMD_TOPIC, query.c_str(), CLOUD_CMD_HOST);
        lineBuf = "";
      } else {
        vTaskDelay(pdMS_TO_TICKS(1500));
      }
    }

    while (cmdStream.connected() && cmdStream.available()) {
      char c = static_cast<char>(cmdStream.read());
      if (c == '\r') continue;
      if (c == '\n') {
        lineBuf.trim();
        if (lineBuf.startsWith("{")) {
          JsonDocument env;
          if (!deserializeJson(env, lineBuf)) {
            const char* evt = env["event"] | "";
            const char* msgId = env["id"] | "";
            if (strcmp(evt, "message") == 0 && strlen(msgId) > 0 && lastProcessedCmdId != msgId) {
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
          }
        }
        lineBuf = "";
      } else if (lineBuf.length() < 1024) {
        lineBuf += c;
      }
    }

    const unsigned long now = millis();
    if (cloudSyncRequested || (now - lastBeatMs >= CLOUD_HEARTBEAT_MS)) {
      cloudSyncRequested = false;
      lastBeatMs = now;
      if (ESP.getFreeHeap() < 90000 && cmdStream.connected()) {
        cmdStream.stop();
      }
      postCloudHeartbeat(true);
    }

    vTaskDelay(pdMS_TO_TICKS(80));
  }
}

void startCaptivePortalAp() {
  if (netState.apActive) return;
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(AP_SSID);
  delay(100);
  dnsServer.start(DNS_PORT, "*", WiFi.softAPIP());
  netState.apActive = true;
}

void stopCaptivePortalAp() {
  if (!netState.apActive) return;
  dnsServer.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  netState.apActive = false;
}

bool connectStationWifi(const String& ssid, const String& password) {
  if (ssid.isEmpty()) return false;
  WiFi.setSleep(false);
  WiFi.begin(ssid.c_str(), password.c_str());

  const unsigned long startAttempt = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - startAttempt < WIFI_CONNECT_TIMEOUT_MS) {
    dnsServer.processNextRequest();
    updateBuzzerPattern();
    delay(100);
  }

  if (WiFi.status() == WL_CONNECTED) {
    digitalWrite(STATUS_LED_PIN, HIGH);
    MDNS.begin(MDNS_HOSTNAME);
    runInternetCheck();
    cloudSyncRequested = true;
    return true;
  }

  digitalWrite(STATUS_LED_PIN, LOW);
  portENTER_CRITICAL(&stateMux);
  netState.internetOnline = false;
  netState.internetLatencyMs = 0;
  portEXIT_CRITICAL(&stateMux);
  return false;
}

void initWifiOnBoot() {
  prefs.begin("wifi", true);
  String savedSsid = prefs.getString("ssid", "");
  String savedPass = prefs.getString("pass", "");
  prefs.end();

  if (!savedSsid.isEmpty()) {
    WiFi.mode(WIFI_STA);
    if (connectStationWifi(savedSsid, savedPass)) {
      netState.apActive = false;
      return;
    }
  }
  startCaptivePortalAp();
  MDNS.begin(MDNS_HOSTNAME);
}

String buildScanJson() {
  int count = WiFi.scanNetworks(false, false);
  JsonDocument doc;
  JsonArray arr = doc["networks"].to<JsonArray>();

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

  String out;
  serializeJson(doc, out);
  return out;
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
    runInternetCheck();
    cloudSyncRequested = true;
    broadcastLocalState("internet_checked");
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
    if (WiFi.status() == WL_CONNECTED && netState.internetOnline) {
      postCloudHeartbeat(false);
    }
    prefs.begin("wifi", false);
    prefs.clear();
    prefs.end();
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
    connectStationWifi(ssid, pass);
    broadcastLocalState("wifi_updated");
    return true;
  }

  errorOut = "Unknown command";
  return false;
}

void servePortalPage() {
  sendCorsHeaders();
  httpServer.send_P(200, "text/html", PORTAL_HTML);
}

void handleCaptiveRedirect() {
  if (netState.apActive && httpServer.hostHeader() != WiFi.softAPIP().toString()) {
    httpServer.sendHeader("Location", String("http://") + WiFi.softAPIP().toString() + "/", true);
    httpServer.send(302, "text/plain", "");
    return;
  }
  servePortalPage();
}

void setupHttpServer() {
  httpServer.on("/", HTTP_GET, servePortalPage);
  httpServer.on("/generate_204", HTTP_GET, handleCaptiveRedirect);
  httpServer.on("/gen_204", HTTP_GET, handleCaptiveRedirect);
  httpServer.on("/hotspot-detect.html", HTTP_GET, handleCaptiveRedirect);
  httpServer.on("/library/test/success.html", HTTP_GET, handleCaptiveRedirect);
  httpServer.on("/ncsi.txt", HTTP_GET, handleCaptiveRedirect);
  httpServer.on("/connecttest.txt", HTTP_GET, handleCaptiveRedirect);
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
    httpServer.send(200, "application/json", buildScanJson());
  });

  httpServer.on("/api/internet", HTTP_OPTIONS, []() { sendCorsHeaders(); httpServer.send(204); });
  httpServer.on("/api/internet", HTTP_GET, []() {
    sendCorsHeaders();
    runInternetCheck();
    cloudSyncRequested = true;
    httpServer.send(200, "application/json", buildStateJson("internet_checked"));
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
      httpServer.send(200, "application/json", buildStateJson("wifi_updated"));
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
    if (!handleCommandJson(msg, err)) {
      JsonDocument errDoc;
      errDoc["event"] = "error";
      errDoc["error"] = err;
      String out;
      serializeJson(errDoc, out);
      wsServer.sendTXT(num, out);
    }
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

void pollPhysicalButtons() {
  const unsigned long now = millis();

  // Physical SOS / Cancel button (GPIO 4)
  if (digitalRead(SOS_BUTTON_PIN) == LOW) {
    if (sos.sosBtnDownSince == 0) {
      sos.sosBtnDownSince = now;
      sos.sosBtnHandledHold = false;
    } else if (!sos.sosBtnHandledHold) {
      if (sos.active && (now - sos.sosBtnDownSince >= SOS_STOP_HOLD_MS)) {
        sos.sosBtnHandledHold = true;
        stopSos();
      } else if (!sos.active && (now - sos.sosBtnDownSince >= 50)) {
        sos.sosBtnHandledHold = true;
        if (pulse.abnormalSinceMs > 0) {
          pulse.abnormalSinceMs = 0;
          pulse.abnormal = false;
          pulse.baseline = 0;
        } else {
          triggerSos("SOS button pressed");
        }
      }
    }
  } else {
    sos.sosBtnDownSince = 0;
    sos.sosBtnHandledHold = false;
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
  const bool abnormalNow =
      pulse.bpm > 0 &&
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
  pinMode(SOS_BUTTON_PIN, INPUT_PULLUP);
  pinMode(BOOT_BUTTON_PIN, INPUT_PULLUP);
  pinMode(BUZZER_PIN, OUTPUT);
  pinMode(LED_OK_PIN, OUTPUT);
  pinMode(LED_ALERT_PIN, OUTPUT);
  pinMode(STATUS_LED_PIN, OUTPUT);

  buzz(false);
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

  // Run HTTPS cloud heartbeat & remote SOS command stream on Core 0
  xTaskCreatePinnedToCore(cloudWorkerTask, "cloud_worker", 8192, nullptr, 1, nullptr, 0);

  broadcastLocalState("boot");
  lastTelemetryMs = millis();
  netState.lastInternetCheckMs = millis();
}

void loop() {
  if (netState.apActive) {
    dnsServer.processNextRequest();
  }
  httpServer.handleClient();
  wsServer.loop();
  pollSerialCommands();

  readGPS();
  readPulse();
  pollPhysicalButtons();
  evaluatePulseSafety();
  updateBuzzerPattern();

  // Execute any remote SOS command received from GitHub Pages on Core 0
  if (pendingRemoteCmd == CMD_SOS_START) {
    pendingRemoteCmd = CMD_NONE;
    triggerSos("Remote SOS from GitHub Page");
  } else if (pendingRemoteCmd == CMD_SOS_STOP) {
    pendingRemoteCmd = CMD_NONE;
    stopSos();
  }

  // Retry MacroDroid phone SMS if pending
  if (sos.active && !sos.pendingMacroDroidMsg.isEmpty() && (millis() - sos.lastMacroDroidTryMs > 30000)) {
    if (sendMacroDroidSms(sos.pendingMacroDroidMsg)) {
      sos.pendingMacroDroidMsg = "";
    }
    sos.lastMacroDroidTryMs = millis();
  }

  const unsigned long now = millis();
  if (now - netState.lastInternetCheckMs >= INTERNET_CHECK_MS) {
    netState.lastInternetCheckMs = now;
    runInternetCheck();
  }

  if (now - lastTelemetryMs >= TELEMETRY_INTERVAL_MS) {
    lastTelemetryMs = now;
    broadcastLocalState("heartbeat");
  }

  delay(5);
}
