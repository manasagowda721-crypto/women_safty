#pragma once

// ============================================================================
// Hardware Configuration: ESP32 DevKit WROOM + 16x2 Parallel LCD (4-bit mode)
// ============================================================================

// LCD Geometry
constexpr uint8_t LCD_COLS = 16;
constexpr uint8_t LCD_ROWS = 2;

// 16x2 Parallel LCD (HD44780) GPIO Pin Mapping (4-bit mode, RW tied to GND)
constexpr uint8_t LCD_PIN_RS = 19;
constexpr uint8_t LCD_PIN_E  = 23;
constexpr uint8_t LCD_PIN_D4 = 18;
constexpr uint8_t LCD_PIN_D5 = 17;
constexpr uint8_t LCD_PIN_D6 = 16;
constexpr uint8_t LCD_PIN_D7 = 4;

// Built-in status LED on most ESP32 DevKit WROOM boards
constexpr uint8_t STATUS_LED_PIN = 2;

// Initial greeting shown on boot
constexpr const char* INITIAL_LINE_1 = "Hi";
constexpr const char* INITIAL_LINE_2 = "LCD Connected";

// Wi-Fi Access Point fallback (available even without router credentials)
constexpr const char* AP_SSID = "WomenSafety-ESP32";
constexpr const char* AP_PASS = "12345678";
constexpr const char* MDNS_HOSTNAME = "esp32-lcd";

// Server Ports
constexpr uint16_t HTTP_PORT = 80;
constexpr uint16_t WS_PORT   = 81;

// Telemetry interval over USB Serial (milliseconds)
constexpr unsigned long SERIAL_HEARTBEAT_MS = 3000;
