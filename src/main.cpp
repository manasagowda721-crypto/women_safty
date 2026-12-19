#include <Arduino.h>
#include <ArduinoJson.h>
#include <ESPmDNS.h>
#include <LiquidCrystal.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WebSocketsServer.h>
#include <WiFi.h>

#include "config.h"

namespace {

LiquidCrystal lcd(LCD_PIN_RS, LCD_PIN_E, LCD_PIN_D4, LCD_PIN_D5, LCD_PIN_D6, LCD_PIN_D7);
WebServer httpServer(HTTP_PORT);
WebSocketsServer wsServer(WS_PORT);
Preferences prefs;

struct LcdState {
  bool connected = false;
  String line1 = INITIAL_LINE_1;
  String line2 = INITIAL_LINE_2;
  unsigned long updateCount = 0;
} lcdState;

String serialRxBuffer;
unsigned long lastSerialHeartbeatMs = 0;

/**
 * Truncates or pads a string to exactly LCD_COLS characters for clean row writes.
 */
String formatLcdRow(const String& raw) {
  String clean;
  clean.reserve(LCD_COLS);
  for (size_t i = 0; i < raw.length() && clean.length() < LCD_COLS; ++i) {
    char c = raw[i];
    clean += (c >= 32 && c <= 126) ? c : ' ';
  }
  return clean;
}

String padTo16(const String& text) {
  String out = text;
  while (out.length() < LCD_COLS) {
    out += ' ';
  }
  return out;
}

/**
 * Serializes the full ESP32 + 16x2 LCD state into JSON for HTTP, WS, and Serial.
 */
String buildStateJson(const char* eventName = "lcd_state") {
  JsonDocument doc;
  doc["event"] = eventName;
  doc["device"] = "ESP32-WROOM-32";
  doc["displayType"] = "16x2 Parallel LCD (4-bit)";
  doc["lcdConnected"] = lcdState.connected;
  doc["cols"] = LCD_COLS;
  doc["rows"] = LCD_ROWS;
  doc["updateCount"] = lcdState.updateCount;
  doc["uptimeMs"] = millis();

  JsonArray lines = doc["lines"].to<JsonArray>();
  lines.add(lcdState.line1);
  lines.add(lcdState.line2);

  JsonObject pins = doc["pins"].to<JsonObject>();
  pins["rs"] = LCD_PIN_RS;
  pins["e"] = LCD_PIN_E;
  pins["d4"] = LCD_PIN_D4;
  pins["d5"] = LCD_PIN_D5;
  pins["d6"] = LCD_PIN_D6;
  pins["d7"] = LCD_PIN_D7;
  pins["rw"] = "GND";

  JsonObject net = doc["wifi"].to<JsonObject>();
  net["apSsid"] = AP_SSID;
  net["apIp"] = WiFi.softAPIP().toString();
  net["staConnected"] = (WiFi.status() == WL_CONNECTED);
  net["staSsid"] = (WiFi.status() == WL_CONNECTED) ? WiFi.SSID() : "";
  net["staIp"] = (WiFi.status() == WL_CONNECTED) ? WiFi.localIP().toString() : "";
  net["mdns"] = String(MDNS_HOSTNAME) + ".local";
  net["wsPort"] = WS_PORT;

  String json;
  serializeJson(doc, json);
  return json;
}

void broadcastState(const char* eventName = "lcd_state") {
  String payload = buildStateJson(eventName);
  wsServer.broadcastTXT(payload);
  Serial.println(payload);
}

/**
 * Updates both rows of the physical 16x2 parallel LCD and notifies connected clients.
 */
void writeLcdLines(const String& rawLine1, const String& rawLine2, bool notify = true) {
  lcdState.line1 = formatLcdRow(rawLine1);
  lcdState.line2 = formatLcdRow(rawLine2);
  lcdState.updateCount++;

  lcd.setCursor(0, 0);
  lcd.print(padTo16(lcdState.line1));
  lcd.setCursor(0, 1);
  lcd.print(padTo16(lcdState.line2));

  if (notify) {
    broadcastState("lcd_state");
  }
}

void connectWifiFromPrefs() {
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(AP_SSID, AP_PASS);

  prefs.begin("wifi", true);
  String savedSsid = prefs.getString("ssid", "");
  String savedPass = prefs.getString("pass", "");
  prefs.end();

  if (savedSsid.length() > 0) {
    WiFi.begin(savedSsid.c_str(), savedPass.c_str());
    unsigned long startAttempt = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - startAttempt < 6000) {
      delay(200);
    }
  }

  MDNS.begin(MDNS_HOSTNAME);
}

/**
 * Shared command processor for WebSocket, HTTP JSON, and USB Serial messages.
 */
bool handleCommandJson(const String& rawJson, String& errorOut) {
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, rawJson);
  if (err) {
    errorOut = String("Invalid JSON: ") + err.c_str();
    return false;
  }

  String cmd = doc["cmd"] | doc["action"] | "";
  if (cmd == "get_state" || cmd == "ping") {
    broadcastState("lcd_state");
    return true;
  }
  if (cmd == "show_hi") {
    writeLcdLines(INITIAL_LINE_1, INITIAL_LINE_2);
    return true;
  }
  if (cmd == "clear") {
    writeLcdLines("", "");
    return true;
  }
  if (cmd == "set_wifi") {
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

    WiFi.begin(ssid.c_str(), pass.c_str());
    unsigned long startAttempt = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - startAttempt < 7000) {
      delay(200);
    }
    broadcastState("wifi_updated");
    return true;
  }

  // Default or explicit "set_lcd": update displayed text
  if (cmd == "set_lcd" || doc["line1"].is<const char*>() || doc["line2"].is<const char*>()) {
    String l1 = doc["line1"].is<const char*>() ? doc["line1"].as<String>() : lcdState.line1;
    String l2 = doc["line2"].is<const char*>() ? doc["line2"].as<String>() : lcdState.line2;
    writeLcdLines(l1, l2);
    return true;
  }

  errorOut = "Unknown command";
  return false;
}

void sendCorsHeaders() {
  httpServer.sendHeader("Access-Control-Allow-Origin", "*");
  httpServer.sendHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
  httpServer.sendHeader("Access-Control-Allow-Headers", "Content-Type");
}

void setupHttpServer() {
  httpServer.on("/", HTTP_GET, []() {
    sendCorsHeaders();
    String html = F(
        "<!doctype html><html lang='en'><head><meta charset='utf-8'>"
        "<meta name='viewport' content='width=device-width,initial-scale=1'>"
        "<title>ESP32 16x2 LCD Node</title>"
        "<style>body{font-family:system-ui,sans-serif;max-width:560px;margin:2rem auto;padding:0 1rem;}"
        "pre{background:#102a16;color:#b8ff8d;padding:1rem;border-radius:8px;font-size:1.25rem;}</style>"
        "</head><body><h1>ESP32-WROOM 16x2 LCD Node</h1><p>Display connected (4-bit parallel).</p><pre>");
    html += padTo16(lcdState.line1) + "\n" + padTo16(lcdState.line2);
    html += F("</pre><p>JSON API: <code>GET /api/status</code> &middot; <code>POST /api/lcd</code></p></body></html>");
    httpServer.send(200, "text/html", html);
  });

  httpServer.on("/api/status", HTTP_OPTIONS, []() {
    sendCorsHeaders();
    httpServer.send(204);
  });

  httpServer.on("/api/status", HTTP_GET, []() {
    sendCorsHeaders();
    httpServer.send(200, "application/json", buildStateJson("lcd_state"));
  });

  httpServer.on("/api/lcd", HTTP_OPTIONS, []() {
    sendCorsHeaders();
    httpServer.send(204);
  });

  httpServer.on("/api/lcd", HTTP_POST, []() {
    sendCorsHeaders();
    String body = httpServer.arg("plain");
    String err;
    if (handleCommandJson(body, err)) {
      httpServer.send(200, "application/json", buildStateJson("lcd_state"));
    } else {
      JsonDocument errDoc;
      errDoc["ok"] = false;
      errDoc["error"] = err;
      String out;
      serializeJson(errDoc, out);
      httpServer.send(400, "application/json", out);
    }
  });

  httpServer.on("/api/wifi", HTTP_OPTIONS, []() {
    sendCorsHeaders();
    httpServer.send(204);
  });

  httpServer.on("/api/wifi", HTTP_POST, []() {
    sendCorsHeaders();
    JsonDocument doc;
    DeserializationError parseErr = deserializeJson(doc, httpServer.arg("plain"));
    if (parseErr) {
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

  httpServer.begin();
}

void onWebSocketEvent(uint8_t num, WStype_t type, uint8_t* payload, size_t length) {
  if (type == WStype_CONNECTED) {
    String state = buildStateJson("lcd_state");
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
    if (c == '\r') {
      continue;
    }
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

}  // namespace

void setup() {
  pinMode(STATUS_LED_PIN, OUTPUT);
  digitalWrite(STATUS_LED_PIN, LOW);

  Serial.begin(115200);
  delay(100);

  // Initialize 16x2 parallel LCD in 4-bit mode and show "Hi" immediately
  lcd.begin(LCD_COLS, LCD_ROWS);
  lcd.clear();
  lcdState.connected = true;
  writeLcdLines(INITIAL_LINE_1, INITIAL_LINE_2, false);
  digitalWrite(STATUS_LED_PIN, HIGH);

  connectWifiFromPrefs();
  setupHttpServer();

  wsServer.begin();
  wsServer.onEvent(onWebSocketEvent);

  broadcastState("boot");
  lastSerialHeartbeatMs = millis();
}

void loop() {
  httpServer.handleClient();
  wsServer.loop();
  pollSerialCommands();

  const unsigned long now = millis();
  if (now - lastSerialHeartbeatMs >= SERIAL_HEARTBEAT_MS) {
    lastSerialHeartbeatMs = now;
    Serial.println(buildStateJson("heartbeat"));
  }
}
