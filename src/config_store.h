#pragma once

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <string>

class ConfigStore {
public:
    ConfigStore() = default;
    ~ConfigStore();

    ConfigStore(const ConfigStore&) = delete;
    ConfigStore& operator=(const ConfigStore&) = delete;

    bool begin();

    std::string getSsid() const;
    std::string getPassword() const;
    bool hasWifiCredentials() const;
    bool saveWifi(const std::string& ssid, const std::string& password);
    bool clearWifi();

    std::string getBleName() const;
    bool saveBleName(const std::string& name);

    bool clear();

private:
    mutable SemaphoreHandle_t mutex_{nullptr};
    std::string ssid_;
    std::string pass_;
    std::string bleName_;
};
