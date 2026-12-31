#include "validation.h"

#include <algorithm>
#include <unordered_map>

namespace hidcore {

bool isValidSsid(const std::string& ssid) {
    if (ssid.empty() || ssid.size() > 32) {
        return false;
    }
    bool hasNonSpace = false;
    for (char ch : ssid) {
        const unsigned char uch = static_cast<unsigned char>(ch);
        if (uch < 0x20 || uch == 0x7F) {
            return false;
        }
        if (ch != ' ') {
            hasNonSpace = true;
        }
    }
    return hasNonSpace;
}

bool isValidPassword(const std::string& pass) {
    if (pass.empty()) {
        return true;
    }
    if (pass.size() < 8 || pass.size() > 63) {
        return false;
    }
    for (char ch : pass) {
        const unsigned char uch = static_cast<unsigned char>(ch);
        if (uch < 0x20 || uch == 0x7F) {
            return false;
        }
    }
    return true;
}

bool isValidBleName(const std::string& name) {
    if (name.empty() || name.size() > 24) {
        return false;
    }
    for (char ch : name) {
        const unsigned char uch = static_cast<unsigned char>(ch);
        if (uch < 0x20 || uch > 0x7E) {
            return false;
        }
    }
    if (name.front() == ' ' || name.back() == ' ') {
        return false;
    }
    return true;
}

std::vector<WifiNetwork> deduplicateAndSortNetworks(
    const std::vector<WifiNetwork>& raw, size_t maxCount) {
    std::unordered_map<std::string, WifiNetwork> bestBySsid;
    bestBySsid.reserve(raw.size());

    for (const auto& net : raw) {
        if (net.ssid.empty()) {
            continue;
        }
        auto it = bestBySsid.find(net.ssid);
        if (it == bestBySsid.end()) {
            bestBySsid.emplace(net.ssid, net);
        } else if (net.rssi > it->second.rssi) {
            it->second = net;
        }
    }

    std::vector<WifiNetwork> result;
    result.reserve(bestBySsid.size());
    for (const auto& kv : bestBySsid) {
        result.push_back(kv.second);
    }

    std::sort(result.begin(), result.end(),
              [](const WifiNetwork& a, const WifiNetwork& b) {
                  if (a.rssi != b.rssi) {
                      return a.rssi > b.rssi;
                  }
                  return a.ssid < b.ssid;
              });

    if (result.size() > maxCount) {
        result.resize(maxCount);
    }
    return result;
}

}  // namespace hidcore
