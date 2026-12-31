#pragma once

#include <cstdint>
#include <string>

namespace hidcore {

enum class WifiMode : uint8_t {
    Boot = 0,
    StaConnecting = 1,
    StaConnected = 2,
    StaReconnecting = 3,
    ApActive = 4
};

std::string formatApSsid(const char* prefix, uint8_t mac4, uint8_t mac5);

class WifiFsm {
public:
    void start(bool hasSavedSsid, uint32_t nowMs);
    void onStaConnected();
    void onStaDisconnected();
    bool tick(uint32_t nowMs, uint32_t timeoutMs = 15000);

    WifiMode mode() const { return mode_; }

private:
    WifiMode mode_{WifiMode::Boot};
    uint32_t connectStartMs_{0};
};

}  // namespace hidcore
