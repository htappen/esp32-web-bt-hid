#include "ble_hid.h"

#include <Arduino.h>
#include <NimBLEDevice.h>
#include <NimBLEHIDDevice.h>
#ifdef USING_NIMBLE_ARDUINO_HEADERS
#include "nimble/nimble/host/services/gap/include/services/gap/ble_svc_gap.h"
#else
#include "services/gap/ble_svc_gap.h"
#endif

#include <cstring>

#include "config.h"
#include "hid_descriptor.h"

namespace {

constexpr uint16_t kInvalidConnHandle = BLE_HS_CONN_HANDLE_NONE;

bool addrMatches(const NimBLEAddress& addr, const uint8_t val[6], uint8_t type) {
    return addr.getType() == type && std::memcmp(addr.getVal(), val, 6) == 0;
}

void storeAddr(const NimBLEAddress& addr, uint8_t val[6], uint8_t& type) {
    std::memcpy(val, addr.getVal(), 6);
    type = addr.getType();
}

NimBLEAddress loadAddr(const uint8_t val[6], uint8_t type) {
    ble_addr_t raw{};
    raw.type = type;
    std::memcpy(raw.val, val, 6);
    return NimBLEAddress(raw);
}

}  // namespace

class BleHidService::ServerCallbacks : public NimBLEServerCallbacks {
public:
    explicit ServerCallbacks(BleHidService& owner) : owner_(owner) {}

    void onConnect(NimBLEServer* pServer, NimBLEConnInfo& connInfo) override {
        if (owner_.pausedForOta_.load()) {
            if (pServer != nullptr) {
                pServer->advertiseOnDisconnect(false);
            }
            owner_.lockStatus();
            owner_.unauthDisconnectPending_ = true;
            owner_.unauthHandle_ = connInfo.getConnHandle();
            owner_.unlockStatus();
            return;
        }

        owner_.lockStatus();
        if (owner_.status_.connected && owner_.connHandle_ != kInvalidConnHandle &&
            owner_.connHandle_ != connInfo.getConnHandle()) {
            // Single-host exclusivity: reject concurrent extra connection without restarting adv.
            owner_.unauthDisconnectPending_ = true;
            owner_.unauthHandle_ = connInfo.getConnHandle();
            owner_.unlockStatus();
            if (pServer != nullptr) {
                pServer->advertiseOnDisconnect(false);
            }
            return;
        }

        owner_.status_.connected = true;
        owner_.status_.encrypted = connInfo.isEncrypted();
        owner_.status_.advertising = false;
        owner_.connHandle_ = connInfo.getConnHandle();
        owner_.connectTimeMs_ = millis();
        owner_.kbdSubscribed_ = false;
        owner_.mouseSubscribed_ = false;
        owner_.connParamsPending_ = false;
        owner_.unauthDisconnectSent_ = false;
        owner_.strangerRejected_ = false;
        owner_.unlockStatus();

        if (pServer != nullptr) {
            pServer->advertiseOnDisconnect(!owner_.pausedForOta_.load());
        }
        owner_.statusDirty_.store(true);
    }

    void onDisconnect(NimBLEServer* pServer, NimBLEConnInfo& connInfo, int reason) override {
        (void)reason;
        owner_.lockStatus();
        const bool isActivePeer = (connInfo.getConnHandle() == owner_.connHandle_) ||
                                  (pServer != nullptr && pServer->getConnectedCount() == 0);
        if (isActivePeer) {
            owner_.status_.connected = false;
            owner_.status_.encrypted = false;
            owner_.status_.advertising = !owner_.pausedForOta_.load();
            owner_.connHandle_ = kInvalidConnHandle;
            owner_.kbdSubscribed_ = false;
            owner_.mouseSubscribed_ = false;
            owner_.connParamsPending_ = false;
            owner_.unauthDisconnectPending_ = false;
            owner_.unauthDisconnectSent_ = false;
            owner_.releaseAllPending_ = true;
            if (owner_.strangerRejected_) {
                owner_.strangerRejected_ = false;
                owner_.purgeNonPrimaryBondsPending_ = true;
            }
        } else {
            owner_.purgeNonPrimaryBondsPending_ = true;
        }
        owner_.unlockStatus();

        if (isActivePeer && pServer != nullptr) {
            pServer->advertiseOnDisconnect(!owner_.pausedForOta_.load());
        }
        owner_.statusDirty_.store(true);
    }

    void onIdentity(NimBLEConnInfo& connInfo) override {
        const NimBLEAddress idAddr = connInfo.getIdAddress();
        if (idAddr.isNull()) {
            return;
        }

        owner_.lockStatus();
        if (!owner_.hasPrimaryBond_) {
            owner_.hasPrimaryBond_ = true;
            storeAddr(idAddr, owner_.primaryAddrVal_, owner_.primaryAddrType_);
            owner_.status_.bonded = true;
            owner_.status_.bondedAddr = idAddr.toString();
            owner_.whitelistSyncPending_ = true;
            owner_.unlockStatus();
            owner_.statusDirty_.store(true);
            return;
        }

        if (!addrMatches(idAddr, owner_.primaryAddrVal_, owner_.primaryAddrType_)) {
            owner_.strangerDisconnectPending_ = true;
            owner_.strangerRejected_ = true;
            owner_.purgeNonPrimaryBondsPending_ = true;
            owner_.strangerHandle_ = connInfo.getConnHandle();
            storeAddr(idAddr, owner_.strangerAddrVal_, owner_.strangerAddrType_);
        }
        owner_.unlockStatus();
    }

    void onAuthenticationComplete(NimBLEConnInfo& connInfo) override {
        if (!connInfo.isEncrypted()) {
            owner_.lockStatus();
            owner_.unauthDisconnectPending_ = true;
            owner_.unauthHandle_ = connInfo.getConnHandle();
            owner_.purgeNonPrimaryBondsPending_ = true;
            owner_.unlockStatus();
            return;
        }

        const NimBLEAddress idAddr = connInfo.getIdAddress();

        owner_.lockStatus();
        if (owner_.hasPrimaryBond_ && !idAddr.isNull() &&
            !addrMatches(idAddr, owner_.primaryAddrVal_, owner_.primaryAddrType_)) {
            owner_.strangerDisconnectPending_ = true;
            owner_.strangerRejected_ = true;
            owner_.purgeNonPrimaryBondsPending_ = true;
            owner_.strangerHandle_ = connInfo.getConnHandle();
            storeAddr(idAddr, owner_.strangerAddrVal_, owner_.strangerAddrType_);
            owner_.unlockStatus();
            return;
        }

        if (!owner_.hasPrimaryBond_ && connInfo.isBonded() && !idAddr.isNull()) {
            owner_.hasPrimaryBond_ = true;
            storeAddr(idAddr, owner_.primaryAddrVal_, owner_.primaryAddrType_);
            owner_.status_.bonded = true;
            owner_.status_.bondedAddr = idAddr.toString();
            owner_.whitelistSyncPending_ = true;
        }

        if (connInfo.getConnHandle() == owner_.connHandle_) {
            owner_.status_.encrypted = true;
            owner_.connParamsPending_ = true;
        }
        owner_.unlockStatus();

        owner_.statusDirty_.store(true);
    }

private:
    BleHidService& owner_;
};

class BleHidService::CharCallbacks : public NimBLECharacteristicCallbacks {
public:
    explicit CharCallbacks(BleHidService& owner) : owner_(owner) {}

    void onSubscribe(NimBLECharacteristic* pCharacteristic,
                     NimBLEConnInfo& connInfo,
                     uint16_t subValue) override {
        const bool subscribed = (subValue != 0);
        owner_.lockStatus();
        if (connInfo.getConnHandle() == owner_.connHandle_) {
            if (pCharacteristic == owner_.inputKbd_) {
                owner_.kbdSubscribed_ = subscribed;
            } else if (pCharacteristic == owner_.inputMouse_) {
                owner_.mouseSubscribed_ = subscribed;
            }
        }
        owner_.unlockStatus();
    }

    void onWrite(NimBLECharacteristic* pCharacteristic, NimBLEConnInfo& connInfo) override {
        (void)pCharacteristic;
        (void)connInfo;
        // Host keyboard LED output report accepted silently.
    }

private:
    BleHidService& owner_;
};

void BleHidService::lockStatus() const {
    if (statusMutex_ != nullptr) {
        xSemaphoreTake(statusMutex_, portMAX_DELAY);
    }
}

void BleHidService::unlockStatus() const {
    if (statusMutex_ != nullptr) {
        xSemaphoreGive(statusMutex_);
    }
}

void BleHidService::lockHid() const {
    if (hidMutex_ != nullptr) {
        xSemaphoreTake(hidMutex_, portMAX_DELAY);
    }
}

void BleHidService::unlockHid() const {
    if (hidMutex_ != nullptr) {
        xSemaphoreGive(hidMutex_);
    }
}

void BleHidService::begin(const std::string& deviceName) {
    if (initialized_.load()) {
        return;
    }

    if (queue_ == nullptr) {
        queue_ = xQueueCreate(64, sizeof(hidcore::HidEvent));
    }
    if (statusMutex_ == nullptr) {
        statusMutex_ = xSemaphoreCreateMutex();
    }
    if (hidMutex_ == nullptr) {
        hidMutex_ = xSemaphoreCreateMutex();
    }

    const std::string effectiveName = deviceName.empty() ? DEFAULT_BLE_NAME : deviceName;

    lockStatus();
    status_ = BleStatus{};
    status_.deviceName = effectiveName;
    connHandle_ = kInvalidConnHandle;
    unlockStatus();

    NimBLEDevice::init(effectiveName);
    ble_svc_gap_device_appearance_set(HID_KEYBOARD);
    NimBLEDevice::setSecurityAuth(true, false, true);
    NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);
    NimBLEDevice::setSecurityInitKey(BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID);
    NimBLEDevice::setSecurityRespKey(BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID);

    server_ = NimBLEDevice::createServer();
    serverCallbacks_ = new ServerCallbacks(*this);
    charCallbacks_ = new CharCallbacks(*this);
    server_->setCallbacks(serverCallbacks_, true);
    server_->advertiseOnDisconnect(true);

    hid_ = new NimBLEHIDDevice(server_);
    inputKbd_ = hid_->getInputReport(hidcore::kReportIdKeyboard);
    outputKbd_ = hid_->getOutputReport(hidcore::kReportIdKeyboard);
    inputMouse_ = hid_->getInputReport(hidcore::kReportIdMouse);

    inputKbd_->setCallbacks(charCallbacks_);
    outputKbd_->setCallbacks(charCallbacks_);
    inputMouse_->setCallbacks(charCallbacks_);

    hid_->setManufacturer("esp32-web-bt-hid");
    hid_->setPnp(0x02, 0x303A, 0x8001, 0x0100);
    hid_->setHidInfo(0x00, 0x01);
    hid_->setReportMap(const_cast<uint8_t*>(hidcore::kCompositeHidReportMap),
                       static_cast<uint16_t>(hidcore::kCompositeHidReportMapLen));
    hid_->setBatteryLevel(100);

    const uint8_t zeroKbd[sizeof(hidcore::KeyboardReport)] = {};
    const uint8_t zeroMouse[sizeof(hidcore::MouseReport)] = {};
    inputKbd_->setValue(zeroKbd, sizeof(zeroKbd));
    inputMouse_->setValue(zeroMouse, sizeof(zeroMouse));

    server_->start();

    // Restore single-host bond lock if a primary bond already exists in NVS.
    const int numBonds = NimBLEDevice::getNumBonds();
    if (numBonds > 0) {
        const NimBLEAddress bondedAddr = NimBLEDevice::getBondedAddress(0);
        // Clean up any unexpected extra bond slots beyond index 0.
        for (int i = numBonds - 1; i >= 1; --i) {
            NimBLEDevice::deleteBond(NimBLEDevice::getBondedAddress(i));
        }

        if (!bondedAddr.isNull()) {
            NimBLEDevice::whiteListAdd(bondedAddr);
            lockStatus();
            hasPrimaryBond_ = true;
            storeAddr(bondedAddr, primaryAddrVal_, primaryAddrType_);
            status_.bonded = true;
            status_.bondedAddr = bondedAddr.toString();
            unlockStatus();
        }
    }

    configureAdvertising();

    NimBLEAdvertising* pAdv = NimBLEDevice::getAdvertising();
    const bool started = pAdv->start();

    lockStatus();
    status_.advertising = started;
    unlockStatus();

    initialized_.store(true);
    statusDirty_.store(true);
}

void BleHidService::configureAdvertising() {
    NimBLEAdvertising* pAdv = NimBLEDevice::getAdvertising();
    if (pAdv == nullptr || hid_ == nullptr) {
        return;
    }

    lockStatus();
    const std::string name = status_.deviceName;
    const bool hasBond = hasPrimaryBond_;
    const NimBLEAddress primaryAddr = loadAddr(primaryAddrVal_, primaryAddrType_);
    unlockStatus();

    const bool useWhitelist = hasBond && !primaryAddr.isNull() && NimBLEDevice::onWhiteList(primaryAddr);

    NimBLEAdvertisementData advData;
    advData.setFlags(BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP);
    advData.setAppearance(HID_KEYBOARD);
    advData.addServiceUUID(hid_->getHidService()->getUUID());

    if (name.size() <= 18) {
        pAdv->enableScanResponse(false);
        advData.setName(name);
        pAdv->setAdvertisementData(advData);
    } else {
        pAdv->enableScanResponse(true);
        pAdv->setAdvertisementData(advData);

        NimBLEAdvertisementData scanRespData;
        scanRespData.setName(name);
        pAdv->setScanResponseData(scanRespData);
    }

    pAdv->setScanFilter(false, useWhitelist);
}

void BleHidService::syncWhitelistAndFilter() {
    lockStatus();
    const bool hasBond = hasPrimaryBond_;
    const NimBLEAddress primaryAddr = loadAddr(primaryAddrVal_, primaryAddrType_);
    const bool connected = status_.connected;
    unlockStatus();

    NimBLEAdvertising* pAdv = NimBLEDevice::getAdvertising();
    if (pAdv == nullptr) {
        return;
    }

    const bool wasAdvertising = pAdv->isAdvertising();
    if (wasAdvertising) {
        pAdv->stop();
    }

    if (hasBond && !primaryAddr.isNull() && NimBLEDevice::whiteListAdd(primaryAddr)) {
        pAdv->setScanFilter(false, true);
    } else {
        pAdv->setScanFilter(false, false);
    }

    if (wasAdvertising && !connected && !pausedForOta_.load()) {
        pAdv->start();
    }
}

void BleHidService::purgeNonPrimaryBonds() {
    lockStatus();
    const bool hasBond = hasPrimaryBond_;
    const NimBLEAddress primaryAddr = loadAddr(primaryAddrVal_, primaryAddrType_);
    unlockStatus();

    const int numBonds = NimBLEDevice::getNumBonds();
    for (int i = numBonds - 1; i >= 0; --i) {
        const NimBLEAddress addr = NimBLEDevice::getBondedAddress(i);
        if (addr.isNull()) {
            continue;
        }
        if (!hasBond || addr != primaryAddr) {
            NimBLEDevice::deleteBond(addr);
        }
    }
}

bool BleHidService::enqueueEvent(const hidcore::HidEvent& ev) {
    if (queue_ == nullptr) {
        return false;
    }
    return xQueueSend(queue_, &ev, 0) == pdTRUE;
}

void BleHidService::transmitKeyboardReport(const hidcore::KeyboardReport& report) {
    if (inputKbd_ == nullptr) {
        return;
    }
    inputKbd_->setValue(reinterpret_cast<const uint8_t*>(&report), sizeof(report));
    inputKbd_->notify();
}

void BleHidService::transmitMouseReport(const hidcore::MouseReport& report) {
    if (inputMouse_ == nullptr) {
        return;
    }
    inputMouse_->setValue(reinterpret_cast<const uint8_t*>(&report), sizeof(report));
    inputMouse_->notify();
}

void BleHidService::releaseAll() {
    lockHid();
    hidState_.releaseAll();
    mouseAcc_.reset();
    const hidcore::KeyboardReport kbdRpt = hidState_.keyboardReport();
    const hidcore::MouseReport mouseRpt = hidState_.mouseReport(0, 0, 0);
    unlockHid();

    lockStatus();
    const bool kbdReady = status_.connected && status_.encrypted && kbdSubscribed_;
    const bool mouseReady = status_.connected && status_.encrypted && mouseSubscribed_;
    unlockStatus();

    if (kbdReady) {
        transmitKeyboardReport(kbdRpt);
    }
    if (mouseReady) {
        transmitMouseReport(mouseRpt);
    }
}

void BleHidService::processQueue() {
    if (!initialized_.load()) {
        return;
    }

    // 1. Handle pending stranger disconnect & bond cleanup.
    bool doStrangerDisconnect = false;
    uint16_t strangerHandle = kInvalidConnHandle;
    NimBLEAddress strangerAddr{};

    bool doUnauthDisconnect = false;
    uint16_t unauthHandle = kInvalidConnHandle;

    bool doPurgeBonds = false;
    bool doWhitelistSync = false;
    bool doConnParams = false;
    bool doReleaseAll = false;

    lockStatus();
    if (strangerDisconnectPending_) {
        strangerDisconnectPending_ = false;
        doStrangerDisconnect = true;
        doPurgeBonds = true;
        strangerHandle = strangerHandle_;
        strangerAddr = loadAddr(strangerAddrVal_, strangerAddrType_);
    }
    if (unauthDisconnectPending_) {
        unauthDisconnectPending_ = false;
        doUnauthDisconnect = true;
        unauthHandle = unauthHandle_;
    }
    if (purgeNonPrimaryBondsPending_) {
        purgeNonPrimaryBondsPending_ = false;
        doPurgeBonds = true;
    }
    if (whitelistSyncPending_) {
        whitelistSyncPending_ = false;
        doWhitelistSync = true;
    }
    if (connParamsPending_) {
        connParamsPending_ = false;
        doConnParams = status_.connected && status_.encrypted && (connHandle_ != kInvalidConnHandle);
    }
    if (releaseAllPending_) {
        releaseAllPending_ = false;
        doReleaseAll = true;
    }

    const bool connected = status_.connected;
    const bool encrypted = status_.encrypted;
    const uint16_t connHandle = connHandle_;
    const uint32_t connectTimeMs = connectTimeMs_;
    const bool unauthDisconnectSent = unauthDisconnectSent_;
    const bool kbdReady = connected && encrypted && kbdSubscribed_;
    const bool mouseReady = connected && encrypted && mouseSubscribed_;
    unlockStatus();

    if (doStrangerDisconnect) {
        if (server_ != nullptr && strangerHandle != kInvalidConnHandle) {
            if (connected && strangerHandle != connHandle) {
                server_->advertiseOnDisconnect(false);
            }
            server_->disconnect(strangerHandle);
        }
        if (!strangerAddr.isNull()) {
            NimBLEDevice::deleteBond(strangerAddr);
        }
        doWhitelistSync = true;
    }

    if (doUnauthDisconnect && server_ != nullptr) {
        if (unauthHandle != kInvalidConnHandle) {
            if (connected && unauthHandle != connHandle) {
                server_->advertiseOnDisconnect(false);
            }
            server_->disconnect(unauthHandle);
        }
        for (uint16_t peerHandle : server_->getPeerDevices()) {
            if (peerHandle != connHandle) {
                if (connected) {
                    server_->advertiseOnDisconnect(false);
                }
                server_->disconnect(peerHandle);
            }
        }
    }

    if (doPurgeBonds) {
        purgeNonPrimaryBonds();
    }

    // 2. Unauthenticated squatting watchdog (fire once per connection).
    if (!unauthDisconnectSent && connected && !encrypted && connHandle != kInvalidConnHandle &&
        static_cast<uint32_t>(millis() - connectTimeMs) > BLE_UNAUTH_TIMEOUT_MS) {
        lockStatus();
        unauthDisconnectSent_ = true;
        unlockStatus();
        if (server_ != nullptr) {
            server_->disconnect(connHandle);
        }
    }

    // 3. Synchronize whitelist + filter policy safely outside NimBLE callbacks.
    if (doWhitelistSync) {
        syncWhitelistAndFilter();
    }

    // 4. Request balanced BLE connection parameters post-encryption.
    if (doConnParams && server_ != nullptr && connHandle != kInvalidConnHandle) {
        server_->updateConnParams(connHandle,
                                  BLE_CONN_MIN_INTERVAL,
                                  BLE_CONN_MAX_INTERVAL,
                                  0,
                                  BLE_CONN_TIMEOUT);
    }

    // 5. Reset HID state if link dropped.
    if (doReleaseAll) {
        releaseAll();
    }

    // 6. Drain FreeRTOS HID event queue with contiguous MouseMove coalescing.
    if (queue_ == nullptr) {
        return;
    }

    int mouseChunksSent = 0;
    if (mouseReady) {
        while (mouseChunksSent < 2) {
            hidcore::MouseReport rpt{};
            bool popped = false;
            lockHid();
            if (mouseAcc_.hasPending()) {
                popped = mouseAcc_.popChunk(rpt, hidState_.mouseButtons());
            }
            unlockHid();
            if (!popped) {
                break;
            }
            transmitMouseReport(rpt);
            ++mouseChunksSent;
        }
        lockHid();
        const bool stillPending = mouseAcc_.hasPending();
        unlockHid();
        if (stillPending) {
            return;
        }
    } else {
        lockHid();
        mouseAcc_.reset();
        unlockHid();
    }

    hidcore::HidEvent peekEv{};
    while (xQueuePeek(queue_, &peekEv, 0) == pdTRUE) {
        if (peekEv.type == hidcore::HidEventType::MouseMove) {
            if (mouseReady && mouseChunksSent >= 2) {
                break;
            }

            hidcore::HidEvent ev{};
            if (xQueueReceive(queue_, &ev, 0) != pdTRUE) {
                break;
            }

            if (mouseReady) {
                lockHid();
                mouseAcc_.add(ev.dx, ev.dy, ev.wheel);

                hidcore::HidEvent nextEv{};
                while (xQueuePeek(queue_, &nextEv, 0) == pdTRUE &&
                       nextEv.type == hidcore::HidEventType::MouseMove) {
                    if (xQueueReceive(queue_, &nextEv, 0) == pdTRUE) {
                        mouseAcc_.add(nextEv.dx, nextEv.dy, nextEv.wheel);
                    } else {
                        break;
                    }
                }
                unlockHid();

                bool stillPending = false;
                while (mouseChunksSent < 2) {
                    hidcore::MouseReport rpt{};
                    bool popped = false;
                    lockHid();
                    if (mouseAcc_.hasPending()) {
                        popped = mouseAcc_.popChunk(rpt, hidState_.mouseButtons());
                    }
                    stillPending = mouseAcc_.hasPending();
                    unlockHid();
                    if (!popped) {
                        break;
                    }
                    transmitMouseReport(rpt);
                    ++mouseChunksSent;
                }
                if (stillPending) {
                    break;
                }
            }
            continue;
        }

        hidcore::HidEvent ev{};
        if (xQueueReceive(queue_, &ev, 0) != pdTRUE) {
            break;
        }

        switch (ev.type) {
            case hidcore::HidEventType::KeyDown: {
                lockHid();
                const bool changed = hidState_.applyKeyDown(ev.keycode, ev.modifiers);
                const hidcore::KeyboardReport rpt = hidState_.keyboardReport();
                unlockHid();
                if (changed && kbdReady) {
                    transmitKeyboardReport(rpt);
                }
                break;
            }

            case hidcore::HidEventType::KeyUp: {
                lockHid();
                const bool changed = hidState_.applyKeyUp(ev.keycode, ev.modifiers);
                const hidcore::KeyboardReport rpt = hidState_.keyboardReport();
                unlockHid();
                if (changed && kbdReady) {
                    transmitKeyboardReport(rpt);
                }
                break;
            }

            case hidcore::HidEventType::MouseButtons: {
                lockHid();
                const bool changed = hidState_.applyMouseButtons(ev.buttons);
                const hidcore::MouseReport rpt = hidState_.mouseReport(0, 0, 0);
                unlockHid();
                if (changed && mouseReady) {
                    transmitMouseReport(rpt);
                }
                break;
            }

            case hidcore::HidEventType::ReleaseAll:
                releaseAll();
                break;

            case hidcore::HidEventType::MouseMove:
            case hidcore::HidEventType::Ping:
                break;
        }
    }
}

void BleHidService::restartAdvertising() {
    if (!initialized_.load() || pausedForOta_.load()) {
        return;
    }

    lockStatus();
    const bool connected = status_.connected;
    const uint16_t connHandle = connHandle_;
    unlockStatus();

    if (connected && connHandle != kInvalidConnHandle && server_ != nullptr) {
        server_->disconnect(connHandle);
        return;
    }

    NimBLEAdvertising* pAdv = NimBLEDevice::getAdvertising();
    if (pAdv != nullptr) {
        if (!pAdv->isAdvertising()) {
            pAdv->start();
        }
        lockStatus();
        status_.advertising = pAdv->isAdvertising();
        unlockStatus();
        statusDirty_.store(true);
    }
}

void BleHidService::forgetBond() {
    if (!initialized_.load()) {
        return;
    }

    if (queue_ != nullptr) {
        xQueueReset(queue_);
    }
    releaseAll();

    lockStatus();
    const bool connected = status_.connected;
    const uint16_t connHandle = connHandle_;
    hasPrimaryBond_ = false;
    std::memset(primaryAddrVal_, 0, sizeof(primaryAddrVal_));
    primaryAddrType_ = 0;
    status_.bonded = false;
    status_.bondedAddr.clear();
    whitelistSyncPending_ = false;
    strangerDisconnectPending_ = false;
    strangerRejected_ = false;
    purgeNonPrimaryBondsPending_ = false;
    unlockStatus();

    if (connected && connHandle != kInvalidConnHandle && server_ != nullptr) {
        server_->disconnect(connHandle);
    }

    NimBLEAdvertising* pAdv = NimBLEDevice::getAdvertising();
    if (pAdv != nullptr) {
        pAdv->stop();
    }

    while (NimBLEDevice::getWhiteListCount() > 0) {
        if (!NimBLEDevice::whiteListRemove(NimBLEDevice::getWhiteListAddress(0))) {
            break;
        }
    }
    NimBLEDevice::deleteAllBonds();

    if (server_ != nullptr) {
        server_->advertiseOnDisconnect(!pausedForOta_.load());
    }

    bool advActive = false;
    if (pAdv != nullptr) {
        pAdv->setScanFilter(false, false);
        if (!pausedForOta_.load()) {
            pAdv->start();
            advActive = pAdv->isAdvertising();
        }
    }

    lockStatus();
    status_.advertising = advActive;
    unlockStatus();
    statusDirty_.store(true);
}

void BleHidService::pauseForOta() {
    if (!initialized_.load()) {
        return;
    }

    pausedForOta_.store(true);
    if (queue_ != nullptr) {
        xQueueReset(queue_);
    }
    releaseAll();

    if (server_ != nullptr) {
        server_->advertiseOnDisconnect(false);
    }

    NimBLEAdvertising* pAdv = NimBLEDevice::getAdvertising();
    if (pAdv != nullptr) {
        pAdv->stop();
    }

    lockStatus();
    const bool connected = status_.connected;
    const uint16_t connHandle = connHandle_;
    status_.advertising = false;
    unlockStatus();

    if (connected && connHandle != kInvalidConnHandle && server_ != nullptr) {
        server_->disconnect(connHandle);
    }

    statusDirty_.store(true);
}

void BleHidService::resumeAfterOta() {
    if (!initialized_.load()) {
        return;
    }

    pausedForOta_.store(false);

    if (server_ != nullptr) {
        server_->advertiseOnDisconnect(true);
    }

    syncWhitelistAndFilter();

    NimBLEAdvertising* pAdv = NimBLEDevice::getAdvertising();
    bool advActive = false;
    if (pAdv != nullptr) {
        if (!pAdv->isAdvertising()) {
            pAdv->start();
        }
        advActive = pAdv->isAdvertising();
    }

    lockStatus();
    status_.advertising = advActive;
    unlockStatus();
    statusDirty_.store(true);
}

BleStatus BleHidService::getStatus() const {
    lockStatus();
    BleStatus copy = status_;
    unlockStatus();

    if (initialized_.load() && !copy.connected && !pausedForOta_.load()) {
        NimBLEAdvertising* pAdv = NimBLEDevice::getAdvertising();
        if (pAdv != nullptr) {
            copy.advertising = pAdv->isAdvertising();
        }
    }
    return copy;
}

bool BleHidService::consumeStatusDirty() {
    return statusDirty_.exchange(false);
}
