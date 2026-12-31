# Architecture & Design — `esp32-web-bt-hid`

## 1. High-Level Architecture

The ESP32-S3-Zero acts as a single-purpose bridge between a browser on a PC/Mac (over Wi-Fi HTTP + binary WebSocket) and an Android phone (over Bluetooth Low Energy HID over GATT / HOGP).

```mermaid
flowchart LR
    subgraph Browser["PC / Mac Browser"]
        UI["Minimal Capture UI (/)<br/>Pointer Lock + Touchpad Mode<br/>KeyboardEvent.code -> HID"]
        CFG["Settings & OTA UI (/settings)"]
    end

    subgraph ESP32["Waveshare ESP32-S3-Zero"]
        HTTP["ESPAsyncWebServer (:80)<br/>Embedded Gzipped Assets<br/>REST + Raw-Binary OTA"]
        WS["Binary WebSocket (/ws)<br/>Single Active Session + 4s Watchdog"]
        Q["FreeRTOS HID Event Queue<br/>(Zero-Alloc Fixed Structs)"]
        HID["BleHidService (NimBLE >= 2.2.3)<br/>HOGP Keyboard + Mouse<br/>Whitelist + IRK Single-Host Bond"]
        WIFI["WifiManager + DNS + mDNS<br/>STA (15s) -> AP Fallback"]
        STORE["ConfigStore (NVS)"]
        HW["HardwareUI<br/>WS2812 RGB (GPIO21) + BOOT (GPIO0)"]
    end

    subgraph Phone["Android Phone"]
        BT["Native BLE HID Input<br/>Keyboard + Pointer"]
    end

    UI <-->|"Binary WS Frames (~60Hz)"| WS
    CFG <-->|"HTTP JSON / Raw Binary OTA"| HTTP
    WS --> Q
    Q --> HID
    HID -->|"BLE 5.0 HOGP Notifications"| BT
    HTTP <--> WIFI
    HTTP <--> STORE
    HTTP <--> HID
    WIFI <--> STORE
    HW <--> WIFI
    HW <--> HID
    HW <--> STORE
```

---

## 2. Firmware Stack & Build Configuration

- **Toolchain:** PlatformIO using a **pinned `pioarduino/platform-espressif32`** release URL (Arduino-ESP32 3.3.x / ESP-IDF 5.5.x).
- **Board Target:** `waveshare_esp32_s3_zero` (ESP32-S3FH4R2: 4 MB Flash, 512 KB internal SRAM).
  - `board_upload.flash_size = 4MB`, `board_upload.maximum_size = 4194304`, `board_build.partitions = partitions.csv`.
  - **PSRAM:** Disabled by default (`-UBOARD_HAS_PSRAM`). Internal 512 KB SRAM provides plenty of headroom for NimBLE + Wi-Fi + AsyncWebServer while avoiding SPI-PSRAM cache-disable hazards during OTA flash writes. *(If PSRAM is ever enabled later, ESP32-S3FH4R2 requires **Quad** PSRAM `board_build.arduino.memory_type = qio_qspi`, never Octal `opi`.)*
  - **USB Serial/JTAG:** `ARDUINO_USB_MODE=1`, `ARDUINO_USB_CDC_ON_BOOT=1`. In `setup()`, never wait on `while (!Serial)` and call `Serial.setTxTimeoutMs(0)` so HWCDC writes never stall when powered from a wall charger or power bank.
- **Core Libraries (scoped strictly to `[env:esp32-s3-zero]`):**
  - `h2zero/NimBLE-Arduino@^2.2.3` *(minimum `2.1.3` required; earlier 2.x releases had a bug preventing multiple HID input reports in `NimBLEHIDDevice`)*.
  - `ESP32Async/ESPAsyncWebServer` + `ESP32Async/AsyncTCP` — non-blocking HTTP, WebSocket, and streaming raw-binary OTA server.
  - `bblanchon/ArduinoJson@^7` — safe JSON parsing & escaping on the cold `/api/*` and status paths (handles quotes, backslashes, and UTF-8 in Wi-Fi SSIDs/passwords).
  - Built-in Arduino-ESP32 libraries: `WiFi`, `DNSServer`, `ESPmDNS`, `Preferences`, `Update`, `esp_ota_ops.h`, `esp_task_wdt.h`, and native RMT `rgbLedWriteOrdered()` (no NeoPixel/FastLED dependency).
- **Pure-C++ Core Library (`lib/hid_core/`):**
  - Hardware-independent logic (`hid_state`, binary packet parser, BOOT button timing FSM, config validator, Wi-Fi scan deduplicator, LED priority resolver) lives in `lib/hid_core/` so `[env:native]` (`platform = native`, `test_build_src = no`) runs Unity unit tests cleanly without pulling in ESP32 headers.
- **Embedded Web Assets:**
  - PlatformIO pre-build script (`extra_scripts = pre:scripts/embed_web.py`, scoped strictly under `[env:esp32-s3-zero]`) inlines `web/hid_protocol.js` into `web/index.html`, minifies and gzips `web/index.html` and `web/settings.html` into `include/web_assets.h` as `const uint8_t[] PROGMEM`, and fails fast if source files are missing.

---

## 3. Flash Memory Layout (`partitions.csv`) & OTA Rollback

Targeting the ESP32-S3-Zero's **4 MB (`0x400000`) flash** with 64 KB-aligned dual OTA slots:

| Partition | Type | SubType | Offset | Size | Purpose |
|---|---|---|---|---|---|
| `nvs` | data | nvs | `0x009000` | `0x005000` (20 KB) | Wi-Fi credentials, BLE name, NimBLE bonds |
| `otadata` | data | ota | `0x00E000` | `0x002000` (8 KB) | Active OTA slot & rollback state |
| `app0` | app | ota_0 | `0x010000` | `0x1F0000` (1,984 KB) | Firmware slot A |
| `app1` | app | ota_1 | `0x200000` | `0x1F0000` (1,984 KB) | Firmware slot B |
| `reserved` | data | spiffs | `0x3F0000` | `0x010000` (64 KB) | Unused reserved tail (stock Arduino-ESP32 does not enable flash coredumps) |

- **Flash Budget (NFR-3):** Firmware must stay **≤ 1,572,864 bytes (1.5 MB)**, leaving ≥ 410 KB headroom per OTA slot.
- **Merged Factory Image (`scripts/merge_bin.py`):** For ESP32-S3 (bootloader at `0x0000`, unlike classic ESP32 at `0x1000`), `esptool` merges:
  - `0x0000` → `bootloader.bin`
  - `0x8000` → `partitions.bin`
  - `0xE000` → `boot_app0.bin` (required to initialize `otadata` on first flash)
  - `0x10000` → `firmware.bin`
  with `--chip esp32s3 --flash_mode dio --flash_freq 80m --flash_size 4MB`.
- **Verified OTA Rollback (Critical Arduino-ESP32 3.x Detail):**
  - Arduino-ESP32's `initArduino()` automatically marks every booted OTA image valid *before* `setup()` runs unless the weak C function `verifyRollbackLater()` returns `true`.
  - `src/main.cpp` **must** define:
    ```cpp
    extern "C" bool verifyRollbackLater() { return true; }
    ```
  - At boot, log `esp_ota_get_state_partition()` (confirming `ESP_OTA_IMG_PENDING_VERIFY` after an OTA). Keep TWDT enabled during startup and defer `esp_ota_mark_app_valid_cancel_rollback()` to a **10-second stability timer in `loop()`** once Wi-Fi, `WebServerApp`, and `BleHidService` have initialized cleanly without crashing.

---

## 4. Module Design

### 4.1 `ConfigStore` (`src/config_store.h/.cpp`)
Decoupled NVS wrapper (`Preferences`, namespace `"cfg"` — no dependency on `NimBLEDevice`):
- Keys:
  - `ssid` (string, 0–32 bytes)
  - `pass` (string, 0–64 bytes; empty string valid for open Wi-Fi networks)
  - `ble_name` (string, 1–24 printable ASCII chars, default `"ESP32-HID"`)
- `clear()`: erases only namespace `"cfg"`. Full factory reset is orchestrated in `main.cpp` (`bleHid.releaseAll()` → `bleHid.forgetBond()` → `configStore.clear()` → `ESP.restart()`).

### 4.2 `WifiManager` (`src/wifi_manager.h/.cpp`)
Deterministic, non-blocking state machine:

```mermaid
stateDiagram-v2
    [*] --> PreScan: Boot
    PreScan --> StaConnecting: Saved SSID exists
    PreScan --> ApActive: No saved SSID
    StaConnecting --> StaConnected: Got IP (<= 15s)
    StaConnecting --> ApActive: Timeout (> 15s)
    StaConnected --> StaReconnecting: Link lost
    StaReconnecting --> StaConnected: Auto-reconnect succeeds
    ApActive --> [*]
```

- **Pre-scan before AP launch:** When booting without STA credentials (or after STA timeout), perform a 2.4 GHz scan in `WIFI_STA` *before* launching `WIFI_AP`, caching up to 20 deduplicated SSIDs sorted by RSSI in a mutex-protected vector.
- **Non-Blocking Live Scans:** `requestScan()` triggers `WiFi.scanNetworks(true)` (async) from `loop()`, never synchronously inside an `ESPAsyncWebServer` callback. In AP mode (`?live=1`), `WifiManager` transitions `WIFI_AP` → `WIFI_AP_STA` for the scan duration and restores `WIFI_AP` when complete, while `GET`/`POST /api/wifi/scan` returns `{ scanning, networks }` immediately.
- **SoftAP Parameters:**
  - SSID: `ESP32-HID-XXXX` (last 4 uppercase hex digits of chip MAC), open network, IP `192.168.4.1/24`.
  - `DNSServer` on UDP port 53 responds to all A-record queries with `192.168.4.1`.
- **STA Mode & Coexistence:**
  - Hostname & mDNS: `esp32-hid` (`http://esp32-hid.local`), `WiFi.setAutoReconnect(true)`.
  - Call `esp_wifi_set_ps(WIFI_PS_MIN_MODEM)` **only in STA mode** (Modem-sleep does not apply to `WIFI_AP`; SoftAP+BLE relies on ESP-IDF's compile-time `CONFIG_SW_COEXIST_ENABLE` TDM scheduler and conservative BLE connection intervals).

### 4.3 `BleHidService` (`src/ble_hid.h/.cpp`)
Built directly on `NimBLE-Arduino >= 2.2.3` (`NimBLEDevice`, `NimBLEServer`, `NimBLEHIDDevice`).

#### Composite HID Report Map (Report Protocol)
- **Report ID `0x01` — Standard 8-byte 6KRO Keyboard + 1-byte LED Output:**
  - Input (8 bytes): `[modifierMask, 0x00, k0, k1, k2, k3, k4, k5]`
  - Output (1 byte): Host LED state (accepted silently)
- **Report ID `0x02` — 4-byte Relative Mouse:**
  - Input (4 bytes): `[buttonMask (bits 0..2), int8 dx, int8 dy, int8 wheel]`
- **Explicit HOGP Setup:**
  - `hid->setManufacturer("esp32-web-bt-hid")`
  - `hid->setPnp(0x02, 0x303A, 0x8001, 0x0100)`
  - `hid->setHidInfo(0x00, 0x01)`
  - `hid->setReportMap((uint8_t*)REPORT_MAP, sizeof(REPORT_MAP))`
  - `inputKbd = hid->getInputReport(1)` / `outputKbd = hid->getOutputReport(1)` / `inputMouse = hid->getInputReport(2)`
  - Ensure HID Report & Report Map characteristics enforce encryption (`READ_ENC` / `WRITE_ENC`) so Android initiates SMP encryption cleanly during HOGP discovery.
  - `hid->setBatteryLevel(100)`, `hid->startServices()`.

#### Android Pairing, IRK Resolution & Single-Host Whitelist Lock
- **Advertising:**
  - Explicit `NimBLEAdvertisementData`: Flags, 16-bit HID UUID (`0x1812`), Appearance `0x03C1` (Keyboard).
  - Place device name in primary ADV if `≤ 18` bytes (no TX power added to primary ADV so 31-byte limit is never exceeded); otherwise put device name in Scan Response (`enableScanResponse(true)`).
  - `pServer->advertiseOnDisconnect(true)`.
- **Security (Just Works + LE Secure Connections + IRK):**
  - `NimBLEDevice::setSecurityAuth(true, false, true)` (bonding=true, MITM=false, SC=true).
  - `NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT)`.
  - `NimBLEDevice::setSecurityInitKey(BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID)`.
  - `NimBLEDevice::setSecurityRespKey(BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID)` — distributes IRK so Android's rotated Resolvable Private Addresses (RPAs) resolve in hardware.
- **Single-Host Exclusivity (Defense-in-Depth):**
  1. **Link-Layer Whitelist:** On boot (if `NimBLEDevice::getNumBonds() > 0`) and on first successful pairing inside **`onIdentity(NimBLEConnInfo& connInfo)`** *(not `onConnect`, where Android's RPA is unresolved and `isBonded()` is still false)*, cache `primaryBondedAddr = connInfo.getIdAddress()`, add it via `NimBLEDevice::whiteListAdd(primaryBondedAddr)`, and set advertising filter policy to `BLE_HCI_ADV_FILT_CONN` (hardware controller rejects unbonded strangers before they can squat or pair).
  2. **Application-Level Guard:** Keep `CONFIG_BT_NIMBLE_MAX_BONDS >= 2` (default 3) so a transient pairing attempt cannot evict slot 0. In `onIdentity` / `onAuthenticationComplete`, if `hasPrimaryBond && connInfo.getIdAddress() != primaryBondedAddr`, call `NimBLEDevice::deleteBond(connInfo.getIdAddress())` and disconnect immediately.
  3. **Unauthenticated Squatting Watchdog:** Track `connectTimestampMs`; if a peer connects and remains `!encrypted` for `> 10 s`, disconnect it from `loop()` and resume advertising.
  4. **Forget Bond:** `forgetBond()` disconnects any peer, clears whitelist, calls `NimBLEDevice::deleteAllBonds()`, clears `primaryBondedAddr`, switches filter policy back to `BLE_HCI_ADV_FILT_NONE`, and restarts advertising.
- **Balanced BLE Connection Interval:**
  - Request `minInterval = 9` (**11.25 ms**), `maxInterval = 12` (**15 ms**), `latency = 0`, `timeout = 400` (**4 s**) inside `onAuthenticationComplete` (not `onConnect`, where Android ignores/overrides params during discovery). 66–88 Hz matches our 60 Hz mouse cadence while leaving generous 2.4 GHz radio airtime for Wi-Fi (including SoftAP mode).
  - Suppress HID `notify()` until `connected && encrypted && subscribed` (`getSubscribedCount() > 0`).

#### Non-Blocking Event Queue & `HidState` (`lib/hid_core/`)
- `AsyncWebSocket` callbacks enqueue fixed-size 8-byte `HidEvent` structs onto a FreeRTOS queue (`xQueueCreate(64, sizeof(HidEvent))`) with zero heap allocation.
- `bleHid.processQueue()` runs in `loop()`:
  - Uses `xQueuePeek` to coalesce only **contiguous** `MOUSE_MOVE` events without reordering subsequent `KEY_DOWN`/`KEY_UP`/`MOUSE_BTN` events.
  - If accumulated `|dx| > 127` or `|dy| > 127` (fast flick), emits a clamped `±127` report and carries the remainder to the next iteration (max 2 reports per tick) instead of silently dropping distance.
  - Strictly ignores `keycode == 0x00 || keycode >= 0xE0` from entering the 6KRO key array (modifiers live exclusively in byte 0). Drops 7th simultaneous non-modifier key cleanly rather than sending `0x01` RollOverError.
  - NimBLE callbacks only mutate atomics / mutex-guarded status + set `statusDirty = true`; they **never** call `AsyncWebSocket` or NVS directly.

### 4.4 `WebServerApp` (`src/web_server.h/.cpp`)
Runs `ESPAsyncWebServer` on port `80`. All heavy/flash/BLE actions triggered by REST routes set atomic command flags processed on the main Arduino `loop()` task (never blocking `AsyncTCP`).

#### HTTP Routes
| Method & Path | Behavior |
|---|---|
| `GET /` | Serves gzipped `index.html` (`Cache-Control: no-cache`) |
| `GET /settings` | Serves gzipped `settings.html` |
| `GET /favicon.ico` | Returns `204 No Content` |
| `GET /api/status` | JSON: `{ wifiMode, ssid, ip, rssi, mdns, bleState, bleName, bonded, bondedAddr, fwVersion, freeHeap, uptimeSec }` |
| `POST /api/wifi/scan` | Starts async scan if requested (`?live=1` or STA) and returns `{ scanning, networks: [{ ssid, rssi, secure }] }` immediately |
| `POST /api/wifi/save` | Body JSON `{ ssid, password }` (body cap 512 B, parsed via `ArduinoJson`); validates, saves to NVS, returns `200`, schedules reboot in 500 ms |
| `POST /api/wifi/forget` | Clears saved Wi-Fi from NVS, returns `200`, schedules reboot in 500 ms |
| `POST /api/ble/name` | Body JSON `{ name }` (1–24 printable ASCII chars); saves to NVS, returns `200`, schedules reboot in 500 ms |
| `POST /api/ble/advertise` | Enqueues BLE re-advertise command for `loop()`, returns `200` |
| `POST /api/ble/forget` | Enqueues BLE forget-bond command for `loop()`, returns `200` |
| `POST /api/ota` | Raw binary upload (`Content-Type: application/octet-stream`, `onBody` handler); see OTA contract below |
| `POST /api/system/reboot` | Enqueues HID release + 500 ms deferred reboot, returns `200` |
| `POST /api/system/factory-reset` | Enqueues full factory reset for `loop()`, returns `200` |
| Captive portal probes & unknown AP host | `302` to `http://192.168.4.1/` (unknown `/api/*` returns JSON `404`) |

#### Streaming Raw-Binary OTA Contract (`POST /api/ota`)
1. Client sends raw `firmware.bin` via `XMLHttpRequest` (`Content-Type: application/octet-stream`, `xhr.send(file)`) so `total` in `onBody` equals the exact firmware byte length.
2. **Concurrency guard:** Atomic `otaInProgress` flag rejects concurrent requests with `409 Conflict`.
3. **Header & size validation on chunk 0:**
   - Reject `total == 0` or `total > 0x1F0000` with `413 Payload Too Large`.
   - Buffer/inspect first 36 bytes: require `data[0] == 0xE9` (ESP image magic), little-endian `chip_id == 0x0009` at offset `12` (ESP32-S3), and `esp_app_desc_t.magic_word == 0xABCD5432` at offset `0x20`. This rejects accidentally uploaded merged `factory.bin` files (which begin with `bootloader.bin`) and wrong-chip binaries before erasing flash!
4. **Radio pause during flash writes:** Before `Update.begin(total, U_FLASH)`, call `hidService.releaseAll()`, close active WS clients, switch LED to `OTA_IN_PROGRESS`, and **pause BLE advertising / disconnect active BLE peer** so 4 KB SPI flash erases do not trigger BLE WDT stalls.
5. **Abort safety:** Register `request->onDisconnect` to call `Update.abort()`, clear `otaInProgress`, set brief `ERROR` LED, and resume BLE advertising if the upload drops before `Update.end(true)`.
6. **Clean completion:** Return `200 OK` JSON first, then trigger deferred reboot 500 ms later from `loop()`.

#### Binary WebSocket Protocol (`/ws`)
**Client → ESP32 (Binary frames, strictly validated `info->final && info->index == 0 && info->len == len && info->opcode == WS_BINARY` and `client->id() == activeClientId`):**
| OpCode | Payload | Total Bytes | Description |
|---|---|---|---|
| `0x01` | `<keycode:u8> <modifiers:u8>` | 3 | Key down (HID Usage ID `0x04..0xDF` or `0x00` for modifier-only + 8-bit modifier mask) |
| `0x02` | `<keycode:u8> <modifiers:u8>` | 3 | Key up (HID Usage ID + current 8-bit modifier mask) |
| `0x03` | `<dx:i8> <dy:i8> <wheel:i8>` | 4 | Relative mouse movement & normalized vertical scroll |
| `0x04` | `<buttons:u8>` | 2 | Mouse button bitmask (`1=L, 2=R, 4=M`) |
| `0x05` | *(none)* | 1 | Release all held keys and mouse buttons |
| `0x06` | *(none)* | 1 | Keepalive ping (handled in `WebServerApp`, resets dead-client watchdog, replies with status/pong) |

**Session Lifecycle & Watchdog:**
- **Takeover safety:** On new WS connect, send `{"type":"taken_over"}` to old `activeClientId`, update `activeClientId = newClient->id()` *before* closing old client, and enqueue `RELEASE_ALL`. Guard `WS_EVT_DISCONNECT` with `if (client->id() == activeClientId)` so the closing old client cannot clear the new session.
- **Dead-client watchdog:** Client sends `0x06` every `1.5 s`. If no frame arrives from `activeClientId` for `4 s`, `webServer.loop()` enqueues `RELEASE_ALL` and closes the half-open socket (preventing stuck keys on laptop sleep or Wi-Fi drop).
- **Periodic cleanup & status broadcast:** `webServer.loop()` calls `ws.cleanupClients()` and broadcasts `{"type":"status","ble":"...","wifi":"...","ip":"...","mdns":"...","bleName":"..."}` whenever `statusDirty` is set (checking `client->canSend()`).

### 4.5 `HardwareUI` (`src/hardware_ui.h/.cpp`)
- **WS2812 RGB LED (GPIO21):**
  - Calls `rgbLedWriteOrdered(PIN_RGB_LED, LED_COLOR_ORDER, r, g, b)` with `#define LED_COLOR_ORDER LED_COLOR_ORDER_RGB` (Waveshare ESP32-S3-Zero uses RGB order, not GRB) and channel ceiling `40` (~15% brightness).
  - Priority resolver (tested in `lib/hid_core/`): `FACTORY_RESET_HOLD` > `OTA_IN_PROGRESS` > `ERROR` > `STA_CONNECTING/RECONNECTING` > `BLE_CONNECTED` > `STA_ADVERTISING` > `AP_ADVERTISING`.
- **BOOT Button (GPIO0):**
  - Pure-C++ debounced FSM (`40 ms` debounce, ignores button if held at boot until first release):
    - Release `50 ms – 2000 ms` → `RE_ADVERTISE` (disconnects/re-advertises for paired phone).
    - Hold `2000 ms – 5000 ms` → LED enters `FACTORY_RESET_HOLD` (fast red warning blink); releasing before `5000 ms` cancels cleanly with no action.
    - Hold `≥ 5000 ms` → triggers `FACTORY_RESET`.

---

## 5. Web Frontend Design (`web/`)

Zero external CDN dependencies (fully offline in AP mode). Combined gzipped assets **≤ 12 KB**. Core protocol encoding and keymap live in `web/hid_protocol.js` (unit-tested via `node --test` and inlined into `web/index.html` by `scripts/embed_web.py`).

### 5.1 Control Page (`web/index.html`)
- **Top Status Bar (single compact row):**
  - Left: BLE status pill (Green `Connected` / Blue `Advertising`), WS status dot, Wi-Fi IP / `esp32-hid.local` label.
  - Right: Capture mode toggle (`Lock Mouse` / `Touchpad`), `Mac Cmd→Ctrl` toggle (auto-enabled on macOS, saved in `localStorage`), `Mouse Speed` slider (`0.2x – 3.0x`, saved in `localStorage`), `Settings` link (`/settings`).
  - Calling `.blur()` on toolbar `<input>`/`<button>` controls after interaction ensures `Space` and `Arrow` keys are never stolen by toolbar widgets.
- **Main Capture Surface:**
  - **Pointer Lock Mode (Primary):**
    - Clicking the surface calls `requestPointerLock()` defensively (`const p = el.requestPointerLock?.(); if (p && p.catch) p.catch(...)` for Safari compatibility and Chrome 130+ post-Esc cooldown handling); `pointerlockchange` / `pointerlockerror` events act as single source of truth.
    - If Pointer Lock is unavailable (e.g., macOS Captive Network Assistant), auto-switches to Touchpad mode with a concise hint to open `http://192.168.4.1` in a full browser.
    - Captures `mousemove` (`movementX`/`movementY`), `mousedown`/`mouseup` (buttons 0, 1, 2; `contextmenu` prevented; button 3 sends HID `Escape`), and `wheel`.
  - **Touchpad Mode (Fallback / Non-Locking):**
    - Explicit mode toggle avoids any click-to-lock vs tap-to-click conflict.
    - Pointer drag sends relative motion; short tap (< 4 px travel) sends Left click; right-click sends Right click; wheel/two-finger scroll sends vertical scroll.
  - **Mouse Coalescing, Backpressure & Wheel Normalization:**
    - Accumulates fractional scaled `dx`/`dy` in floats; flushes integer `-127..127` chunks on `requestAnimationFrame` (~60 Hz), skipping transmission (and keeping accumulated deltas) if `ws.bufferedAmount > 512`.
    - Normalizes `WheelEvent.deltaY` by `deltaMode` (`0`: `1×`, `1`: `33×`, `2`: `400×`), inverts sign (`-normDelta`, since HID wheel positive = up), divides by detent step (`40` px), accumulates fractional remainder, and clamps to `-10..10` per frame.
  - **Keyboard Capture & OS Quirks:**
    - Complete `CODE_TO_HID` table (`KeyboardEvent.code` → USB HID Usage ID), ignoring `e.repeat`, `e.isComposing`, and `e.keyCode === 229`.
    - **macOS `Cmd` Keyup-Swallowing Fix:** Tracks `metaChordKeys` Set for non-modifier keys pressed while `e.metaKey` is true; on `MetaLeft`/`MetaRight` `keyup` (or before the next chorded key), synthesizes `0x02` key-up frames for every key in `metaChordKeys` so `Cmd+C`/`Cmd+V` never stick on Android.
    - **macOS `CapsLock` Fix:** Emits a short `0x01` + `0x02` tap on `CapsLock` toggle on macOS.
    - **Android Back / Escape Chord:** `Ctrl+[` (`Ctrl+BracketLeft`) and `Alt+Backspace` (plus Mouse Back button 3) send HID `Escape` (`0x29`, modifiers stripped) without exiting Pointer Lock or triggering Chrome/Edge's `Shift+Esc` Task Manager. Plain `Esc` exits Pointer Lock, or sends HID `Escape` when unlocked.
    - *(Note: Browser-reserved OS shortcuts such as `Cmd/Ctrl+W`, `Cmd/Ctrl+T`, `Cmd+Q`, and `Alt+Tab` cannot be intercepted over plain HTTP.)*
  - **Safety Releases & Keepalive:**
    - Sends `0x05` (`RELEASE_ALL`) on `window.blur`, `document.visibilitychange`, and `pointerlockchange` exit.
    - Sends `0x06` keepalive every `1.5 s`; auto-reconnects WS with exponential backoff (`500 ms → 3 s`) unless displaced by `taken_over`.

### 5.2 Settings Page (`web/settings.html`)
Clean 4-card dark UI matching `/`:
1. **Wi-Fi Card:** Current mode/SSID/IP/RSSI, async "Scan Networks" button (with brief note if live-scanning in AP mode), SSID dropdown + manual SSID input + optional password (supports open & hidden networks), "Save & Reboot" and "Forget Wi-Fi" buttons, inline validation/error banner.
2. **Bluetooth Card:** BLE status, bonded identity address, editable BLE name (`1–24` ASCII chars), "Re-advertise" (reconnect paired phone) and "Forget BLE Bond" (pair a different phone) buttons.
3. **Firmware Update (OTA) Card:** File picker for `firmware.bin` (with note *not* to upload `factory.bin`), raw binary `XMLHttpRequest` upload to `POST /api/ota` with progress bar, error display, and automatic reconnect polling after reboot.
4. **System Card:** Firmware version, free heap, uptime, "Reboot" and "Factory Reset" (with confirmation prompt) buttons.

---

## 6. Repository Structure

```text
esp32-web-bt-hid/
├── .github/
│   └── workflows/
│       └── build.yml               # Native + JS tests, PIO build, size gate, merge_bin, Releases & Pages
├── docs/
│   ├── requirements.md             # Requirements specification
│   ├── design.md                   # Architecture & design document (this file)
│   ├── implementation-plan.md      # Milestone-by-milestone build & test plan
│   └── flasher/
│       └── index.html              # ESP Web Tools USB flasher page (published to GitHub Pages)
├── include/
│   └── web_assets.h                # Generated at build time (gitignored)
├── lib/
│   └── hid_core/                   # Pure-C++ hardware-independent logic (tested by pio test -e native)
│       ├── hid_state.h/.cpp        # Binary protocol parser, 6KRO report FSM, mouse coalescing
│       ├── button_fsm.h/.cpp       # Debounced BOOT button press/hold/cancel state machine
│       ├── led_priority.h/.cpp     # LED status priority resolver
│       └── validation.h/.cpp       # SSID/BLE name validation & Wi-Fi scan dedup/sort
├── scripts/
│   ├── embed_web.py                # PIO pre-build: inline hid_protocol.js, minify + gzip -> web_assets.h
│   ├── merge_bin.py                # Generates & verifies 0x0 merged ESP32-S3 factory binary
│   └── mock_ws_server.mjs          # Local mock HTTP/WS server for desktop browser testing
├── src/
│   ├── main.cpp                    # verifyRollbackLater(), boot, loop(), deferred reboot & factory reset
│   ├── config.h                    # Pins, LED_COLOR_ORDER_RGB, timeouts, #ifndef FW_VERSION
│   ├── config_store.h/.cpp         # Decoupled NVS persistence
│   ├── wifi_manager.h/.cpp         # STA/AP state machine, async scan, DNS captive portal, mDNS
│   ├── ble_hid.h/.cpp              # NimBLE >=2.2.3 HOGP combo, whitelist + IRK lock, FreeRTOS queue
│   ├── web_server.h/.cpp           # AsyncWebServer routes, binary WS + 4s watchdog, raw-binary OTA
│   └── hardware_ui.h/.cpp          # GPIO21 WS2812 (RGB order) + GPIO0 BOOT button driver
├── test/
│   ├── test_hid_core/              # Native Unity C++ unit tests (protocol, 6KRO, FSM, validation)
│   └── web/
│       └── hid_protocol.test.mjs   # Node.js unit tests for JS keymap, macOS Meta fix, wheel norm
├── web/
│   ├── hid_protocol.js             # Testable ES module: CODE_TO_HID, encoder, wheel & Meta logic
│   ├── index.html                  # Minimal live keyboard + mouse capture UI
│   └── settings.html               # Wi-Fi, BLE, OTA, and system settings UI
├── partitions.csv                  # 4 MB dual-OTA partition table
├── platformio.ini                  # waveshare_esp32_s3_zero (pioarduino) + native test env
└── README.md                       # Quickstart, LED legend, flashing, shortcuts & security note
```

---

## 7. Key Risks & Mitigations

| Risk | Impact | Mitigation |
|---|---|---|
| Arduino-ESP32 auto-validates OTA before `setup()` | OTA rollback silently never works | Define `extern "C" bool verifyRollbackLater() { return true; }`; mark valid after 10 s stability in `loop()` + verify with real crash-rollback test |
| Android RPA MAC rotation & unbonded squatting/eviction | Broken reconnect or stranger DoS | Distribute IRK (`BLE_SM_PAIR_KEY_DIST_ID`), enforce Link-Layer Whitelist (`whiteListAdd` + `BLE_HCI_ADV_FILT_CONN`) from `onIdentity()`, keep `MAX_BONDS >= 2`, add 10 s unauth watchdog |
| `NimBLE-Arduino < 2.1.3` multi-report bug | Composite keyboard+mouse fails | Pin `h2zero/NimBLE-Arduino@^2.2.3` |
| SoftAP + BLE coexistence (`C1` on ESP32-S3) | Jitter or drops in AP-only mode | Balanced `11.25–15 ms` BLE interval set post-auth, binary WS + 60 Hz coalescing, `bufferedAmount` backpressure, early M4 AP+BLE soak test |
| Waveshare S3-Zero RGB LED color order | Red & Green inverted | Target `waveshare_esp32_s3_zero` + explicit `rgbLedWriteOrdered(..., LED_COLOR_ORDER_RGB, ...)` |
| macOS `Cmd` swallows `keyup` events | Permanently stuck keys on Android | Track `metaChordKeys` Set in JS and synthesize `0x02` key-up on `Meta` release |
| `Shift+Esc` opens Chrome/Edge Task Manager | Breaks Android Back under Pointer Lock | Use browser-safe `Ctrl+[` and `Alt+Backspace` (plus Mouse button 3) |
| Wrong binary uploaded to Web OTA (`factory.bin`) | Corrupts OTA slot | Raw-binary `onBody` handler validating `0xE9`, ESP32-S3 `chip_id=0x0009`, and `esp_app_desc_t` magic `0xABCD5432` at offset `0x20`; pause BLE during flash writes; `Update.abort()` on disconnect |
| Synchronous Wi-Fi scan or HWCDC TX stall | AsyncTCP WDT crash or wall-charger stall | Async `WiFi.scanNetworks(true)` polled in `loop()`, `Serial.setTxTimeoutMs(0)`, no `while (!Serial)` |
