#include "web_server.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <Update.h>
#include <esp_timer.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "hid_state.h"
#include "ota_validate.h"
#include "validation.h"
#include "web_assets.h"

namespace {

constexpr size_t kMaxJsonBodyBytes = 512;
constexpr const char* kCaptiveRedirectUrl = "http://192.168.4.1/";

constexpr uint8_t kBitBleAdvertise = 1u << 0;
constexpr uint8_t kBitBleForget = 1u << 1;
constexpr uint8_t kBitReboot = 1u << 2;
constexpr uint8_t kBitFactoryReset = 1u << 3;

struct JsonBodyBuf {
    size_t len;
    bool tooLarge;
    char data[kMaxJsonBodyBytes + 1];
};

struct OtaReqState {
    bool ownsGuard;
    bool headerValidated;
    bool updateStarted;
    bool finished;
    bool failed;
    uint16_t errorCode;
    char errorMsg[96];
    size_t hdrLen;
    uint8_t hdrBuf[36];
};

const char* wifiModeToString(hidcore::WifiMode mode) {
    switch (mode) {
        case hidcore::WifiMode::ApActive:
            return "ap";
        case hidcore::WifiMode::StaConnected:
            return "sta";
        case hidcore::WifiMode::StaConnecting:
        case hidcore::WifiMode::Boot:
            return "connecting";
        case hidcore::WifiMode::StaReconnecting:
            return "reconnecting";
        default:
            return "connecting";
    }
}

const char* otaHeaderErrorText(hidcore::OtaHeaderResult res) {
    switch (res) {
        case hidcore::OtaHeaderResult::TooSmall:
            return "Firmware image too small";
        case hidcore::OtaHeaderResult::TooLarge:
            return "Firmware image exceeds OTA slot size";
        case hidcore::OtaHeaderResult::BadImageMagic:
            return "Invalid ESP image magic (expected 0xE9)";
        case hidcore::OtaHeaderResult::BadChipId:
            return "Wrong chip ID (expected ESP32-S3)";
        case hidcore::OtaHeaderResult::BadAppDescMagic:
            return "Invalid app descriptor (upload firmware.bin, not factory.bin)";
        case hidcore::OtaHeaderResult::Ok:
        default:
            return "OK";
    }
}

void sendJsonOk(AsyncWebServerRequest* request) {
    request->send(200, "application/json", "{\"ok\":true}");
}

void sendJsonError(AsyncWebServerRequest* request, int statusCode, const char* msg) {
    JsonDocument doc;
    doc["error"] = (msg != nullptr && msg[0] != '\0') ? msg : "Request failed";
    String out;
    serializeJson(doc, out);
    request->send(statusCode, "application/json", out);
}

void sendGzipHtml(AsyncWebServerRequest* request, const uint8_t* data, size_t len) {
    AsyncWebServerResponse* resp =
        request->beginResponse(200, "text/html; charset=utf-8", data, len);
    resp->addHeader("Content-Encoding", "gzip");
    resp->addHeader("Cache-Control", "no-cache");
    request->send(resp);
}

void handleJsonBodyChunk(AsyncWebServerRequest* request,
                         uint8_t* data,
                         size_t len,
                         size_t index,
                         size_t total) {
    if (index == 0 && request->_tempObject == nullptr) {
        auto* buf = static_cast<JsonBodyBuf*>(std::calloc(1, sizeof(JsonBodyBuf)));
        request->_tempObject = buf;
    }
    auto* buf = static_cast<JsonBodyBuf*>(request->_tempObject);
    if (buf == nullptr) {
        return;
    }
    if (total > kMaxJsonBodyBytes || index + len > kMaxJsonBodyBytes) {
        buf->tooLarge = true;
        return;
    }
    if (len > 0 && data != nullptr) {
        std::memcpy(buf->data + index, data, len);
        if (index + len > buf->len) {
            buf->len = index + len;
        }
        buf->data[buf->len] = '\0';
    }
}

bool parseJsonBody(AsyncWebServerRequest* request, JsonDocument& doc) {
    auto* buf = static_cast<JsonBodyBuf*>(request->_tempObject);
    request->_tempObject = nullptr;
    if (buf == nullptr) {
        sendJsonError(request, 400, "Empty request body");
        return false;
    }
    const bool tooLarge = buf->tooLarge;
    const size_t len = buf->len;
    const DeserializationError err =
        tooLarge ? DeserializationError::NoMemory : deserializeJson(doc, buf->data, len);
    std::free(buf);

    if (tooLarge) {
        sendJsonError(request, 413, "Request body exceeds 512-byte limit");
        return false;
    }
    if (err || !doc.is<JsonObject>()) {
        sendJsonError(request, 400, "Invalid JSON payload");
        return false;
    }
    return true;
}

void freeJsonBody(AsyncWebServerRequest* request) {
    if (request->_tempObject != nullptr) {
        std::free(request->_tempObject);
        request->_tempObject = nullptr;
    }
}

void sendScanResultsJson(AsyncWebServerRequest* request, WifiManager& wifi) {
    bool scanning = false;
    const auto networks = wifi.getScanResults(scanning);

    JsonDocument doc;
    doc["scanning"] = scanning;
    JsonArray arr = doc["networks"].to<JsonArray>();
    for (const auto& net : networks) {
        JsonObject obj = arr.add<JsonObject>();
        obj["ssid"] = net.ssid;
        obj["rssi"] = net.rssi;
        obj["secure"] = net.secure;
    }

    String out;
    serializeJson(doc, out);
    request->send(200, "application/json", out);
}

uint8_t cmdToBit(WebServerApp::PendingCmd cmd) {
    switch (cmd) {
        case WebServerApp::PendingCmd::BleAdvertise:
            return kBitBleAdvertise;
        case WebServerApp::PendingCmd::BleForget:
            return kBitBleForget;
        case WebServerApp::PendingCmd::Reboot:
            return kBitReboot;
        case WebServerApp::PendingCmd::FactoryReset:
            return kBitFactoryReset;
        case WebServerApp::PendingCmd::None:
        default:
            return 0;
    }
}

}  // namespace

WebServerApp::WebServerApp(ConfigStore& config,
                           WifiManager& wifi,
                           BleHidService& ble,
                           HardwareUI& hw)
    : config_(config), wifi_(wifi), ble_(ble), hw_(hw) {}

void WebServerApp::begin() {
    lastWsCleanupMs_ = millis();

    registerStaticAndCaptiveRoutes();
    registerApiRoutes();
    registerOtaRoute();
    registerWebSocket();

    server_.begin();
}

bool WebServerApp::isApMode() const {
    return wifi_.getStatus().mode == hidcore::WifiMode::ApActive;
}

void WebServerApp::queuePendingCmd(PendingCmd cmd) {
    const uint8_t bit = cmdToBit(cmd);
    if (bit != 0) {
        pendingCmdMask_.fetch_or(bit, std::memory_order_acq_rel);
    }
}

bool WebServerApp::isMutationBlocked() const {
    const uint8_t mask = pendingCmdMask_.load(std::memory_order_acquire);
    return otaInProgress_.load(std::memory_order_acquire) ||
           ((mask & (kBitReboot | kBitFactoryReset)) != 0);
}

WebServerApp::PendingCmd WebServerApp::consumePendingCmd() {
    uint8_t cur = pendingCmdMask_.load(std::memory_order_acquire);
    while (cur != 0) {
        PendingCmd chosen = PendingCmd::None;
        uint8_t bit = 0;
        if (cur & kBitFactoryReset) {
            chosen = PendingCmd::FactoryReset;
            bit = kBitFactoryReset;
        } else if (cur & kBitReboot) {
            chosen = PendingCmd::Reboot;
            bit = kBitReboot;
        } else if (cur & kBitBleForget) {
            chosen = PendingCmd::BleForget;
            bit = kBitBleForget;
        } else if (cur & kBitBleAdvertise) {
            chosen = PendingCmd::BleAdvertise;
            bit = kBitBleAdvertise;
        } else {
            return PendingCmd::None;
        }
        const uint8_t next = static_cast<uint8_t>(cur & ~bit);
        if (pendingCmdMask_.compare_exchange_weak(
                cur, next, std::memory_order_acq_rel, std::memory_order_acquire)) {
            return chosen;
        }
    }
    return PendingCmd::None;
}

bool WebServerApp::isOtaInProgress() const {
    return otaInProgress_.load(std::memory_order_acquire);
}

void WebServerApp::registerStaticAndCaptiveRoutes() {
    server_.on("/", HTTP_GET, [this](AsyncWebServerRequest* request) {
        if (isApMode() &&
            hidcore::shouldCaptiveRedirect(request->host().c_str(), request->url().c_str())) {
            request->redirect(kCaptiveRedirectUrl);
            return;
        }
        sendGzipHtml(request, INDEX_HTML_GZ, INDEX_HTML_GZ_LEN);
    });

    server_.on("/settings", HTTP_GET, [this](AsyncWebServerRequest* request) {
        if (isApMode() &&
            hidcore::shouldCaptiveRedirect(request->host().c_str(), request->url().c_str())) {
            request->redirect(kCaptiveRedirectUrl);
            return;
        }
        sendGzipHtml(request, SETTINGS_HTML_GZ, SETTINGS_HTML_GZ_LEN);
    });

    server_.on("/favicon.ico", HTTP_GET, [](AsyncWebServerRequest* request) {
        request->send(204);
    });

    static const char* const kCaptiveRoutes[] = {
        "/generate_204",
        "/hotspot-detect.html",
        "/ncsi.txt",
        "/connecttest.txt",
        "/canonical.html",
        "/success.txt",
        "/fwlink",
    };

    for (const char* route : kCaptiveRoutes) {
        server_.on(route, HTTP_GET, [this](AsyncWebServerRequest* request) {
            if (isApMode()) {
                request->redirect(kCaptiveRedirectUrl);
            } else {
                request->send(204);
            }
        });
    }

    server_.onNotFound([this](AsyncWebServerRequest* request) {
        const std::string host = request->host().c_str();
        const std::string path = request->url().c_str();
        if (isApMode() && hidcore::shouldCaptiveRedirect(host, path)) {
            request->redirect(kCaptiveRedirectUrl);
            return;
        }
        if (path == "/api" || path.rfind("/api/", 0) == 0) {
            request->send(404, "application/json", "{\"error\":\"not found\"}");
            return;
        }
        request->send(404, "text/plain", "Not Found");
    });
}

void WebServerApp::registerApiRoutes() {
    server_.on("/api/status", HTTP_GET, [this](AsyncWebServerRequest* request) {
        const WifiStatus w = wifi_.getStatus();
        const BleStatus b = ble_.getStatus();

        JsonDocument doc;
        doc["wifiMode"] = wifiModeToString(w.mode);
        doc["ssid"] = w.ssid;
        doc["ip"] = w.ip;
        doc["rssi"] = w.rssi;
        doc["mdns"] = w.mdns;
        doc["bleState"] = b.connected ? "connected" : "advertising";
        doc["bleName"] = b.deviceName;
        doc["bonded"] = b.bonded;
        doc["bondedAddr"] = b.bondedAddr;
        doc["fwVersion"] = FW_VERSION;
        doc["freeHeap"] = ESP.getFreeHeap();
        doc["uptimeSec"] = static_cast<uint64_t>(esp_timer_get_time() / 1000000ULL);

        String out;
        serializeJson(doc, out);
        request->send(200, "application/json", out);
    });

    server_.on("/api/wifi/scan", HTTP_GET, [this](AsyncWebServerRequest* request) {
        sendScanResultsJson(request, wifi_);
    });

    server_.on("/api/wifi/scan", HTTP_POST, [this](AsyncWebServerRequest* request) {
        bool live = false;
        if (request->hasParam("live")) {
            live = (request->getParam("live")->value() == "1");
        }
        wifi_.requestScan(live);
        sendScanResultsJson(request, wifi_);
    });

    server_.on(
        "/api/wifi/save",
        HTTP_POST,
        [this](AsyncWebServerRequest* request) {
            if (isMutationBlocked()) {
                freeJsonBody(request);
                sendJsonError(request, 409, "OTA or reboot in progress");
                return;
            }
            JsonDocument doc;
            if (!parseJsonBody(request, doc)) {
                return;
            }
            if (!doc["ssid"].is<const char*>()) {
                sendJsonError(request, 400, "Missing ssid");
                return;
            }
            const std::string ssid = doc["ssid"].as<const char*>();
            std::string password;
            if (!doc["password"].isNull()) {
                if (!doc["password"].is<const char*>()) {
                    sendJsonError(request, 400, "Invalid password field");
                    return;
                }
                password = doc["password"].as<const char*>();
            }

            if (!hidcore::isValidSsid(ssid)) {
                sendJsonError(request, 400, "Invalid SSID (must be 1-32 bytes, no control chars)");
                return;
            }
            if (!hidcore::isValidPassword(password)) {
                sendJsonError(request, 400, "Invalid password (must be empty or 8-63 bytes)");
                return;
            }
            if (!config_.saveWifi(ssid, password)) {
                sendJsonError(request, 500, "Failed to save Wi-Fi credentials");
                return;
            }

            queuePendingCmd(PendingCmd::Reboot);
            sendJsonOk(request);
        },
        nullptr,
        handleJsonBodyChunk);

    server_.on("/api/wifi/forget", HTTP_POST, [this](AsyncWebServerRequest* request) {
        if (isMutationBlocked()) {
            sendJsonError(request, 409, "OTA or reboot in progress");
            return;
        }
        if (!config_.clearWifi()) {
            sendJsonError(request, 500, "Failed to clear Wi-Fi credentials");
            return;
        }
        queuePendingCmd(PendingCmd::Reboot);
        sendJsonOk(request);
    });

    server_.on(
        "/api/ble/name",
        HTTP_POST,
        [this](AsyncWebServerRequest* request) {
            if (isMutationBlocked()) {
                freeJsonBody(request);
                sendJsonError(request, 409, "OTA or reboot in progress");
                return;
            }
            JsonDocument doc;
            if (!parseJsonBody(request, doc)) {
                return;
            }
            if (!doc["name"].is<const char*>()) {
                sendJsonError(request, 400, "Missing name");
                return;
            }
            const std::string name = doc["name"].as<const char*>();
            if (!hidcore::isValidBleName(name)) {
                sendJsonError(request, 400, "Invalid BLE name (1-24 printable ASCII chars)");
                return;
            }
            if (!config_.saveBleName(name)) {
                sendJsonError(request, 500, "Failed to save BLE name");
                return;
            }

            queuePendingCmd(PendingCmd::Reboot);
            sendJsonOk(request);
        },
        nullptr,
        handleJsonBodyChunk);

    server_.on("/api/ble/advertise", HTTP_POST, [this](AsyncWebServerRequest* request) {
        if (isMutationBlocked()) {
            sendJsonError(request, 409, "OTA or reboot in progress");
            return;
        }
        queuePendingCmd(PendingCmd::BleAdvertise);
        sendJsonOk(request);
    });

    server_.on("/api/ble/forget", HTTP_POST, [this](AsyncWebServerRequest* request) {
        if (isMutationBlocked()) {
            sendJsonError(request, 409, "OTA or reboot in progress");
            return;
        }
        queuePendingCmd(PendingCmd::BleForget);
        sendJsonOk(request);
    });

    server_.on("/api/system/reboot", HTTP_POST, [this](AsyncWebServerRequest* request) {
        if (isMutationBlocked()) {
            sendJsonError(request, 409, "OTA or reboot in progress");
            return;
        }
        queuePendingCmd(PendingCmd::Reboot);
        sendJsonOk(request);
    });

    server_.on("/api/system/factory-reset", HTTP_POST, [this](AsyncWebServerRequest* request) {
        if (isMutationBlocked()) {
            sendJsonError(request, 409, "OTA or reboot in progress");
            return;
        }
        queuePendingCmd(PendingCmd::FactoryReset);
        sendJsonOk(request);
    });
}

void WebServerApp::registerOtaRoute() {
    server_.on(
        "/api/ota",
        HTTP_POST,
        [this](AsyncWebServerRequest* request) {
            auto* st = static_cast<OtaReqState*>(request->_tempObject);
            if (st == nullptr) {
                if (otaInProgress_.load(std::memory_order_acquire)) {
                    sendJsonError(request, 409, "OTA already in progress");
                } else {
                    sendJsonError(request, 413, "Invalid firmware size");
                }
                return;
            }

            st->finished = true;

            if (st->failed) {
                if (st->updateStarted) {
                    Update.abort();
                    hw_.triggerError(millis());
                    otaResumeBlePending_.store(true, std::memory_order_release);
                }
                if (st->ownsGuard) {
                    otaInProgress_.store(false, std::memory_order_release);
                }
                sendJsonError(request, st->errorCode ? st->errorCode : 400, st->errorMsg);
                return;
            }

            if (!st->updateStarted) {
                if (st->ownsGuard) {
                    otaInProgress_.store(false, std::memory_order_release);
                }
                sendJsonError(request, 400, "OTA update did not initialize");
                return;
            }

            if (!Update.end(true)) {
                const char* errStr = Update.errorString();
                Update.abort();
                otaInProgress_.store(false, std::memory_order_release);
                hw_.triggerError(millis());
                otaResumeBlePending_.store(true, std::memory_order_release);
                sendJsonError(request, 500, (errStr && errStr[0]) ? errStr : "Update.end failed");
                return;
            }

            queuePendingCmd(PendingCmd::Reboot);
            sendJsonOk(request);
        },
        nullptr,
        [this](AsyncWebServerRequest* request,
               uint8_t* data,
               size_t len,
               size_t index,
               size_t total) {
            if (index == 0 && request->_tempObject == nullptr) {
                auto* st = static_cast<OtaReqState*>(std::calloc(1, sizeof(OtaReqState)));
                request->_tempObject = st;
                if (st == nullptr) {
                    return;
                }

                if ((pendingCmdMask_.load(std::memory_order_acquire) &
                     (kBitReboot | kBitFactoryReset)) != 0) {
                    st->failed = true;
                    st->errorCode = 409;
                    std::snprintf(st->errorMsg, sizeof(st->errorMsg), "Reboot in progress");
                    return;
                }

                bool expected = false;
                if (!otaInProgress_.compare_exchange_strong(
                        expected, true, std::memory_order_acq_rel)) {
                    st->failed = true;
                    st->errorCode = 409;
                    std::snprintf(st->errorMsg, sizeof(st->errorMsg), "OTA already in progress");
                    return;
                }
                st->ownsGuard = true;

                request->onDisconnect([this, request]() {
                    auto* reqSt = static_cast<OtaReqState*>(request->_tempObject);
                    if (reqSt != nullptr && reqSt->ownsGuard && !reqSt->finished) {
                        reqSt->finished = true;
                        if (reqSt->updateStarted) {
                            Update.abort();
                            hw_.triggerError(millis());
                            otaResumeBlePending_.store(true, std::memory_order_release);
                        }
                        otaInProgress_.store(false, std::memory_order_release);
                    }
                });
            }

            auto* st = static_cast<OtaReqState*>(request->_tempObject);
            if (st == nullptr || st->failed) {
                return;
            }

            if (total == 0 || total > OTA_MAX_SIZE) {
                st->failed = true;
                st->errorCode = 413;
                std::snprintf(st->errorMsg,
                              sizeof(st->errorMsg),
                              "Firmware size must be 1..%u bytes",
                              static_cast<unsigned>(OTA_MAX_SIZE));
                return;
            }

            size_t offsetInChunk = 0;
            if (!st->headerValidated) {
                const size_t need = sizeof(st->hdrBuf) - st->hdrLen;
                const size_t take = std::min(len, need);
                if (take > 0 && data != nullptr) {
                    std::memcpy(st->hdrBuf + st->hdrLen, data, take);
                    st->hdrLen += take;
                }
                offsetInChunk = take;

                if (st->hdrLen < sizeof(st->hdrBuf) && (index + len) < total) {
                    return;
                }

                const hidcore::OtaHeaderResult hdrRes =
                    hidcore::validateOtaHeader(st->hdrBuf, st->hdrLen, total, OTA_MAX_SIZE);
                if (hdrRes != hidcore::OtaHeaderResult::Ok) {
                    st->failed = true;
                    st->errorCode = (hdrRes == hidcore::OtaHeaderResult::TooLarge) ? 413 : 400;
                    std::snprintf(st->errorMsg,
                                  sizeof(st->errorMsg),
                                  "%s",
                                  otaHeaderErrorText(hdrRes));
                    return;
                }

                st->headerValidated = true;

                // Release held HID state, close active WS session, and pause BLE before erasing flash.
                const hidcore::HidEvent rel{
                    hidcore::HidEventType::ReleaseAll, 0, 0, 0, 0, 0, 0, 0};
                ble_.enqueueEvent(rel);

                uint32_t activeWsId = 0;
                {
                    std::lock_guard<std::mutex> lock(wsMutex_);
                    activeWsId = wsSession_.activeClientId();
                    if (activeWsId != 0) {
                        wsSession_.onDisconnect(activeWsId);
                    }
                }
                if (activeWsId != 0) {
                    closeWsClient(activeWsId);
                }

                otaResumeBlePending_.store(false, std::memory_order_release);
                ble_.pauseForOta();

                if (!Update.begin(total, U_FLASH)) {
                    st->failed = true;
                    st->errorCode = 500;
                    std::snprintf(st->errorMsg,
                                  sizeof(st->errorMsg),
                                  "Update.begin failed: %s",
                                  Update.errorString());
                    hw_.triggerError(millis());
                    otaResumeBlePending_.store(true, std::memory_order_release);
                    return;
                }
                st->updateStarted = true;

                if (Update.write(st->hdrBuf, st->hdrLen) != st->hdrLen) {
                    st->failed = true;
                    st->errorCode = 500;
                    std::snprintf(st->errorMsg,
                                  sizeof(st->errorMsg),
                                  "Flash write failed: %s",
                                  Update.errorString());
                    return;
                }
            }

            if (len > offsetInChunk && data != nullptr) {
                const size_t rem = len - offsetInChunk;
                if (Update.write(data + offsetInChunk, rem) != rem) {
                    st->failed = true;
                    st->errorCode = 500;
                    std::snprintf(st->errorMsg,
                                  sizeof(st->errorMsg),
                                  "Flash write failed: %s",
                                  Update.errorString());
                    return;
                }
            }
        });
}

void WebServerApp::registerWebSocket() {
    ws_.onEvent([this](AsyncWebSocket* server,
                       AsyncWebSocketClient* client,
                       AwsEventType type,
                       void* arg,
                       uint8_t* data,
                       size_t len) {
        handleWsEvent(server, client, type, arg, data, len);
    });
    server_.addHandler(&ws_);
}

void WebServerApp::handleWsEvent(AsyncWebSocket* server,
                                 AsyncWebSocketClient* client,
                                 AwsEventType type,
                                 void* arg,
                                 uint8_t* data,
                                 size_t len) {
    (void)server;
    if (client == nullptr) {
        return;
    }

    switch (type) {
        case WS_EVT_CONNECT: {
            hidcore::ConnectResult res;
            {
                std::lock_guard<std::mutex> lock(wsMutex_);
                res = wsSession_.onConnect(client->id(), millis());
            }
            if (res.displaced && res.displacedClientId != 0) {
                ws_.text(res.displacedClientId, "{\"type\":\"taken_over\"}");
                ws_.close(res.displacedClientId);
            }
            const hidcore::HidEvent rel{
                hidcore::HidEventType::ReleaseAll, 0, 0, 0, 0, 0, 0, 0};
            ble_.enqueueEvent(rel);
            statusPushPending_.store(true, std::memory_order_release);
            break;
        }

        case WS_EVT_DATA: {
            const AwsFrameInfo* info = static_cast<const AwsFrameInfo*>(arg);
            bool active = false;
            {
                std::lock_guard<std::mutex> lock(wsMutex_);
                active = wsSession_.onActivity(client->id(), millis());
            }
            if (!active || info == nullptr) {
                return;
            }
            if (!(info->final && info->index == 0 && info->len == len &&
                  info->opcode == WS_BINARY)) {
                return;
            }
            hidcore::HidEvent ev{};
            if (!hidcore::decodeBinaryFrame(data, len, ev)) {
                return;
            }
            if (ev.type == hidcore::HidEventType::Ping) {
                statusPushPending_.store(true, std::memory_order_release);
            } else {
                ble_.enqueueEvent(ev);
            }
            break;
        }

        case WS_EVT_DISCONNECT:
        case WS_EVT_ERROR: {
            bool wasActive = false;
            {
                std::lock_guard<std::mutex> lock(wsMutex_);
                wasActive = wsSession_.onDisconnect(client->id());
            }
            if (wasActive) {
                const hidcore::HidEvent rel{
                    hidcore::HidEventType::ReleaseAll, 0, 0, 0, 0, 0, 0, 0};
                ble_.enqueueEvent(rel);
            }
            break;
        }

        case WS_EVT_PONG:
        default:
            break;
    }
}

void WebServerApp::closeWsClient(uint32_t clientId) {
    ws_.close(clientId);
}

void WebServerApp::sendWsStatusToActiveClient() {
    uint32_t activeId = 0;
    {
        std::lock_guard<std::mutex> lock(wsMutex_);
        activeId = wsSession_.activeClientId();
    }
    if (activeId == 0 || !ws_.availableForWrite(activeId)) {
        return;
    }

    const WifiStatus w = wifi_.getStatus();
    const BleStatus b = ble_.getStatus();

    JsonDocument doc;
    doc["type"] = "status";
    doc["ble"] = b.connected ? "connected" : "advertising";
    doc["wifi"] = wifiModeToString(w.mode);
    doc["ip"] = w.ip;
    doc["mdns"] = w.mdns;
    doc["bleName"] = b.deviceName;

    String out;
    serializeJson(doc, out);
    ws_.text(activeId, out);
}

void WebServerApp::loop(uint32_t nowMs) {
    uint32_t timedOutId = 0;
    {
        std::lock_guard<std::mutex> lock(wsMutex_);
        timedOutId = wsSession_.checkTimeout(millis(), WS_KEEPALIVE_TIMEOUT_MS);
    }
    if (timedOutId != 0) {
        const hidcore::HidEvent rel{
            hidcore::HidEventType::ReleaseAll, 0, 0, 0, 0, 0, 0, 0};
        ble_.enqueueEvent(rel);
        closeWsClient(timedOutId);
    }

    if (static_cast<uint32_t>(nowMs - lastWsCleanupMs_) >= 1000) {
        lastWsCleanupMs_ = nowMs;
        ws_.cleanupClients();
    }

    const bool bleDirty = ble_.consumeStatusDirty();
    const bool wifiDirty = wifi_.consumeStatusDirty();
    const bool pushPending = statusPushPending_.exchange(false, std::memory_order_acq_rel);
    if (bleDirty || wifiDirty || pushPending) {
        sendWsStatusToActiveClient();
    }

    if (!otaInProgress_.load(std::memory_order_acquire) &&
        otaResumeBlePending_.exchange(false, std::memory_order_acq_rel)) {
        ble_.resumeAfterOta();
    }
}
