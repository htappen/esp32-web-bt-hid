#include "config_store.h"

#include <Preferences.h>

#include "config.h"
#include "validation.h"

namespace {

constexpr const char* kNvsNamespace = "cfg";
constexpr const char* kKeySsid = "ssid";
constexpr const char* kKeyPass = "pass";
constexpr const char* kKeyBleName = "ble_name";

class MutexLock {
public:
    explicit MutexLock(SemaphoreHandle_t mutex) : mutex_(mutex) {
        if (mutex_ != nullptr) {
            xSemaphoreTake(mutex_, portMAX_DELAY);
        }
    }

    ~MutexLock() {
        if (mutex_ != nullptr) {
            xSemaphoreGive(mutex_);
        }
    }

    MutexLock(const MutexLock&) = delete;
    MutexLock& operator=(const MutexLock&) = delete;

private:
    SemaphoreHandle_t mutex_;
};

}  // namespace

ConfigStore::~ConfigStore() {
    if (mutex_ != nullptr) {
        vSemaphoreDelete(mutex_);
        mutex_ = nullptr;
    }
}

bool ConfigStore::begin() {
    if (mutex_ == nullptr) {
        mutex_ = xSemaphoreCreateMutex();
        if (mutex_ == nullptr) {
            return false;
        }
    }

    MutexLock lock(mutex_);

    Preferences prefs;
    if (!prefs.begin(kNvsNamespace, false)) {
        ssid_.clear();
        pass_.clear();
        bleName_ = DEFAULT_BLE_NAME;
        return false;
    }

    std::string loadedSsid;
    std::string loadedPass;
    if (prefs.isKey(kKeySsid)) {
        const String s = prefs.getString(kKeySsid, "");
        loadedSsid.assign(s.c_str(), s.length());
    }
    if (prefs.isKey(kKeyPass)) {
        const String p = prefs.getString(kKeyPass, "");
        loadedPass.assign(p.c_str(), p.length());
    }

    if (hidcore::isValidSsid(loadedSsid) && hidcore::isValidPassword(loadedPass)) {
        ssid_ = loadedSsid;
        pass_ = loadedPass;
    } else {
        ssid_.clear();
        pass_.clear();
    }

    std::string loadedBleName;
    if (prefs.isKey(kKeyBleName)) {
        const String b = prefs.getString(kKeyBleName, "");
        loadedBleName.assign(b.c_str(), b.length());
    }
    if (hidcore::isValidBleName(loadedBleName)) {
        bleName_ = loadedBleName;
    } else {
        bleName_ = DEFAULT_BLE_NAME;
    }

    prefs.end();
    return true;
}

std::string ConfigStore::getSsid() const {
    MutexLock lock(mutex_);
    return ssid_;
}

std::string ConfigStore::getPassword() const {
    MutexLock lock(mutex_);
    return pass_;
}

bool ConfigStore::hasWifiCredentials() const {
    MutexLock lock(mutex_);
    return !ssid_.empty();
}

bool ConfigStore::saveWifi(const std::string& ssid, const std::string& password) {
    if (mutex_ == nullptr) {
        return false;
    }
    if (!hidcore::isValidSsid(ssid) || !hidcore::isValidPassword(password)) {
        return false;
    }

    MutexLock lock(mutex_);

    Preferences prefs;
    if (!prefs.begin(kNvsNamespace, false)) {
        return false;
    }

    const size_t ssidWritten = prefs.putString(kKeySsid, ssid.c_str());
    if (ssidWritten != ssid.size()) {
        prefs.end();
        return false;
    }

    const bool passOk = password.empty()
                            ? (!prefs.isKey(kKeyPass) || prefs.remove(kKeyPass))
                            : (prefs.putString(kKeyPass, password.c_str()) == password.size());

    if (!passOk) {
        if (ssid_.empty()) {
            if (prefs.isKey(kKeySsid)) {
                prefs.remove(kKeySsid);
            }
        } else {
            prefs.putString(kKeySsid, ssid_.c_str());
        }
        prefs.end();
        return false;
    }

    prefs.end();

    ssid_ = ssid;
    pass_ = password;
    return true;
}

bool ConfigStore::clearWifi() {
    if (mutex_ == nullptr) {
        return false;
    }

    MutexLock lock(mutex_);

    Preferences prefs;
    if (!prefs.begin(kNvsNamespace, false)) {
        return false;
    }

    const bool ssidOk = !prefs.isKey(kKeySsid) || prefs.remove(kKeySsid);
    const bool passOk = !prefs.isKey(kKeyPass) || prefs.remove(kKeyPass);
    prefs.end();

    if (!ssidOk || !passOk) {
        return false;
    }

    ssid_.clear();
    pass_.clear();
    return true;
}

std::string ConfigStore::getBleName() const {
    MutexLock lock(mutex_);
    if (hidcore::isValidBleName(bleName_)) {
        return bleName_;
    }
    return DEFAULT_BLE_NAME;
}

bool ConfigStore::saveBleName(const std::string& name) {
    if (mutex_ == nullptr) {
        return false;
    }
    if (!hidcore::isValidBleName(name)) {
        return false;
    }

    MutexLock lock(mutex_);

    Preferences prefs;
    if (!prefs.begin(kNvsNamespace, false)) {
        return false;
    }

    const size_t written = prefs.putString(kKeyBleName, name.c_str());
    prefs.end();

    if (written != name.size()) {
        return false;
    }

    bleName_ = name;
    return true;
}

bool ConfigStore::clear() {
    if (mutex_ == nullptr) {
        return false;
    }

    MutexLock lock(mutex_);

    Preferences prefs;
    if (!prefs.begin(kNvsNamespace, false)) {
        return false;
    }

    const bool ok = prefs.clear();
    prefs.end();

    if (ok) {
        ssid_.clear();
        pass_.clear();
        bleName_ = DEFAULT_BLE_NAME;
    }
    return ok;
}
