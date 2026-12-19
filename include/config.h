#pragma once

// ============================================================================
// Hardware & Network Configuration: Women Safety ESP32-WROOM Prototype (No LCD)
// ============================================================================

// Sensors, Actuators & Status Pins (matching prototype wiring)
constexpr uint8_t PULSE_PIN       = 34;  // Analog pulse sensor input
constexpr uint8_t SOS_BUTTON_PIN  = 4;   // Physical SOS toggle button (INPUT_PULLUP)
constexpr uint8_t BUZZER_PIN      = 23;  // Active/Passive buzzer
constexpr uint8_t LED_OK_PIN      = 18;  // Green / OK LED
constexpr uint8_t LED_ALERT_PIN   = 19;  // Red / Alert LED
constexpr uint8_t GPS_RX_PIN      = 16;  // ESP32 RX2 <- NEO-6M TX
constexpr uint8_t GPS_TX_PIN      = 17;  // ESP32 TX2 -> NEO-6M RX
constexpr uint8_t BOOT_BUTTON_PIN = 0;   // Hold 2s to reopen Wi-Fi Captive Portal
constexpr uint8_t STATUS_LED_PIN  = 2;   // Onboard Wi-Fi LED

// 1 = active DC buzzer, 0 = passive piezo buzzer (tone 2700 Hz)
#define ACTIVE_BUZZER 1

// Default buzzer polarity for active DC buzzers:
// true  = Active-High (GPIO HIGH -> ON, GPIO LOW -> OFF)
// false = Active-Low  (GPIO LOW  -> ON, GPIO HIGH -> OFF, e.g. S8550 PNP modules)
// Can also be toggled live from the local 192.168.4.1 portal (saved in NVS).
constexpr bool DEFAULT_BUZZER_ACTIVE_HIGH = true;

// Pulse Sensor Thresholds & DSP Noise Immunity
constexpr int PULSE_HIGH_BPM = 130;
constexpr int PULSE_LOW_BPM  = 45;
constexpr int PULSE_JUMP_BPM = 40;
constexpr int PULSE_MIN_AC_AMP = 25;             // Minimum AC pulse height after smoothing
constexpr int PULSE_MAX_AC_AMP = 1800;           // Reject huge motion spikes / floating pin
constexpr unsigned long PULSE_SETTLE_MS        = 6000;   // Finger settle time before abnormal check
constexpr unsigned long PULSE_ABNORMAL_HOLD_MS = 12000;  // Sustained abnormal time before auto-SOS

// Button Debounce & Boot Lockout
constexpr unsigned long BUTTON_DEBOUNCE_MS      = 80;
constexpr unsigned long BOOT_SAFETY_LOCKOUT_MS  = 2000;

// NEO-6M GPS UART
constexpr uint32_t GPS_BAUD = 9600;

// Captive Portal Access Point (open AP so phone/laptop opens setup page directly)
constexpr const char* AP_SSID       = "WomenSafety-ESP32";
constexpr const char* MDNS_HOSTNAME = "esp32-safety";

// Server Ports
constexpr uint16_t DNS_PORT  = 53;
constexpr uint16_t HTTP_PORT = 80;
constexpr uint16_t WS_PORT   = 81;

// Internet connectivity check target
constexpr const char* INTERNET_TEST_HOST = "connectivitycheck.gstatic.com";
constexpr uint16_t    INTERNET_TEST_PORT = 80;
constexpr const char* INTERNET_TEST_PATH = "/generate_204";

// Cloud telemetry & remote SOS command channels (read/triggered by GitHub Pages)
constexpr const char* CLOUD_HEARTBEAT_URL = "https://ntfy.sh/women_safty_manasa_esp32_live";
constexpr const char* CLOUD_CMD_HOST      = "ntfy.sh";
constexpr const char* CLOUD_CMD_TOPIC     = "women_safty_manasa_esp32_cmd";

// Timings (milliseconds)
constexpr unsigned long WIFI_CONNECT_TIMEOUT_MS   = 10000;
constexpr unsigned long WIFI_RECONNECT_INTERVAL_MS = 15000;
constexpr unsigned long INTERNET_CHECK_MS         = 15000;
constexpr unsigned long CLOUD_HEARTBEAT_MS      = 8000;
constexpr unsigned long TELEMETRY_INTERVAL_MS   = 2500;
constexpr unsigned long PORTAL_HOLD_MS          = 2000;
