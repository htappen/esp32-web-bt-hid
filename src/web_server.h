#pragma once

#include <ESPAsyncWebServer.h>

#include <atomic>
#include <cstdint>
#include <mutex>

#include "ble_hid.h"
#include "config.h"
#include "config_store.h"
#include "hardware_ui.h"
#include "wifi_manager.h"
#include "ws_session.h"

class WebServerApp {
public:
    enum class PendingCmd : uint8_t {
        None = 0,
        BleAdvertise,
        BleForget,
        Reboot,
        FactoryReset
    };

    WebServerApp(ConfigStore& config,
                 WifiManager& wifi,
                 BleHidService& ble,
                 HardwareUI& hw);

    void begin();
    void loop(uint32_t nowMs);

    PendingCmd consumePendingCmd();
    bool isOtaInProgress() const;

private:
    void registerStaticAndCaptiveRoutes();
    void registerApiRoutes();
    void registerOtaRoute();
    void registerWebSocket();

    void handleWsEvent(AsyncWebSocket* server,
                       AsyncWebSocketClient* client,
                       AwsEventType type,
                       void* arg,
                       uint8_t* data,
                       size_t len);

    void sendWsStatusToActiveClient();
    void closeWsClient(uint32_t clientId);
    bool isApMode() const;
    void queuePendingCmd(PendingCmd cmd);
    bool isMutationBlocked() const;

    ConfigStore& config_;
    WifiManager& wifi_;
    BleHidService& ble_;
    HardwareUI& hw_;

    AsyncWebServer server_{80};
    AsyncWebSocket ws_{"/ws"};

    mutable std::mutex wsMutex_;
    hidcore::WsSessionTracker wsSession_;

    std::atomic<uint8_t> pendingCmdMask_{0};
    std::atomic<bool> otaInProgress_{false};
    std::atomic<bool> otaResumeBlePending_{false};
    std::atomic<bool> statusPushPending_{false};

    uint32_t lastWsCleanupMs_{0};
};
