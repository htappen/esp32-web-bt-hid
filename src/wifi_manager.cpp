#include "wifi_manager.h"

#include <esp_mac.h>

#include <utility>

namespace {

std::vector<hidcore::WifiNetwork> collectScanNetworks(int count) {
    std::vector<hidcore::WifiNetwork> raw;
    if (count <= 0) {
        return raw;
    }
    raw.reserve(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i) {
        hidcore::WifiNetwork net;
        net.ssid = WiFi.SSID(i).c_str();
        net.rssi = WiFi.RSSI(i);
        net.secure = (WiFi.encryptionType(i) != WIFI_AUTH_OPEN);
        raw.push_back(std::move(net));
    }
    return hidcore::deduplicateAndSortNetworks(raw, 20);
}

}  // namespace

void WifiManager::begin(const std::string& savedSsid, const std::string& savedPass) {
    WiFi.persistent(false);
    savedSsid_ = savedSsid;
    mdnsStarted_ = false;
    scanActive_ = false;
    restoreApAfterScan_ = false;
    scanRequested_.store(false, std::memory_order_release);
    scanning_.store(false, std::memory_order_release);

    const bool hasSaved = !savedSsid_.empty();
    const uint32_t nowMs = millis();
    fsm_.start(hasSaved, nowMs);
    atomicMode_.store(fsm_.mode(), std::memory_order_release);

    if (hasSaved) {
        WiFi.mode(WIFI_STA);
        WiFi.setHostname(MDNS_HOSTNAME);
        WiFi.setAutoReconnect(true);
        esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
        if (savedPass.empty()) {
            WiFi.begin(savedSsid_.c_str());
        } else {
            WiFi.begin(savedSsid_.c_str(), savedPass.c_str());
        }
    } else {
        startApMode();
    }

    lastRssiRefreshMs_ = nowMs;
    refreshStatusSnapshot();
    statusDirty_.store(true, std::memory_order_release);
}

void WifiManager::runBlockingPreScan() {
    WiFi.mode(WIFI_STA);
    WiFi.disconnect(false, false);
    const int n = WiFi.scanNetworks(false, false);
    if (n >= 0) {
        auto sorted = collectScanNetworks(n);
        std::lock_guard<std::mutex> lock(mutex_);
        scanCache_ = std::move(sorted);
    }
    WiFi.scanDelete();
}

void WifiManager::startApMode() {
    bool cacheEmpty = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cacheEmpty = scanCache_.empty();
    }
    if (cacheEmpty) {
        runBlockingPreScan();
    }

    WiFi.mode(WIFI_AP);
    uint8_t mac[6] = {0};
    if (esp_wifi_get_mac(WIFI_IF_AP, mac) != ESP_OK) {
        esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    }
    apSsid_ = hidcore::formatApSsid(AP_SSID_PREFIX, mac[4], mac[5]);

    const IPAddress apIp(192, 168, 4, 1);
    const IPAddress netmask(255, 255, 255, 0);
    WiFi.softAPConfig(apIp, apIp, netmask);
    WiFi.softAP(apSsid_.c_str());
    dnsServer_.start(53, "*", apIp);
}

void WifiManager::loop(uint32_t nowMs) {
    const hidcore::WifiMode prevMode = fsm_.mode();

    if (prevMode == hidcore::WifiMode::ApActive) {
        dnsServer_.processNextRequest();
    } else if (prevMode == hidcore::WifiMode::StaConnecting ||
               prevMode == hidcore::WifiMode::StaReconnecting ||
               prevMode == hidcore::WifiMode::StaConnected) {
        const bool staConnected = (WiFi.status() == WL_CONNECTED);

        if (prevMode == hidcore::WifiMode::StaConnected) {
            if (!staConnected) {
                fsm_.onStaDisconnected();
            } else if (static_cast<uint32_t>(nowMs - lastRssiRefreshMs_) >= 1000) {
                lastRssiRefreshMs_ = nowMs;
                refreshStatusSnapshot();
            }
        } else {
            if (staConnected) {
                fsm_.onStaConnected();
                esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
                if (!mdnsStarted_) {
                    if (MDNS.begin(MDNS_HOSTNAME)) {
                        MDNS.addService("http", "tcp", 80);
                        mdnsStarted_ = true;
                    }
                }
                lastRssiRefreshMs_ = nowMs;
            } else {
                fsm_.onStaDisconnected();
                if (fsm_.tick(nowMs, STA_CONNECT_TIMEOUT_MS)) {
                    if (scanActive_) {
                        WiFi.scanDelete();
                        scanActive_ = false;
                        restoreApAfterScan_ = false;
                        scanning_.store(false, std::memory_order_release);
                    }
                    WiFi.setAutoReconnect(false);
                    WiFi.disconnect(false, true);
                    startApMode();
                }
            }
        }
    }

    if (fsm_.mode() != prevMode) {
        atomicMode_.store(fsm_.mode(), std::memory_order_release);
        refreshStatusSnapshot();
        statusDirty_.store(true, std::memory_order_release);
    }

    handleAsyncScan();
}

void WifiManager::handleAsyncScan() {
    if (scanRequested_.exchange(false, std::memory_order_acq_rel)) {
        const hidcore::WifiMode currentMode = fsm_.mode();
        if (currentMode == hidcore::WifiMode::ApActive) {
            if (liveScanInAp_.load(std::memory_order_acquire)) {
                WiFi.mode(WIFI_AP_STA);
                restoreApAfterScan_ = true;
            } else {
                scanning_.store(false, std::memory_order_release);
                return;
            }
        }

        const int res = WiFi.scanNetworks(true, false);
        if (res == WIFI_SCAN_FAILED) {
            if (restoreApAfterScan_) {
                WiFi.mode(WIFI_AP);
                restoreApAfterScan_ = false;
            }
            scanning_.store(false, std::memory_order_release);
        } else {
            scanActive_ = true;
        }
    }

    if (!scanActive_) {
        return;
    }

    const int n = WiFi.scanComplete();
    if (n == WIFI_SCAN_RUNNING) {
        return;
    }

    if (n >= 0) {
        auto sorted = collectScanNetworks(n);
        std::lock_guard<std::mutex> lock(mutex_);
        scanCache_ = std::move(sorted);
    }

    WiFi.scanDelete();
    scanActive_ = false;

    if (restoreApAfterScan_) {
        WiFi.mode(WIFI_AP);
        restoreApAfterScan_ = false;
    }

    scanning_.store(false, std::memory_order_release);
}

void WifiManager::requestScan(bool liveInAp) {
    if (atomicMode_.load(std::memory_order_acquire) == hidcore::WifiMode::ApActive && !liveInAp) {
        return;
    }
    bool expected = false;
    if (scanning_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        liveScanInAp_.store(liveInAp, std::memory_order_release);
        scanRequested_.store(true, std::memory_order_release);
    }
}

std::vector<hidcore::WifiNetwork> WifiManager::getScanResults(bool& scanningOut) const {
    std::lock_guard<std::mutex> lock(mutex_);
    scanningOut = scanning_.load(std::memory_order_acquire);
    return scanCache_;
}

WifiStatus WifiManager::getStatus() const {
    std::lock_guard<std::mutex> lock(mutex_);
    WifiStatus copy = status_;
    copy.scanning = scanning_.load(std::memory_order_acquire);
    return copy;
}

bool WifiManager::consumeStatusDirty() {
    return statusDirty_.exchange(false, std::memory_order_acq_rel);
}

void WifiManager::refreshStatusSnapshot() {
    WifiStatus next;
    next.mode = fsm_.mode();
    next.scanning = scanning_.load(std::memory_order_acquire);

    switch (next.mode) {
        case hidcore::WifiMode::ApActive:
            next.ssid = apSsid_;
            next.ip = WiFi.softAPIP().toString().c_str();
            next.rssi = 0;
            next.mdns.clear();
            break;
        case hidcore::WifiMode::StaConnected:
            next.ssid = savedSsid_;
            next.ip = WiFi.localIP().toString().c_str();
            next.rssi = WiFi.RSSI();
            next.mdns = mdnsStarted_ ? (std::string(MDNS_HOSTNAME) + ".local") : std::string();
            break;
        case hidcore::WifiMode::StaConnecting:
        case hidcore::WifiMode::StaReconnecting:
            next.ssid = savedSsid_;
            next.ip.clear();
            next.rssi = 0;
            next.mdns.clear();
            break;
        case hidcore::WifiMode::Boot:
        default:
            break;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    status_ = std::move(next);
}
