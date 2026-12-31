#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include <Arduino.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <WiFi.h>
#include <esp_wifi.h>

#include "config.h"
#include "validation.h"
#include "wifi_fsm.h"

struct WifiStatus {
    hidcore::WifiMode mode{hidcore::WifiMode::Boot};
    std::string ssid;
    std::string ip;
    int32_t rssi{0};
    std::string mdns;
    bool scanning{false};
};

class WifiManager {
public:
    void begin(const std::string& savedSsid, const std::string& savedPass);
    void loop(uint32_t nowMs);

    void requestScan(bool liveInAp = false);
    std::vector<hidcore::WifiNetwork> getScanResults(bool& scanningOut) const;
    WifiStatus getStatus() const;
    bool consumeStatusDirty();

private:
    void startApMode();
    void runBlockingPreScan();
    void handleAsyncScan();
    void refreshStatusSnapshot();

    hidcore::WifiFsm fsm_;
    DNSServer dnsServer_;

    std::string savedSsid_;
    std::string apSsid_;

    bool mdnsStarted_{false};
    bool scanActive_{false};
    bool restoreApAfterScan_{false};
    uint32_t lastRssiRefreshMs_{0};

    std::atomic<hidcore::WifiMode> atomicMode_{hidcore::WifiMode::Boot};
    std::atomic<bool> scanRequested_{false};
    std::atomic<bool> liveScanInAp_{false};
    std::atomic<bool> scanning_{false};
    std::atomic<bool> statusDirty_{false};

    mutable std::mutex mutex_;
    WifiStatus status_;
    std::vector<hidcore::WifiNetwork> scanCache_;
};
