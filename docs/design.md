# Architecture & Design — `esp32-web-bt-hid`

## 1. High-Level Architecture

The ESP32-S3-Zero acts as a single-purpose bridge between a browser on a PC/Mac (over Wi-Fi HTTP + binary WebSocket) and an Android phone (over Bluetooth Low Energy HID over GATT / HOGP).

```mermaid
flowchart LR
    subgraph Browser["PC / Mac Browser"]
        UI["Minimal Capture UI (/)<br/>Pointer Lock + Drag Fallback<br/>KeyboardEvent.code -> HID"]
        CFG["Settings & OTA UI (/settings)"]
    end

    subgraph ESP32["Waveshare ESP32-S3-Zero"]
        HTTP["ESPAsyncWebServer (:80)<br/>Embedded Gzipped Assets<br/>REST + Streaming OTA"]
        WS["Binary WebSocket (/ws)<br/>Single Active Session"]
        Q["FreeRTOS HID Event Queue<br/>(Zero-Alloc Fixed Structs)"]
        HID["BleHidService (NimBLE 2.x)<br/>HOGP Keyboard + Mouse<br/>Single-Host NVS Bond"]
        WIFI["WifiManager + DNS + mDNS<br/>STA (15s) -> AP Fallback"]
        STORE["ConfigStore (NVS)"]
        HW["HardwareUI<br/>WS2812 (GPIO21) + BOOT (GPIO0)"]
    end

    subgraph Phone["Android Phone"]
        BT["Native BLE HID Input<br/>Keyboard + Pointer"]
    end

    UI <-->|"Binary WS Frames (~60Hz)"| WS
    CFG <-->|"HTTP JSON / Multipart OTA"| HTTP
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

- **Toolchain:** PlatformIO (`pioarduino` / `platform-espressif32` with Arduino-ESP32 3.x / ESP-IDF 5.x underneath).
- **Board Target:** Waveshare ESP32-S3-Zero (`esp32-s3-fh4r2`, 4 MB Flash, 2 MB Quad PSRAM, `ARDUINO_USB_MODE=1`, `ARDUINO_USB_CDC_ON_BOOT=1`).
- **Core Libraries:**
  - `h2zero/NimBLE-Arduino` (`^2.x`) — compact BLE 5.0 stack (~100 KB less SRAM and ~50% less Flash than Bluedroid). We implement the composite HID GATT service directly on `NimBLEHIDDevice` to avoid unmaintained third-party BLE-Combo forks.
  - `ESP32Async/ESPAsyncWebServer` + `ESP32Async/AsyncTCP` — non-blocking HTTP, WebSocket, and streaming OTA server.
  - Built-in Arduino-ESP32 libraries: `WiFi`, `DNSServer`, `ESPmDNS`, `Preferences`, `Update`, `esp_ota_ops.h`, and native RMT `rgbLedWrite()` for the WS2812 LED (no external NeoPixel/FastLED dependency).
- **Embedded Web Assets:** A PlatformIO pre-build Python script (`scripts/embed_web.py`) minifies and gzips `web/index.html` and `web/settings.html` into `include/web_assets.h` as `const uint8_t[] PROGMEM`. This eliminates any LittleFS/SPIFFS partition or second flash step and keeps OTA single-file.

---

## 3. Flash Memory Layout (`partitions.csv`)

Targeting the ESP32-S3-Zero's **4 MB (`0x400000`) flash** with dual OTA slots and rollback support:

| Partition | Type | SubType | Offset | Size | Purpose |
|---|---|---|---|---|---|
| `nvs` | data | nvs | `0x009000` | `0x005000` (20 KB) | Wi-Fi credentials, BLE name, NimBLE bonds |
| `otadata` | data | ota | `0x00E000` | `0x002000` (8 KB) | Active OTA slot & rollback state |
| `app0` | app | ota_0 | `0x010000` | `0x1F0000` (1,984 KB) | Firmware slot A |
| `app1` | app | ota_1 | `0x200000` | `0x1F0000` (1,984 KB) | Firmware slot B |
| `coredump` | data | coredump | `0x3F0000` | `0x010000` (64 KB) | Crash diagnostics / reserved |

- Expected firmware size (NimBLE + Wi-Fi + AsyncWebServer + ~10 KB gzipped UI): **~1.15–1.30 MB**, leaving **~680–830 KB headroom** per OTA slot.
- **OTA Rollback:** After boot completes Wi-Fi and BLE initialization cleanly, firmware calls `esp_ota_mark_app_valid_cancel_rollback()`. If a flashed OTA crashes during startup, the bootloader automatically reverts to the previous working slot.

---

## 4. Module Design

### 4.1 `ConfigStore` (`src/config_store.h/.cpp`)
Thin NVS wrapper (`Preferences`, namespace `"cfg"`):
- Keys:
  - `ssid` (string, max 32 bytes)
  - `pass` (string, max 64 bytes)
  - `ble_name` (string, max 24 bytes, default `"ESP32-HID"`)
- `factoryReset()`: clears `"cfg"` namespace, calls `NimBLEDevice::deleteAllBonds()`, flushes serial, and calls `ESP.restart()`.

### 4.2 `WifiManager` (`src/wifi_manager.h/.cpp`)
Deterministic state machine:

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

- **Pre-scan before AP launch:** When entering AP mode, perform a brief 2.4 GHz scan in `WIFI_STA` mode *before* launching `WIFI_AP`, caching the discovered networks in RAM. This prevents AP clients from being disconnected by channel hopping when opening `/settings`. (A manual "Rescan" button is also provided with a brief note that scanning in AP mode may momentarily pause the AP.)
- **SoftAP Parameters:**
  - SSID: `ESP32-HID-XXXX` (last 4 uppercase hex digits of chip MAC).
  - Open network (no AP password, per zero-friction requirement) on IP `192.168.4.1/24`.
  - `DNSServer` on UDP port 53 responds to all A-record queries with `192.168.4.1` (captive portal).
- **STA Mode Parameters:**
  - Hostname & mDNS: `esp32-hid` (`http://esp32-hid.local`).
  - `WiFi.setAutoReconnect(true)`.
- **Wi-Fi + BLE Coexistence:**
  - Explicitly use `esp_wifi_set_ps(WIFI_PS_MIN_MODEM)` (required by ESP-IDF software coexistence when BLE and Wi-Fi share the 2.4 GHz radio).

### 4.3 `BleHidService` (`src/ble_hid.h/.cpp`)
Built directly on `NimBLE-Arduino` 2.x (`NimBLEDevice`, `NimBLEServer`, `NimBLEHIDDevice`):

#### Composite HID Report Map
Two report IDs inside a single HOGP Report Map:
- **Report ID `0x01` — Standard 6KRO Keyboard (8 bytes input + 1 byte LED output):**
  - Byte 0: Modifier bitmask (`LCtrl`, `LShift`, `LAlt`, `LGui`, `RCtrl`, `RShift`, `RAlt`, `RGui`)
  - Byte 1: Reserved (`0x00`)
  - Bytes 2–7: Up to 6 simultaneous active USB HID Usage IDs (`0x00..0xE7`)
  - Output Report (1 byte): Host LED states (Num/Caps/Scroll Lock, accepted silently)
- **Report ID `0x02` — Relative Mouse (4 bytes input):**
  - Byte 0: Button bitmask (`bit0=Left`, `bit1=Right`, `bit2=Middle`)
  - Byte 1: `int8_t dx` (`-127..127`)
  - Byte 2: `int8_t dy` (`-127..127`)
  - Byte 3: `int8_t wheel` (`-127..127`)

#### Android-Compatible Pairing & Single-Host Lock
- **Advertising:**
  - Service UUID: HID (`0x1812`)
  - Appearance: `0x03C1` (Keyboard) — ensures Android Bluetooth settings immediately recognizes it as an input device and shows the keyboard icon.
  - Device name placed in primary advertising packet if ≤ 18 bytes, otherwise in Scan Response (`enableScanResponse(true)`).
  - `pServer->advertiseOnDisconnect(true)`.
- **Security (Just Works + LE Secure Connections + IRK):**
  - `NimBLEDevice::setSecurityAuth(true, false, true)` (bonding=true, MITM=false, SC=true).
  - `NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT)`.
  - `NimBLEDevice::setSecurityInitKey(BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID)`.
  - `NimBLEDevice::setSecurityRespKey(BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID)` — **critical for Android**, which uses Resolvable Private Addresses (RPAs) and requires IRK exchange to recognize reconnects.
- **Single-Host Policy:**
  - In `onConnect(NimBLEServer* pServer, NimBLEConnInfo& connInfo)`:
    - Request low-latency connection params: `minInterval=6` (7.5 ms), `maxInterval=12` (15 ms), `latency=0`, `timeout=400` (4 s).
    - If `NimBLEDevice::getNumBonds() > 0`, verify the peer matches the stored bond identity once encrypted (or in `onAuthenticationComplete`); if an unbonded stranger pairs while a bond already exists, delete the stranger's bond and disconnect it immediately.
  - Suppress all HID notifications until the link is connected **and** encrypted (`connInfo.isEncrypted()`).
- **Canonical State & `releaseAll()`:**
  - Tracks active keyboard modifier mask, 6-slot active key array, and active mouse button bitmask.
  - `releaseAll()` zeroes both reports and transmits them immediately if connected/encrypted.
  - Called automatically on BLE disconnect, WebSocket disconnect, client blur (`0x05`), client takeover, OTA start, and factory reset.

#### Non-Blocking Event Queue
- `AsyncWebSocket` callbacks enqueue fixed-size 8-byte `HidEvent` structs onto a FreeRTOS queue (`xQueueCreate(64, sizeof(HidEvent))`) without allocating memory or calling BLE APIs directly from the AsyncTCP task.
- A dedicated processing loop (`hidService.processQueue()` called in `loop()` or a pinned FreeRTOS task) drains the queue:
  - Coalesces adjacent `MOUSE_MOVE` events in the queue (clamping accumulated `dx`, `dy`, `wheel` to `-127..127`) so rapid mouse updates never overflow BLE notification buffers.
  - Emits keyboard and mouse button transitions immediately in order.

### 4.4 `WebServerApp` (`src/web_server.h/.cpp`)
Runs `ESPAsyncWebServer` on port `80`.

#### HTTP Routes
| Method & Path | Behavior |
|---|---|
| `GET /` | Serves gzipped `index.html` (`Cache-Control: no-cache`) |
| `GET /settings` | Serves gzipped `settings.html` |
| `GET /api/status` | JSON: `{ wifiMode, ssid, ip, rssi, mdns, bleState, bleName, bonded, bondedAddr, fwVersion, freeHeap, uptimeSec }` |
| `POST /api/wifi/scan` | Returns JSON array of `{ ssid, rssi, secure }` (cached pre-scan in AP mode unless `?live=1`; live scan in STA mode) |
| `POST /api/wifi/save` | Body JSON `{ ssid, password }`; saves to NVS, returns `200`, reboots in 500 ms |
| `POST /api/wifi/forget` | Clears saved Wi-Fi from NVS, returns `200`, reboots into AP mode in 500 ms |
| `POST /api/ble/name` | Body JSON `{ name }`; validates 1–24 ASCII chars, saves to NVS, reboots in 500 ms |
| `POST /api/ble/advertise` | Disconnects active BLE peer (if any) and restarts advertising |
| `POST /api/ble/forget` | Releases HID, deletes all BLE bonds, restarts advertising |
| `POST /api/ota` | Multipart/binary firmware upload streamed directly to `Update.write()`; validates magic byte `0xE9`, flashes inactive OTA slot, reboots on success |
| `POST /api/system/reboot` | Cleanly releases HID and reboots in 500 ms |
| `POST /api/system/factory-reset` | Clears NVS + BLE bonds and reboots in 500 ms |
| Captive portal probes & `onNotFound` (AP mode) | Redirects `302` to `http://192.168.4.1/` |

#### Binary WebSocket Protocol (`/ws`)
Designed for minimum latency and zero JSON parsing on the hot path:

**Client → ESP32 (Binary frames):**
| OpCode | Payload | Total Bytes | Description |
|---|---|---|---|
| `0x01` | `<keycode:u8> <modifiers:u8>` | 3 | Key down (USB HID Usage ID `0x04..0xE7` + full 8-bit modifier bitmask) |
| `0x02` | `<keycode:u8> <modifiers:u8>` | 3 | Key up (USB HID Usage ID + current 8-bit modifier bitmask) |
| `0x03` | `<dx:i8> <dy:i8> <wheel:i8>` | 4 | Relative mouse movement & vertical scroll |
| `0x04` | `<buttons:u8>` | 2 | Mouse button bitmask (`1=L, 2=R, 4=M`) |
| `0x05` | *(none)* | 1 | Release all held keys and mouse buttons |
| `0x06` | *(none)* | 1 | Keepalive ping (server replies with pong/status) |

*(Note: Modifier-only key presses such as pressing Shift or Ctrl alone send `0x01 0x00 <modifiers>` / `0x02 0x00 <modifiers>`, ensuring Android sees standalone modifier presses cleanly as well.)*

**ESP32 → Client (Text JSON frames, low frequency):**
- On connect and on BLE/Wi-Fi state change:
  `{"type":"status","ble":"connected"|"advertising","wifi":"ap"|"sta","ip":"192.168.x.x","bleName":"ESP32-HID"}`
- On second tab takeover:
  `{"type":"taken_over"}` sent to previous client before closing it; `hidService.releaseAll()` runs immediately on takeover.

### 4.5 `HardwareUI` (`src/hardware_ui.h/.cpp`)
- **WS2812 RGB LED (GPIO21):**
  - Uses Arduino-ESP32 3.x native `rgbLedWrite(21, r, g, b)` capped at max channel intensity `40` (~15% brightness).
  - Non-blocking `millis()` animation tick called from `loop()`:
    - `STA_CONNECTING`: Blinking Amber (500 ms)
    - `AP_ADVERTISING`: Solid Blue
    - `STA_ADVERTISING`: Breathing/Pulsing Cyan
    - `BLE_CONNECTED`: Solid Green
    - `OTA_IN_PROGRESS`: Blinking Purple (200 ms)
    - `FACTORY_RESET_HOLD` / `ERROR`: Fast Blinking Red (100 ms)
- **BOOT Button (GPIO0):**
  - Active-low with internal pull-up (`INPUT_PULLUP`), 40 ms debounce.
  - Ignores button state if already held at power-on (avoids accidental triggers after ROM download mode).
  - Release between `50 ms` and `2000 ms` → calls `bleHid.restartAdvertising()`.
  - Held continuously for `≥ 5000 ms` → flashes Red LED rapidly while held past 2 s as warning, triggers `configStore.factoryReset()` at 5 s.

---

## 5. Web Frontend Design (`web/`)

Zero external CDN dependencies (must work completely offline in AP mode). Pure HTML5 + CSS + ES6 JS, < 10 KB gzipped total.

### 5.1 Control Page (`web/index.html`)
- **Top Status Bar (compact, single row):**
  - Left: BLE status pill (Green `Connected` / Blue `Advertising`), WS status dot, Wi-Fi IP/mode label.
  - Right: `Mac Cmd→Ctrl` toggle (auto-enabled on macOS on first visit, saved in `localStorage`), `Mouse Speed` slider (`0.2x – 3.0x`, saved in `localStorage`), `Settings` link (`/settings`).
- **Main Capture Surface (fills remaining viewport):**
  - Dark minimalist surface with a subtle centered status hint:
    - Idle/Unlocked: `"Click to lock mouse & type • Drag here for touchpad"`
    - Pointer Locked: `"Captured — Esc unlocks mouse • Shift+Esc sends Back/Esc"`
  - **Pointer Lock Mode (Primary):**
    - Clicking the surface calls `surface.requestPointerLock()`.
    - Captures `mousemove` (`e.movementX`, `e.movementY`), `mousedown`/`mouseup` (buttons 0, 1, 2; `contextmenu` prevented), and `wheel` (`deltaY`).
    - Accumulates fractional scaled deltas in floats, flushes integer `-127..127` chunks at `requestAnimationFrame` (~60 Hz) as `0x03` binary frames to minimize WebSocket packet rate while staying silky smooth.
  - **Drag-Touchpad Fallback (When Unlocked):**
    - Clicking/focusing the capture surface enables live keyboard capture even without Pointer Lock.
    - Pointer drag (`pointerdown` + `pointermove` + `pointerup`) sends relative mouse movement; short tap sends Left click; right-click sends Right click; mouse wheel / two-finger trackpad scroll sends vertical scroll.
  - **Keyboard Capture:**
    - Complete `CODE_TO_HID` table mapping `KeyboardEvent.code` to USB HID Usage IDs (`KeyA`..`KeyZ`, `Digit0`..`Digit9`, `Enter`, `Escape`, `Backspace`, `Tab`, `Space`, punctuation, `F1`..`F12`, `Insert`/`Delete`/`Home`/`End`/`PageUp`/`PageDown`, `Arrow*`, `CapsLock`, `Numpad*`).
    - Tracks modifier state (`LCtrl`, `LShift`, `LAlt`, `LGui`, `RCtrl`, `RShift`, `RAlt`, `RGui`), applying the `Mac Cmd→Ctrl` remap when enabled.
    - `Shift+Escape` while Pointer Lock is active sends HID `Escape` (`0x29`, without Shift) so the user can trigger Android "Back" without unlocking the mouse.
    - Ignores `event.repeat`? Wait—Android handles hardware key-repeat natively on a held HID key! Ignoring browser `event.repeat` prevents redundant WebSocket frames while still allowing smooth native OS key repeat on Android!
  - **Safety Releases:**
    - `window.addEventListener('blur', sendReleaseAll)`
    - `document.addEventListener('visibilitychange', ...)`
    - `document.addEventListener('pointerlockchange', ...)` (releases held mouse buttons on unlock)
    - Automatic WebSocket reconnect with exponential backoff (500 ms → 3 s) if the ESP32 reboots or Wi-Fi blips (unless displaced by `taken_over`).

### 5.2 Settings Page (`web/settings.html`)
Clean 4-card dark UI matching `/`:
1. **Wi-Fi Card:** Current mode/SSID/IP/RSSI, "Scan Networks" button populating an SSID dropdown, SSID + Password inputs, "Save & Reboot" and "Forget Wi-Fi" buttons.
2. **Bluetooth Card:** BLE status, bonded address, editable BLE device name, "Re-advertise" and "Forget BLE Bond" buttons.
3. **Firmware Update (OTA) Card:** File picker for `firmware.bin`, "Upload & Flash" button using `XMLHttpRequest` to `/api/ota` with live progress bar and automatic reconnect prompt after reboot.
4. **System Card:** Firmware version, free heap, uptime, "Reboot" and "Factory Reset" (with confirmation prompt) buttons.

---

## 6. Repository Structure

```text
esp32-web-bt-hid/
├── .github/
│   └── workflows/
│       └── build.yml           # PlatformIO CI build, GitHub Release binaries, Pages flasher
├── docs/
│   ├── requirements.md         # Requirements specification
│   ├── design.md               # Architecture & design document (this file)
│   ├── implementation-plan.md  # Milestone-by-milestone build & test plan
│   └── flasher/
│       └── index.html          # ESP Web Tools USB flasher page (published to GitHub Pages)
├── include/
│   └── web_assets.h            # Generated at build time (gitignored)
├── scripts/
│   ├── embed_web.py            # PlatformIO pre-build script: minify + gzip web/ -> web_assets.h
│   └── merge_bin.py            # Generates merged factory binary for initial USB flashing
├── src/
│   ├── main.cpp                # Boot sequence, task wiring, main loop, OTA rollback validation
│   ├── config.h                # Pin definitions, constants, version macro
│   ├── config_store.h/.cpp     # NVS persistence & factory reset
│   ├── wifi_manager.h/.cpp     # STA/AP state machine, pre-scan, DNS captive portal, mDNS
│   ├── ble_hid.h/.cpp          # NimBLE 2.x HOGP composite keyboard+mouse & event queue
│   ├── web_server.h/.cpp       # AsyncWebServer routes, binary WS handler, streaming OTA
│   └── hardware_ui.h/.cpp      # GPIO21 WS2812 status LED + GPIO0 BOOT button state machine
├── test/
│   └── test_hid_protocol/      # Host/native unit tests for binary parser, 6KRO & mouse coalescing
├── web/
│   ├── index.html              # Minimal live keyboard + mouse capture UI
│   └── settings.html           # Wi-Fi, BLE, OTA, and system settings UI
├── partitions.csv              # 4 MB dual-OTA partition table
├── platformio.ini              # ESP32-S3-Zero + native test environments
└── README.md                   # Quickstart, LED legend, flashing & security note
```

---

## 7. Key Risks & Mitigations

| Risk | Impact | Mitigation |
|---|---|---|
| Android BLE MAC rotation (RPA) breaks auto-reconnect after reboot | Phone fails to reconnect automatically | Enable IRK key distribution (`BLE_SM_PAIR_KEY_DIST_ID`) in NimBLE security settings |
| Android rejects BLE HID pairing if passkey is enabled | Pairing fails or loops | Use "Just Works" LE Secure Connections (`NO_IO`, `bonding=true`, `mitm=false`, `sc=true`) |
| Single 2.4 GHz radio contention between Wi-Fi and BLE | Jittery mouse or dropped BLE packets | Use `WIFI_PS_MIN_MODEM`, NimBLE (low memory/CPU), tiny binary WS frames, 60 Hz mouse coalescing, and 7.5–15 ms BLE connection interval |
| Flashing lock-out on ESP32-S3-Zero's single USB-C port | Hard to reflash or read serial logs | Keep `ARDUINO_USB_MODE=1` (Hardware CDC / JTAG), never switch port to TinyUSB HID |
| Stuck keys if browser tab closes or Wi-Fi drops mid-keypress | Endless repeating key on Android | Multi-layer `releaseAll()` on client blur, pointerlock exit, WS disconnect, BLE disconnect, and client takeover |
| Wi-Fi scan in AP mode disconnects the user's computer | Captive portal drops during setup | Pre-scan nearby networks in `WIFI_STA` before starting `WIFI_AP` and serve cached results |
| Bricking device during Wi-Fi OTA update | Requires USB reflash | Dual 1.94 MB OTA partitions + `esp_ota_mark_app_valid_cancel_rollback()` after clean boot |
