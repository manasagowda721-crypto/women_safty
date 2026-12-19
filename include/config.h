#pragma once

// ============================================================================
// Configuration: ESP32 DevKit WROOM Wi-Fi Captive Portal & Internet Telemetry
// ============================================================================

// Onboard BOOT button (hold 2s to force-open Captive Portal AP) & Status LED
constexpr uint8_t BOOT_BUTTON_PIN = 0;
constexpr uint8_t STATUS_LED_PIN  = 2;

// Captive Portal Access Point (open AP so phones/laptops auto-open setup page)
constexpr const char* AP_SSID       = "WomenSafety-ESP32";
constexpr const char* MDNS_HOSTNAME = "esp32-safety";

// Server Ports
constexpr uint16_t DNS_PORT  = 53;
constexpr uint16_t HTTP_PORT = 80;
constexpr uint16_t WS_PORT   = 81;

// Internet connectivity & latency test target (lightweight HTTP 204 endpoint)
constexpr const char* INTERNET_TEST_HOST = "connectivitycheck.gstatic.com";
constexpr uint16_t    INTERNET_TEST_PORT = 80;
constexpr const char* INTERNET_TEST_PATH = "/generate_204";

// Cloud heartbeat channel so the public GitHub Pages site shows Online/Offline
constexpr const char* CLOUD_HEARTBEAT_URL = "https://ntfy.sh/women_safty_manasa_esp32_live";

// Timings (milliseconds)
constexpr unsigned long WIFI_CONNECT_TIMEOUT_MS = 10000;
constexpr unsigned long INTERNET_CHECK_MS       = 15000;
constexpr unsigned long CLOUD_HEARTBEAT_MS      = 15000;
constexpr unsigned long TELEMETRY_INTERVAL_MS   = 3000;
constexpr unsigned long PORTAL_HOLD_MS          = 2000;
