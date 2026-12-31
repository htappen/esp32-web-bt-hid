# Implementation Plan — `esp32-web-bt-hid`

This plan breaks down building [requirements.md](requirements.md) and [design.md](design.md) into seven incremental, verifiable milestones.

---

## Milestone 1: Project Scaffold, Partition Table & Core HID Logic (with Native Unit Tests)

**Goal:** Establish a clean, reproducible PlatformIO project targeting the Waveshare ESP32-S3-Zero, plus hardware-independent unit tests for the binary protocol and HID report state machine.

**Tasks:**
1. Create `platformio.ini` with two environments:
   - `esp32-s3-zero`: `pioarduino` Arduino-ESP32 3.x platform, `esp32-s3-fh4r2` / `esp32-s3-devkitc-1` tuned for 4 MB Flash + 2 MB Quad PSRAM (`BOARD_HAS_PSRAM`, `ARDUINO_USB_MODE=1`, `ARDUINO_USB_CDC_ON_BOOT=1`), `NimBLE-Arduino@^2`, `ESP32Async/ESPAsyncWebServer`, `ESP32Async/AsyncTCP`, custom `partitions.csv`, `pre:scripts/embed_web.py`.
   - `native`: host C++ unit-test environment using Unity (`pio test -e native`).
2. Create `partitions.csv` (4 MB dual 1.94 MB OTA slots + NVS + otadata + coredump).
3. Create `src/config.h` (GPIO21 RGB LED, GPIO0 BOOT button, Wi-Fi timeouts, BLE defaults, firmware version macro).
4. Create `scripts/embed_web.py` (minify + gzip `web/*.html` into `include/web_assets.h` as `PROGMEM` byte arrays) and `scripts/merge_bin.py` (merge bootloader, partition table, `boot_app0`, and app binary into a `0x0`-offset factory `.bin`).
5. Create `.gitignore` (ignore `.pio/`, `include/web_assets.h`, local IDE artifacts).
6. Implement pure-C++ `src/hid_state.h/.cpp` (decoupled from NimBLE for testability):
   - Binary WebSocket packet decoder (`0x01`..`0x06`, bounds-checked).
   - 6-key rollover (6KRO) keyboard report state machine (press, release, overflow handling, modifier updates, `releaseAll()`).
   - Mouse button state tracking and relative delta coalescing/clamping (`-127..127`).
7. Add host unit tests in `test/test_hid_protocol/test_hid_protocol.cpp` covering every opcode, malformed/truncated packets, 6KRO rollover, modifier-only reports, mouse delta coalescing/clamping, and `releaseAll()`.

**Verification:**
- `pio test -e native` passes 100%.
- `pio run -e esp32-s3-zero` compiles cleanly (skeleton `main.cpp`) and reports flash usage well within 1.94 MB.

---

## Milestone 2: NVS Config Store & Onboard Hardware UI

**Goal:** Implement persistent device settings and physical LED/button feedback for the ESP32-S3-Zero.

**Tasks:**
1. Implement `src/config_store.h/.cpp`:
   - Load/save `ssid`, `pass`, and `ble_name` (default `"ESP32-HID"`) in NVS namespace `"cfg"`.
   - Input length validation and sanitization.
   - `factoryReset()` helper clearing NVS namespace and BLE bonds before rebooting.
2. Implement `src/hardware_ui.h/.cpp`:
   - Non-blocking WS2812 RGB LED state renderer on GPIO21 using native `rgbLedWrite()`, capped at ~15% brightness, implementing all 6 status patterns from `design.md`.
   - Debounced GPIO0 BOOT button state machine:
     - Ignores button if held at boot until released.
     - Short press (`50 ms – 2 s`) emits `RE_ADVERTISE` callback.
     - Long hold (`≥ 5 s`) flashes red warning after `2 s` and triggers `FACTORY_RESET` callback at `5 s`.

**Verification:**
- Compiles cleanly with `pio run -e esp32-s3-zero`.
- On hardware: LED cycles through status colors cleanly at low brightness; short-press logs re-advertise; 5s hold triggers factory reset and reboot.

---

## Milestone 3: BLE HID Composite Service (`NimBLE-Arduino` 2.x)

**Goal:** Deliver an Android-compatible, low-latency composite BLE HID keyboard + mouse service with single-host bonding.

**Tasks:**
1. Implement `src/ble_hid.h/.cpp` directly on `NimBLEHIDDevice`:
   - Composite HID Report Map: Report ID `0x01` (8-byte Boot-compatible Keyboard + 1-byte LED Output) and Report ID `0x02` (4-byte Relative Mouse: buttons, `dx`, `dy`, `wheel`).
   - Device Information Service (`0x180A`, PnP ID) and Battery Service (`0x180F`, 100%).
   - Advertising setup: HID Service UUID `0x1812`, Appearance `0x03C1` (Keyboard), name placement with Scan Response fallback for names > 18 bytes, `advertiseOnDisconnect(true)`.
   - Android pairing security: Just Works LE Secure Connections (`NO_IO`, bonding=true, mitm=false, sc=true) + IRK distribution (`BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID`).
   - Single-host lock in `onConnect` / `onAuthenticationComplete`: allow bonded peer, reject & purge unbonded strangers while a bond exists; suppress HID notifications until link is encrypted.
   - Low-latency connection parameter update (`7.5–15 ms`, latency `0`, supervision timeout `4 s`).
   - FreeRTOS queue (`64 × HidEvent`) + `processQueue()` with adjacent mouse-move coalescing + `releaseAll()` on disconnect.
   - Public actions: `restartAdvertising()`, `forgetBond()`, `getStatus()`.

**Verification:**
- Compiles cleanly under `pio run -e esp32-s3-zero`.
- On hardware: Android phone pairs with zero PIN prompt, recognizes both keyboard and mouse pointer, reconnects automatically after ESP32 reboot, rejects a second unbonded phone, and allows re-pairing after `forgetBond()`.

---

## Milestone 4: Wi-Fi Manager, Captive Portal & mDNS

**Goal:** Implement zero-lockout Wi-Fi boot flow (STA with 15s fallback to AP) and local discovery.

**Tasks:**
1. Implement `src/wifi_manager.h/.cpp`:
   - Pre-scan 2.4 GHz networks in `WIFI_STA` before entering `WIFI_AP` and store results in a bounded vector (top ~20 unique SSIDs sorted by RSSI).
   - If saved SSID exists: attempt STA connect for up to `15 s` with LED in `STA_CONNECTING` state.
   - On STA success: start mDNS (`esp32-hid.local`), enable `WiFi.setAutoReconnect(true)`, configure `esp_wifi_set_ps(WIFI_PS_MIN_MODEM)`.
   - On STA timeout or no saved SSID: start open SoftAP `ESP32-HID-XXXX` (`192.168.4.1`), start wildcard `DNSServer` on UDP 53, configure `WIFI_PS_MIN_MODEM`.
   - Expose status query (`mode`, `ssid`, `ip`, `rssi`, `mdns`) and safe network scan helper.

**Verification:**
- First boot with empty NVS creates `ESP32-HID-XXXX` AP and resolves captive portal queries to `192.168.4.1`.
- Saving valid home Wi-Fi connects in STA mode and responds at `http://esp32-hid.local`.
- Saving an unreachable SSID falls back to AP mode within ~15 seconds.

---

## Milestone 5: Async Web Server, Binary WebSocket Bridge & Streaming OTA

**Goal:** Wire HTTP routes, low-latency binary WebSocket HID forwarding, and Wi-Fi OTA updates into `main.cpp`.

**Tasks:**
1. Implement `src/web_server.h/.cpp`:
   - Serve gzipped `index.html` at `/` and `settings.html` at `/settings` from `include/web_assets.h`.
   - Captive-portal handlers (`/generate_204`, `/hotspot-detect.html`, `/ncsi.txt`, `/connecttest.txt`, AP `onNotFound` → 302 redirect to `http://192.168.4.1/`).
   - REST API endpoints: `GET /api/status`, `POST /api/wifi/scan`, `POST /api/wifi/save`, `POST /api/wifi/forget`, `POST /api/ble/name`, `POST /api/ble/advertise`, `POST /api/ble/forget`, `POST /api/system/reboot`, `POST /api/system/factory-reset`.
   - Single-active-client WebSocket (`/ws`):
     - Track `activeClientId`; on new connection, send `{"type":"taken_over"}` to previous client, close it, and enqueue `RELEASE_ALL`.
     - Decode incoming binary frames (`0x01`..`0x06`) and push directly to `BleHidService` queue (zero heap allocation).
     - Push JSON status updates on connect and on BLE/Wi-Fi state changes.
     - Enqueue `RELEASE_ALL` on client disconnect or error.
   - Streaming OTA handler (`POST /api/ota`):
     - Pause/release HID, switch LED to `OTA_IN_PROGRESS`.
     - Validate ESP32 image magic (`0xE9`), stream chunks to `Update.write()`, finalize with `Update.end(true)`, return JSON result, and schedule reboot in 500 ms.
2. Implement `src/main.cpp`:
   - Initialize Serial/JTAG (non-blocking), `HardwareUI`, `ConfigStore`, `BleHidService`, `WifiManager`, `WebServerApp`.
   - Call `esp_ota_mark_app_valid_cancel_rollback()` once subsystems initialize cleanly.
   - Run clean, non-blocking `loop()` servicing `wifiManager.loop()`, `bleHid.processQueue()`, `webServer.loop()`, `hardwareUi.loop()`, and deferred reboots.

**Verification:**
- `pio run -e esp32-s3-zero` compiles and fits comfortably in the 1.94 MB OTA partition.
- End-to-end API smoke test over HTTP/WS; OTA upload of a rebuilt `firmware.bin` succeeds and preserves NVS Wi-Fi & BLE bond data across reboot.

---

## Milestone 6: Minimal Control UI & Settings Frontend

**Goal:** Build the zero-dependency, offline-capable web UIs (`web/index.html` and `web/settings.html`).

**Tasks:**
1. Build `web/index.html`:
   - Minimal dark UI: single 36px status bar (BLE pill, WS indicator, IP/mode, `Mac Cmd→Ctrl` toggle, sensitivity slider, `Settings` link) + full-viewport capture canvas.
   - Complete US-QWERTY `KeyboardEvent.code -> USB HID Usage ID` lookup map (including modifiers, arrows, nav cluster, function keys, numpad).
   - Mac `Cmd → Ctrl` remap toggle (defaults on for macOS, persisted in `localStorage`).
   - Pointer Lock click-to-capture with `requestAnimationFrame` (~60 Hz) mouse delta accumulation & binary `0x03` framing; left/right/middle button state (`0x04`) and scroll wheel.
   - Drag-touchpad fallback when Pointer Lock is inactive or unavailable.
   - `Shift+Esc` chord to send HID `Escape` while Pointer Lock remains active; plain `Esc` sends HID `Escape` when unlocked.
   - Safety `0x05` (Release All) on `window.blur`, `document.visibilitychange`, and `pointerlockchange` exit; automatic WS reconnect unless `taken_over`.
2. Build `web/settings.html`:
   - 4 cards: Wi-Fi (scan dropdown + SSID/pass + Save & Reboot + Forget), Bluetooth (status + bonded address + name + Re-advertise + Forget Bond), Firmware OTA (file picker + XHR upload progress bar + auto-reload polling), System (version, free heap, uptime, Reboot, Factory Reset).
3. Verify gzipped output via `scripts/embed_web.py` stays tiny (< 12 KB combined).

**Verification:**
- Test frontend locally in desktop browsers (Chrome/Edge/Safari/Firefox) against a mock or real WebSocket server and verify binary frames, Pointer Lock, drag fallback, Mac Cmd remap, and blur release.
- Rebuild firmware with embedded assets (`pio run -e esp32-s3-zero`).

---

## Milestone 7: CI/CD, Release Packaging & GitHub Pages Web Flasher

**Goal:** Automate builds, tests, release binaries, and one-click browser USB flashing.

**Tasks:**
1. Create `docs/flasher/index.html` and manifest template using **ESP Web Tools** (`esp-web-tools`) for Chrome/Edge USB-C flashing of the Waveshare ESP32-S3-Zero.
2. Create `.github/workflows/build.yml`:
   - On every push & PR: run `pio test -e native` and `pio run -e esp32-s3-zero`, upload firmware artifact, report Flash/RAM usage summary.
   - On `v*` tags: generate `firmware.bin` (for Web OTA) and `esp32-web-bt-hid-factory.bin` (merged `0x0` image via `scripts/merge_bin.py`), publish a GitHub Release, and deploy the updated flasher site + manifest + factory binary to GitHub Pages (`https://htappen.github.io/esp32-web-bt-hid/`).
3. Complete `README.md` with quickstart, flashing instructions (Web Flasher + PlatformIO + Web OTA), LED color legend, BOOT button controls, keyboard shortcuts (`Shift+Esc`, `Mac Cmd→Ctrl`), and trusted-network security disclaimer.

**Verification:**
- GitHub Actions workflow passes green on push and PR.
- On-device acceptance test checklist (all 8 criteria from `docs/requirements.md`) verified on a Waveshare ESP32-S3-Zero + Android phone + PC/Mac browser.
