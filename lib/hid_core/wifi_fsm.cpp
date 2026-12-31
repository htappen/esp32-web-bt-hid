#include "wifi_fsm.h"

namespace hidcore {

std::string formatApSsid(const char* prefix, uint8_t mac4, uint8_t mac5) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out = (prefix != nullptr) ? std::string(prefix) : std::string();
    out.push_back(kHex[(mac4 >> 4) & 0x0F]);
    out.push_back(kHex[mac4 & 0x0F]);
    out.push_back(kHex[(mac5 >> 4) & 0x0F]);
    out.push_back(kHex[mac5 & 0x0F]);
    return out;
}

void WifiFsm::start(bool hasSavedSsid, uint32_t nowMs) {
    connectStartMs_ = nowMs;
    mode_ = hasSavedSsid ? WifiMode::StaConnecting : WifiMode::ApActive;
}

void WifiFsm::onStaConnected() {
    if (mode_ == WifiMode::StaConnecting || mode_ == WifiMode::StaReconnecting) {
        mode_ = WifiMode::StaConnected;
    }
}

void WifiFsm::onStaDisconnected() {
    if (mode_ == WifiMode::StaConnected) {
        mode_ = WifiMode::StaReconnecting;
    }
}

bool WifiFsm::tick(uint32_t nowMs, uint32_t timeoutMs) {
    if (mode_ == WifiMode::StaConnecting &&
        static_cast<uint32_t>(nowMs - connectStartMs_) >= timeoutMs) {
        mode_ = WifiMode::ApActive;
        return true;
    }
    return false;
}

}  // namespace hidcore
