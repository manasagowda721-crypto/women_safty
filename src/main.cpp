#include <Arduino.h>
#include <ArduinoJson.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WebSocketsServer.h>
#include <WiFi.h>
#include <WiFiClient.h>
#include <WiFiClientSecure.h>

#include "config.h"
#include "portal_html.h"

namespace {

DNSServer dnsServer;
WebServer httpServer(HTTP_PORT);
WebSocketsServer wsServer(WS_PORT);
Preferences prefs;

struct NetState {
  bool apActive = false;
  bool internetOnline = false;
  unsigned long internetLatencyMs = 0;
  unsigned long lastInternetCheckMs = 0;
  bool cloudSynced = false;
  int cloudHttpCode = 0;
  unsigned long lastCloudHeartbeatMs = 0;
} netState;

String serialRxBuffer;
unsigned long lastTelemetryMs = 0;
unsigned long bootBtnDownSince = 0;

void sendCorsHeaders() {
  httpServer.sendHeader("Access-Control-Allow-Origin", "*");
  httpServer.sendHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
  httpServer.sendHeader("Access-Control-Allow-Headers", "Content-Type");
}

/**
 * Checks real Internet reachability & TCP/HTTP latency when STA Wi-Fi is connected.
 */
void runInternetCheck() {
  if (WiFi.status() != WL_CONNECTED) {
    netState.internetOnline = false;
    netState.internetLatencyMs = 0;
    return;
  }

  WiFiClient client;
  const unsigned long startMs = millis();
  if (!client.connect(INTERNET_TEST_HOST, INTERNET_TEST_PORT, 3500)) {
    netState.internetOnline = false;
    netState.internetLatencyMs = 0;
    return;
  }

  client.printf("HEAD %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n",
                INTERNET_TEST_PATH, INTERNET_TEST_HOST);

  unsigned long waitStart = millis();
  while (client.connected() && !client.available() && millis() - waitStart < 3000) {
    delay(10);
  }

  netState.internetOnline = client.available() > 0;
  netState.internetLatencyMs = netState.internetOnline ? (millis() - startMs) : 0;
  client.stop();
}

/**
 * Publishes an Online/Offline heartbeat to the cloud channel read by GitHub Pages.
 */
void publishCloudHeartbeat(bool onlineFlag = true) {
  if (WiFi.status() != WL_CONNECTED || (!netState.internetOnline && onlineFlag)) {
    netState.cloudSynced = false;
    return;
  }

  JsonDocument hb;
  hb["device"] = "ESP32-WROOM-32";
  hb["online"] = onlineFlag;
  hb["ssid"] = WiFi.SSID();
  hb["rssi"] = WiFi.RSSI();
  hb["latencyMs"] = netState.internetLatencyMs;
  hb["uptimeMs"] = millis();

  String body;
  serializeJson(hb, body);

  WiFiClientSecure secureClient;
  secureClient.setInsecure();

  HTTPClient https;
  https.setTimeout(4000);
  if (https.begin(secureClient, CLOUD_HEARTBEAT_URL)) {
    https.addHeader("Content-Type", "text/plain");
    int code = https.POST(body);
    netState.cloudHttpCode = code;
    netState.cloudSynced = (code >= 200 && code < 300);
    https.end();
  } else {
    netState.cloudHttpCode = -1;
    netState.cloudSynced = false;
  }
}

String buildStateJson(const char* eventName = "net_state") {
  JsonDocument doc;
  doc["event"] = eventName;
  doc["device"] = "ESP32-WROOM-32";
  doc["uptimeMs"] = millis();

  JsonObject wifi = doc["wifi"].to<JsonObject>();
  wifi["mode"] = (WiFi.getMode() == WIFI_STA) ? "STA" : "AP_STA";
  wifi["apActive"] = netState.apActive;
  wifi["apSsid"] = AP_SSID;
  wifi["apIp"] = netState.apActive ? WiFi.softAPIP().toString() : "";
  wifi["staConnected"] = (WiFi.status() == WL_CONNECTED);
  wifi["staSsid"] = (WiFi.status() == WL_CONNECTED) ? WiFi.SSID() : "";
  wifi["staIp"] = (WiFi.status() == WL_CONNECTED) ? WiFi.localIP().toString() : "";
  wifi["gateway"] = (WiFi.status() == WL_CONNECTED) ? WiFi.gatewayIP().toString() : "";
  wifi["dns"] = (WiFi.status() == WL_CONNECTED) ? WiFi.dnsIP().toString() : "";
  wifi["rssi"] = (WiFi.status() == WL_CONNECTED) ? WiFi.RSSI() : 0;
  wifi["mdns"] = String(MDNS_HOSTNAME) + ".local";
  wifi["wsPort"] = WS_PORT;

  JsonObject inet = doc["internet"].to<JsonObject>();
  inet["online"] = netState.internetOnline;
  inet["latencyMs"] = netState.internetLatencyMs;
  inet["testHost"] = INTERNET_TEST_HOST;
  inet["cloudSynced"] = netState.cloudSynced;
  inet["cloudHttpCode"] = netState.cloudHttpCode;

  JsonObject sys = doc["system"].to<JsonObject>();
  sys["chipModel"] = ESP.getChipModel();
  sys["cpuMhz"] = ESP.getCpuFreqMHz();
  sys["freeHeap"] = ESP.getFreeHeap();

  String out;
  serializeJson(doc, out);
  return out;
}

void broadcastState(const char* eventName = "net_state") {
  String payload = buildStateJson(eventName);
  wsServer.broadcastTXT(payload);
  Serial.println(payload);
}

void startCaptivePortalAp() {
  if (netState.apActive) return;
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(AP_SSID);  // Open AP so phone/PC captive portal pops up directly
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

  WiFi.setSleep(false);  // Disable modem sleep for maximum Wi-Fi & internet throughput
  WiFi.begin(ssid.c_str(), password.c_str());

  const unsigned long startAttempt = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - startAttempt < WIFI_CONNECT_TIMEOUT_MS) {
    dnsServer.processNextRequest();
    delay(150);
  }

  if (WiFi.status() == WL_CONNECTED) {
    digitalWrite(STATUS_LED_PIN, HIGH);
    MDNS.begin(MDNS_HOSTNAME);
    runInternetCheck();
    if (netState.internetOnline) {
      publishCloudHeartbeat(true);
      netState.lastCloudHeartbeatMs = millis();
    }
    return true;
  }

  digitalWrite(STATUS_LED_PIN, LOW);
  netState.internetOnline = false;
  netState.internetLatencyMs = 0;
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

  // No saved network or connection failed -> launch Captive Portal AP automatically
  startCaptivePortalAp();
  MDNS.begin(MDNS_HOSTNAME);
}

String buildScanJson() {
  int count = WiFi.scanNetworks(false, false);
  JsonDocument doc;
  JsonArray arr = doc["networks"].to<JsonArray>();

  // Deduplicate SSIDs while keeping strongest RSSI
  for (int i = 0; i < count; ++i) {
    String ssid = WiFi.SSID(i);
    if (ssid.isEmpty()) continue;

    bool duplicate = false;
    for (JsonObject existing : arr) {
      if (existing["ssid"] == ssid) {
        if (WiFi.RSSI(i) > existing["rssi"].as<int>()) {
          existing["rssi"] = WiFi.RSSI(i);
        }
        duplicate = true;
        break;
      }
    }
    if (duplicate) continue;

    JsonObject net = arr.add<JsonObject>();
    net["ssid"] = ssid;
    net["rssi"] = WiFi.RSSI(i);
    net["channel"] = WiFi.channel(i);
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
    broadcastState("net_state");
    return true;
  }
  if (cmd == "internet_check") {
    runInternetCheck();
    if (netState.internetOnline) {
      publishCloudHeartbeat(true);
      netState.lastCloudHeartbeatMs = millis();
    }
    broadcastState("internet_checked");
    return true;
  }
  if (cmd == "scan_wifi") {
    String scanPayload = buildScanJson();
    wsServer.broadcastTXT(scanPayload);
    Serial.println(scanPayload);
    return true;
  }
  if (cmd == "disable_ap") {
    if (WiFi.status() != WL_CONNECTED) {
      errorOut = "Connect to Wi-Fi before disabling setup AP";
      return false;
    }
    stopCaptivePortalAp();
    broadcastState("ap_disabled");
    return true;
  }
  if (cmd == "enable_ap") {
    startCaptivePortalAp();
    broadcastState("ap_enabled");
    return true;
  }
  if (cmd == "forget_wifi") {
    if (WiFi.status() == WL_CONNECTED && netState.internetOnline) {
      publishCloudHeartbeat(false);
    }
    prefs.begin("wifi", false);
    prefs.clear();
    prefs.end();
    WiFi.disconnect(true, true);
    netState.internetOnline = false;
    netState.internetLatencyMs = 0;
    netState.cloudSynced = false;
    digitalWrite(STATUS_LED_PIN, LOW);
    startCaptivePortalAp();
    broadcastState("wifi_forgotten");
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
    broadcastState("wifi_updated");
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

  // Standard OS Captive Portal detection endpoints (Android, iOS/macOS, Windows)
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
    httpServer.send(200, "application/json", buildStateJson("internet_checked"));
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
    for (size_t i = 0; i < length; ++i) {
      msg += static_cast<char>(payload[i]);
    }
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
        if (!handleCommandJson(serialRxBuffer, err)) {
          JsonDocument errDoc;
          errDoc["event"] = "error";
          errDoc["error"] = err;
          String out;
          serializeJson(errDoc, out);
          Serial.println(out);
        }
      }
      serialRxBuffer = "";
    } else if (serialRxBuffer.length() < 256) {
      serialRxBuffer += c;
    }
  }
}

void pollBootButtonForPortal() {
  if (digitalRead(BOOT_BUTTON_PIN) == LOW) {
    if (bootBtnDownSince == 0) {
      bootBtnDownSince = millis();
    } else if (!netState.apActive && millis() - bootBtnDownSince >= PORTAL_HOLD_MS) {
      startCaptivePortalAp();
      broadcastState("ap_enabled");
    }
  } else {
    bootBtnDownSince = 0;
  }
}

}  // namespace

void setup() {
  pinMode(STATUS_LED_PIN, OUTPUT);
  pinMode(BOOT_BUTTON_PIN, INPUT_PULLUP);
  digitalWrite(STATUS_LED_PIN, LOW);

  Serial.begin(115200);
  delay(100);

  initWifiOnBoot();
  setupHttpServer();

  wsServer.begin();
  wsServer.onEvent(onWebSocketEvent);

  broadcastState("boot");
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
  pollBootButtonForPortal();

  const unsigned long now = millis();
  if (now - netState.lastInternetCheckMs >= INTERNET_CHECK_MS) {
    netState.lastInternetCheckMs = now;
    if (WiFi.status() == WL_CONNECTED) {
      runInternetCheck();
    } else {
      netState.internetOnline = false;
      netState.internetLatencyMs = 0;
    }
  }

  if (now - lastTelemetryMs >= TELEMETRY_INTERVAL_MS) {
    lastTelemetryMs = now;
    Serial.println(buildStateJson("heartbeat"));
  }

  if (now - netState.lastCloudHeartbeatMs >= CLOUD_HEARTBEAT_MS) {
    netState.lastCloudHeartbeatMs = now;
    if (WiFi.status() == WL_CONNECTED && netState.internetOnline) {
      publishCloudHeartbeat(true);
    } else {
      netState.cloudSynced = false;
    }
  }
}
