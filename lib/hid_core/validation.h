#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace hidcore {

struct WifiNetwork {
    std::string ssid;
    int32_t rssi{0};
    bool secure{false};
};

bool isValidSsid(const std::string& ssid);
bool isValidPassword(const std::string& pass);
bool isValidBleName(const std::string& name);

std::vector<WifiNetwork> deduplicateAndSortNetworks(
    const std::vector<WifiNetwork>& raw, size_t maxCount = 20);

}  // namespace hidcore
