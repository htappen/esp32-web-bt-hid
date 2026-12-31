#include "ws_session.h"

namespace hidcore {

namespace {

bool isApHost(const std::string& host) {
    return host == "192.168.4.1" || host == "192.168.4.1:80";
}

std::string stripQuery(const std::string& path) {
    const size_t q = path.find('?');
    return (q == std::string::npos) ? path : path.substr(0, q);
}

bool isCaptiveProbePath(const std::string& cleanPath) {
    return cleanPath == "/generate_204" ||
           cleanPath == "/hotspot-detect.html" ||
           cleanPath == "/ncsi.txt" ||
           cleanPath == "/connecttest.txt" ||
           cleanPath == "/canonical.html" ||
           cleanPath == "/success.txt" ||
           cleanPath == "/fwlink";
}

}  // namespace

ConnectResult WsSessionTracker::onConnect(uint32_t clientId, uint32_t nowMs) {
    ConnectResult result{};
    if (clientId == 0) {
        return result;
    }
    if (activeClientId_ != 0 && activeClientId_ != clientId) {
        result.displaced = true;
        result.displacedClientId = activeClientId_;
    }
    activeClientId_ = clientId;
    lastActivityMs_ = nowMs;
    return result;
}

bool WsSessionTracker::onActivity(uint32_t clientId, uint32_t nowMs) {
    if (activeClientId_ == 0 || clientId != activeClientId_) {
        return false;
    }
    lastActivityMs_ = nowMs;
    return true;
}

bool WsSessionTracker::onDisconnect(uint32_t clientId) {
    if (activeClientId_ == 0 || clientId != activeClientId_) {
        return false;
    }
    activeClientId_ = 0;
    lastActivityMs_ = 0;
    return true;
}

uint32_t WsSessionTracker::checkTimeout(uint32_t nowMs, uint32_t timeoutMs) {
    if (activeClientId_ == 0) {
        return 0;
    }
    const int32_t elapsed = static_cast<int32_t>(nowMs - lastActivityMs_);
    if (elapsed < 0) {
        return 0;
    }
    if (static_cast<uint32_t>(elapsed) >= timeoutMs) {
        const uint32_t timedOutId = activeClientId_;
        activeClientId_ = 0;
        lastActivityMs_ = 0;
        return timedOutId;
    }
    return 0;
}

bool shouldCaptiveRedirect(const std::string& host, const std::string& path) {
    const std::string cleanPath = stripQuery(path);

    if (cleanPath == "/favicon.ico" ||
        cleanPath == "/ws" ||
        cleanPath == "/api" ||
        cleanPath.rfind("/api/", 0) == 0) {
        return false;
    }

    if (isCaptiveProbePath(cleanPath)) {
        return true;
    }

    if (!isApHost(host)) {
        return true;
    }

    return false;
}

}  // namespace hidcore
