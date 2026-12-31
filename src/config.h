#pragma once

#include <cstddef>
#include <cstdint>

// Hardware pins & LED configuration (Waveshare ESP32-S3-Zero)
constexpr uint8_t PIN_RGB_LED = 21;
constexpr uint8_t PIN_BOOT_BTN = 0;
constexpr uint8_t LED_MAX_BRIGHTNESS = 40;
#define LED_COLOR_ORDER LED_COLOR_ORDER_RGB

// Wi-Fi configuration
constexpr uint32_t STA_CONNECT_TIMEOUT_MS = 15000;
constexpr const char* AP_SSID_PREFIX = "ESP32-HID-";
constexpr const char* MDNS_HOSTNAME = "esp32-hid";

// BLE HID configuration
constexpr const char* DEFAULT_BLE_NAME = "ESP32-HID";
constexpr uint32_t BLE_UNAUTH_TIMEOUT_MS = 10000;
constexpr uint16_t BLE_CONN_MIN_INTERVAL = 9;   // 11.25 ms (units of 1.25 ms)
constexpr uint16_t BLE_CONN_MAX_INTERVAL = 12;  // 15.00 ms (units of 1.25 ms)
constexpr uint16_t BLE_CONN_TIMEOUT = 400;      // 4.0 s (units of 10 ms)

// WebSocket & OTA configuration
constexpr uint32_t WS_KEEPALIVE_TIMEOUT_MS = 4000;
constexpr uint32_t OTA_STABILITY_MS = 10000;
constexpr size_t OTA_MAX_SIZE = 0x1F0000;

#ifndef FW_VERSION
#define FW_VERSION "dev"
#endif
