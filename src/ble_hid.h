#pragma once

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>

#include <atomic>
#include <cstdint>
#include <string>

#include "hid_state.h"

class NimBLEServer;
class NimBLEHIDDevice;
class NimBLECharacteristic;

struct BleStatus {
    bool connected{false};
    bool encrypted{false};
    bool advertising{false};
    bool bonded{false};
    std::string bondedAddr{};
    std::string deviceName{};
};

class BleHidService {
public:
    BleHidService() = default;
    ~BleHidService() = default;

    BleHidService(const BleHidService&) = delete;
    BleHidService& operator=(const BleHidService&) = delete;

    void begin(const std::string& deviceName);
    bool enqueueEvent(const hidcore::HidEvent& ev);
    void processQueue();
    void releaseAll();
    void restartAdvertising();
    void forgetBond();
    void pauseForOta();
    void resumeAfterOta();

    BleStatus getStatus() const;
    bool consumeStatusDirty();

private:
    class ServerCallbacks;
    class CharCallbacks;
    friend class ServerCallbacks;
    friend class CharCallbacks;

    void configureAdvertising();
    void syncWhitelistAndFilter();
    void purgeNonPrimaryBonds();
    void transmitKeyboardReport(const hidcore::KeyboardReport& report);
    void transmitMouseReport(const hidcore::MouseReport& report);
    void lockStatus() const;
    void unlockStatus() const;
    void lockHid() const;
    void unlockHid() const;

    QueueHandle_t queue_{nullptr};
    SemaphoreHandle_t statusMutex_{nullptr};
    SemaphoreHandle_t hidMutex_{nullptr};

    NimBLEServer* server_{nullptr};
    NimBLEHIDDevice* hid_{nullptr};
    NimBLECharacteristic* inputKbd_{nullptr};
    NimBLECharacteristic* outputKbd_{nullptr};
    NimBLECharacteristic* inputMouse_{nullptr};
    ServerCallbacks* serverCallbacks_{nullptr};
    CharCallbacks* charCallbacks_{nullptr};

    hidcore::HidState hidState_{};
    hidcore::MouseDeltaAccumulator mouseAcc_{};

    // Protected by statusMutex_
    BleStatus status_{};
    uint16_t connHandle_{0xFFFF};
    uint32_t connectTimeMs_{0};
    bool kbdSubscribed_{false};
    bool mouseSubscribed_{false};

    bool hasPrimaryBond_{false};
    uint8_t primaryAddrVal_[6]{};
    uint8_t primaryAddrType_{0};

    bool connParamsPending_{false};
    bool whitelistSyncPending_{false};
    bool releaseAllPending_{false};
    bool purgeNonPrimaryBondsPending_{false};
    bool unauthDisconnectSent_{false};
    bool unauthDisconnectPending_{false};
    uint16_t unauthHandle_{0xFFFF};
    bool strangerDisconnectPending_{false};
    bool strangerRejected_{false};
    uint16_t strangerHandle_{0xFFFF};
    uint8_t strangerAddrVal_[6]{};
    uint8_t strangerAddrType_{0};

    std::atomic<bool> initialized_{false};
    std::atomic<bool> pausedForOta_{false};
    std::atomic<bool> statusDirty_{false};
};
