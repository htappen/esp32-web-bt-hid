#include <Arduino.h>
#include <esp_ota_ops.h>

#include <cctype>
#include <cstdint>
#include <cstring>
#include <string>

#include "ble_hid.h"
#include "config.h"
#include "config_store.h"
#include "hardware_ui.h"
#include "hid_state.h"
#include "led_priority.h"
#include "web_server.h"
#include "wifi_manager.h"

extern "C" bool verifyRollbackLater() {
    return true;
}

namespace {

ConfigStore configStore;
WifiManager wifiManager;
BleHidService bleHid;
HardwareUI hardwareUi;
WebServerApp webServer(configStore, wifiManager, bleHid, hardwareUi);

uint32_t bootMs = 0;
bool otaStabilityMarked = false;
bool rebootScheduled = false;
uint32_t rebootScheduledMs = 0;

char serialBuf[64] = {};
size_t serialLen = 0;

const char* wifiModeName(hidcore::WifiMode mode) {
    switch (mode) {
        case hidcore::WifiMode::ApActive:
            return "ap";
        case hidcore::WifiMode::StaConnected:
            return "sta";
        case hidcore::WifiMode::StaConnecting:
            return "connecting";
        case hidcore::WifiMode::StaReconnecting:
            return "reconnecting";
        case hidcore::WifiMode::Boot:
        default:
            return "boot";
    }
}

void scheduleReboot(uint32_t nowMs) {
    if (!rebootScheduled) {
        rebootScheduled = true;
        rebootScheduledMs = nowMs;
    }
}

void performFactoryReset(uint32_t nowMs) {
    Serial.println("[sys] Factory reset: releasing HID, wiping BLE bonds and NVS...");
    bleHid.releaseAll();
    bleHid.forgetBond();
    configStore.clear();
    scheduleReboot(nowMs);
}

void handleSerialCommand(const char* line, uint32_t nowMs) {
    while (*line && std::isspace(static_cast<unsigned char>(*line))) {
        ++line;
    }
    std::string cmd(line);
    while (!cmd.empty() && std::isspace(static_cast<unsigned char>(cmd.back()))) {
        cmd.pop_back();
    }
    if (cmd.empty()) {
        return;
    }

    if (cmd == "status") {
        const WifiStatus w = wifiManager.getStatus();
        const BleStatus b = bleHid.getStatus();
        Serial.printf(
            "[status] fw=%s wifi=%s ssid=%s ip=%s mdns=%s ble=%s name=%s bonded=%d addr=%s heap=%lu up=%lus\n",
            FW_VERSION,
            wifiModeName(w.mode),
            w.ssid.c_str(),
            w.ip.c_str(),
            w.mdns.c_str(),
            b.connected ? "connected" : "advertising",
            b.deviceName.c_str(),
            b.bonded ? 1 : 0,
            b.bondedAddr.c_str(),
            static_cast<unsigned long>(ESP.getFreeHeap()),
            static_cast<unsigned long>(millis() / 1000));
    } else if (cmd == "key") {
        hidcore::HidEvent down{hidcore::HidEventType::KeyDown, 0x04, 0, 0, 0, 0, 0, 0};
        hidcore::HidEvent up{hidcore::HidEventType::KeyUp, 0x04, 0, 0, 0, 0, 0, 0};
        bleHid.enqueueEvent(down);
        bleHid.enqueueEvent(up);
        Serial.println("[cmd] Sent test key 'a'");
    } else if (cmd == "mouse") {
        hidcore::HidEvent move{hidcore::HidEventType::MouseMove, 0, 0, 0, 20, 0, 0, 0};
        bleHid.enqueueEvent(move);
        Serial.println("[cmd] Sent test mouse move (+20, 0)");
    } else if (cmd == "forget") {
        bleHid.forgetBond();
        Serial.println("[cmd] BLE bond forgotten");
    } else if (cmd == "reset") {
        performFactoryReset(nowMs);
    } else {
        Serial.printf("[cmd] Unknown '%s' (commands: status, key, mouse, forget, reset)\n",
                      cmd.c_str());
    }
}

void pollSerialCommands(uint32_t nowMs) {
    while (Serial.available() > 0) {
        const int c = Serial.read();
        if (c < 0) {
            break;
        }
        if (c == '\n' || c == '\r') {
            if (serialLen > 0) {
                serialBuf[serialLen] = '\0';
                handleSerialCommand(serialBuf, nowMs);
                serialLen = 0;
            }
        } else if (serialLen + 1 < sizeof(serialBuf)) {
            serialBuf[serialLen++] = static_cast<char>(c);
        }
    }
}

}  // namespace

void setup() {
    Serial.begin(115200);
    Serial.setTxTimeoutMs(0);

    bootMs = millis();

    const esp_partition_t* running = esp_ota_get_running_partition();
    esp_ota_img_states_t otaState = ESP_OTA_IMG_UNDEFINED;
    if (running != nullptr && esp_ota_get_state_partition(running, &otaState) == ESP_OK) {
        Serial.printf("[boot] fw=%s part=%s ota_state=%d\n",
                      FW_VERSION, running->label, static_cast<int>(otaState));
    } else {
        Serial.printf("[boot] fw=%s ota_state=unknown\n", FW_VERSION);
    }

    hardwareUi.begin();
    configStore.begin();
    bleHid.begin(configStore.getBleName());
    wifiManager.begin(configStore.getSsid(), configStore.getPassword());
    webServer.begin();

    Serial.println("[boot] Services initialized");
}

void loop() {
    const uint32_t now = millis();

    wifiManager.loop(now);
    bleHid.processQueue();
    webServer.loop(now);

    WebServerApp::PendingCmd cmd = WebServerApp::PendingCmd::None;
    while ((cmd = webServer.consumePendingCmd()) != WebServerApp::PendingCmd::None) {
        switch (cmd) {
            case WebServerApp::PendingCmd::BleAdvertise:
                bleHid.restartAdvertising();
                break;
            case WebServerApp::PendingCmd::BleForget:
                bleHid.forgetBond();
                break;
            case WebServerApp::PendingCmd::Reboot:
                bleHid.releaseAll();
                scheduleReboot(now);
                break;
            case WebServerApp::PendingCmd::FactoryReset:
                performFactoryReset(now);
                break;
            case WebServerApp::PendingCmd::None:
            default:
                break;
        }
    }

    const WifiStatus wifiSt = wifiManager.getStatus();
    const BleStatus bleSt = bleHid.getStatus();
    hidcore::LedInputs ledInputs{};
    ledInputs.otaInProgress = webServer.isOtaInProgress();
    ledInputs.staConnecting = (wifiSt.mode == hidcore::WifiMode::Boot ||
                               wifiSt.mode == hidcore::WifiMode::StaConnecting ||
                               wifiSt.mode == hidcore::WifiMode::StaReconnecting);
    ledInputs.staConnected = (wifiSt.mode == hidcore::WifiMode::StaConnected);
    ledInputs.bleConnected = bleSt.connected;

    const hidcore::ButtonAction btn = hardwareUi.loop(now, ledInputs);
    if (btn == hidcore::ButtonAction::ReAdvertise) {
        bleHid.restartAdvertising();
    } else if (btn == hidcore::ButtonAction::FactoryReset) {
        performFactoryReset(now);
    }

    if (!otaStabilityMarked && static_cast<uint32_t>(now - bootMs) >= OTA_STABILITY_MS) {
        otaStabilityMarked = true;
        const esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
        Serial.printf("[ota] Marked running app valid (err=%d)\n", static_cast<int>(err));
    }

    pollSerialCommands(now);

    if (rebootScheduled && static_cast<uint32_t>(now - rebootScheduledMs) >= 500) {
        Serial.println("[sys] Restarting...");
        ESP.restart();
    }
}
