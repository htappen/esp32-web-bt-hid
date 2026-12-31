#pragma once

#include <cstdint>
#include <string>

namespace hidcore {

struct ConnectResult {
    bool displaced{false};
    uint32_t displacedClientId{0};
};

class WsSessionTracker {
public:
    ConnectResult onConnect(uint32_t clientId, uint32_t nowMs);
    bool onActivity(uint32_t clientId, uint32_t nowMs);
    bool onDisconnect(uint32_t clientId);
    uint32_t checkTimeout(uint32_t nowMs, uint32_t timeoutMs);

    uint32_t activeClientId() const { return activeClientId_; }
    bool hasActiveClient() const { return activeClientId_ != 0; }

private:
    uint32_t activeClientId_{0};
    uint32_t lastActivityMs_{0};
};

bool shouldCaptiveRedirect(const std::string& host, const std::string& path);

}  // namespace hidcore
