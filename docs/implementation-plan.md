# Implementation Plan — `esp32-web-bt-hid`

This plan breaks down implementing [requirements.md](requirements.md) and [design.md](design.md) into seven incremental, independently buildable and verifiable milestones.

---

## Milestone 1: Project Scaffold, Partition Table, Build Pipeline & Pure-C++ Core Tests

**Goal:** Establish a rock-solid PlatformIO build targeting the Waveshare ESP32-S3-Zero, a working `embed_web.py` + `merge_bin.py` pipeline from day 1, and native unit tests for all pure-C++ logic.

**Tasks:**
1. Create `platformio.ini` with two cleanly separated environments:
   - `[env:esp32-s3-zero]`: pinned `pioarduino/platform-espressif32` release `.zip` URL (Arduino-ESP32 3.3.x / ESP-IDF 5.5.x), `board = waveshare_esp32_s3_zero`, `board_upload.flash_size = 4MB`, `board_upload.maximum_size = 4194304`, `board_build.partitions = partitions.csv`, `-UBOARD_HAS_PSRAM`, `-DARDUINO_USB_MODE=1`, `-DARDUINO_USB_CDC_ON_BOOT=1`, scoped `lib_deps` (`h2zero/NimBLE-Arduino@^2.2.3`, `ESP32Async/ESPAsyncWebServer`, `ESP32Async/AsyncTCP`, `bblanchon/ArduinoJson@^7`), and scoped `extra_scripts = pre:scripts/embed_web.py`.
   - `[env:native]`: `platform = native`, `test_build_src = no` (zero ESP32 libs or pre-build scripts).
2. Create `partitions.csv` (4 MB dual 1.94 MB OTA slots `app0`/`app1` + `nvs` + `otadata` + 64 KB `reserved` tail).
3. Create `src/config.h` (`PIN_RGB_LED=21`, `LED_COLOR_ORDER=LED_COLOR_ORDER_RGB`, `PIN_BOOT_BTN=0`, Wi-Fi/BLE/watchdog constants, and `#ifndef FW_VERSION` defaulting to `"dev"`).
4. Create minimal valid stub files `web/hid_protocol.js`, `web/index.html`, and `web/settings.html` so the asset pipeline compiles cleanly from Milestone 1 through Milestone 5.
5. Create build scripts:
   - `scripts/embed_web.py`: inlines `web/hid_protocol.js` into `web/index.html`, minifies + gzips `web/index.html` and `web/settings.html` into `include/web_assets.h`, fails fast if any input file is missing, and checks gzipped size ≤ 12 KB.
   - `scripts/merge_bin.py`: runs `esptool` with exact ESP32-S3 offsets (`0x0000` `bootloader.bin`, `0x8000` `partitions.bin`, `0xE000` `boot_app0.bin`, `0x10000` `firmware.bin`, `--chip esp32s3 --flash_mode dio --flash_freq 80m --flash_size 4MB`) to emit `esp32-web-bt-hid-factory.bin`, and validates magic bytes (`0xE9` at `0x0` and `0x10000`, `0xAA50` at `0x8000`, `0xABCD5432` at `0x10020`, total size ≤ 4 MB).
6. Create `.gitignore` (ignore `.pio/`, `include/web_assets.h`, build artifacts).
7. Implement hardware-independent pure-C++ library in `lib/hid_core/`:
   - `hid_state.h/.cpp`: binary packet decoder (`0x01`..`0x06`, bounds-checked), 6KRO keyboard state machine (ignores `keycode == 0x00 || >= 0xE0`, duplicate keydown idempotency, 7th-key drop policy, `releaseAll()`), mouse button mask, and relative delta coalescing/clamping (with remainder split for `|dx| > 127`).
   - `button_fsm.h/.cpp`: debounced BOOT button state machine (boot-held guard, `50 ms–2 s` short press, `2–5 s` warning & cancel-on-release, `≥ 5 s` factory reset).
   - `led_priority.h/.cpp`: LED status priority resolver matching `requirements.md` FR-5.1.
   - `validation.h/.cpp`: SSID/password/BLE-name validation and Wi-Fi scan deduplication/RSSI sorting.
8. Add comprehensive Unity tests in `test/test_hid_core/` covering all modules above (including malformed frames, `-128` clamping, 6KRO rollover, button timing edges, and LED priority).
9. Create skeleton `src/main.cpp` (with `extern "C" bool verifyRollbackLater() { return true; }` and `Serial.setTxTimeoutMs(0)`).

**Verification:**
- `pio test -e native` passes 100%.
- `pio run -e esp32-s3-zero` compiles cleanly and `scripts/merge_bin.py` emits and validates `esp32-web-bt-hid-factory.bin`.

---

## Milestone 2: NVS Config Store & Onboard Hardware UI

**Goal:** Implement decoupled persistent device settings and verified RGB LED / BOOT button hardware control.

**Tasks:**
1. Implement `src/config_store.h/.cpp`:
   - Load/save `ssid`, `pass` (empty allowed for open networks), and `ble_name` (1–24 ASCII chars, default `"ESP32-HID"`) in NVS namespace `"cfg"`.
   - `clear()` erases only `"cfg"` (no direct `NimBLEDevice` coupling).
2. Implement `src/hardware_ui.h/.cpp`:
   - Non-blocking WS2812 RGB LED renderer on GPIO21 using `rgbLedWriteOrdered(PIN_RGB_LED, LED_COLOR_ORDER, r, g, b)` (Waveshare RGB order, brightness capped at 40/255), driven by `lib/hid_core/led_priority`.
   - GPIO0 BOOT button driver backed by `lib/hid_core/button_fsm`, exposing `RE_ADVERTISE` and `FACTORY_RESET` events.
3. Wire a lightweight USB-Serial test harness in `src/main.cpp` (testing LED states, config save/clear, and factory reset coordination).

**Verification:**
- `pio test -e native` and `pio run -e esp32-s3-zero` pass cleanly.
- On hardware: verify all LED colors match expected RGB hues (Green is green, Red is red, Blue is blue, Amber/Cyan/Purple accurate); verify short-press logs re-advertise, 3 s hold cancels cleanly, and 5 s hold clears NVS and reboots.

---

## Milestone 3: BLE HID Composite Service (`NimBLE-Arduino >= 2.2.3`)

**Goal:** Deliver an Android-compatible, low-latency composite BLE HID keyboard + mouse service with single-host whitelist + IRK bonding.

**Tasks:**
1. Implement `src/ble_hid.h/.cpp` directly on `NimBLEHIDDevice`:
   - Composite HOGP Report Map: Report ID `0x01` (8-byte 6KRO Keyboard + 1-byte LED output) and Report ID `0x02` (4-byte Relative Mouse).
   - Explicit HOGP init: `setManufacturer`, `setPnp(0x02, 0x303A, 0x8001, 0x0100)`, `setHidInfo(0x00, 0x01)`, `setReportMap`, `getInputReport(1)`, `getOutputReport(1)`, `getInputReport(2)`, `READ_ENC`/`WRITE_ENC` properties, `setBatteryLevel(100)`, `startServices()`.
   - Advertising data: Flags, HID UUID `0x1812`, Appearance `0x03C1`, name in primary ADV if ≤ 18 bytes else Scan Response (`enableScanResponse(true)`), `advertiseOnDisconnect(true)`.
   - Security: Just Works LE SC (`setSecurityAuth(true, false, true)`, `BLE_HS_IO_NO_INPUT_OUTPUT`) + IRK distribution (`BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID`).
   - Single-host lock:
     - Populate NimBLE whitelist (`whiteListAdd`) and `BLE_HCI_ADV_FILT_CONN` from stored bond on boot and from `onIdentity(NimBLEConnInfo& connInfo)` on first pair.
     - Defense-in-depth identity check in `onIdentity` / `onAuthenticationComplete` (`MAX_BONDS >= 2`); delete & disconnect any mismatched peer.
     - 10-second unauthenticated-squatting watchdog in `loop()`.
   - Balanced connection params (`minInterval=9` / 11.25 ms, `maxInterval=12` / 15 ms, `latency=0`, `timeout=400`) requested in `onAuthenticationComplete`.
   - FreeRTOS queue (`64 × HidEvent`) + `processQueue()` using `xQueuePeek` contiguous mouse coalescing + `HidState` from `lib/hid_core/` + `releaseAll()` on disconnect.
   - Public control API (called from `loop()`): `restartAdvertising()`, `forgetBond()`, `pauseForOta()`, `resumeAfterOta()`, thread-safe `getStatus()` (including `bondedAddr` and `statusDirty` flag).
2. Wire `BleHidService` into `src/main.cpp` (coordinating full factory reset with `bleHid.forgetBond()` + `configStore.clear()`) and extend the USB-Serial test harness with commands to type test keys, sweep mouse, print bond status, and forget bond.

**Verification:**
- `pio run -e esp32-s3-zero` compiles cleanly.
- On hardware: Android phone pairs with zero PIN prompt, types & moves cursor via serial test commands, reconnects automatically after ESP32 power cycle (IRK RPA resolution), rejects a second unbonded phone, and allows re-pairing after `forgetBond()`.

---

## Milestone 4: Wi-Fi Manager, Captive Portal, mDNS & Early Coexistence Spike

**Goal:** Implement zero-lockout Wi-Fi (STA with 15 s fallback to AP), async scanning, and burn down the #1 RF risk (SoftAP/STA + BLE coexistence & SRAM budget) early.

**Tasks:**
1. Implement `src/wifi_manager.h/.cpp`:
   - Pre-scan 2.4 GHz networks in `WIFI_STA` before entering `WIFI_AP`; deduplicate & sort via `lib/hid_core/validation`, stored in a mutex-protected vector (top 20 SSIDs).
   - If saved SSID exists: attempt STA connect for up to `15 s` (`STA_CONNECTING` LED).
   - On STA success: start mDNS (`esp32-hid.local`), `WiFi.setAutoReconnect(true)`, call `esp_wifi_set_ps(WIFI_PS_MIN_MODEM)` (STA mode only).
   - On STA timeout or empty SSID: start open SoftAP `ESP32-HID-XXXX` (`192.168.4.1`) + wildcard `DNSServer` on UDP 53.
   - Non-blocking `requestScan()` using `WiFi.scanNetworks(true)` polled in `loop()`, handling `WIFI_AP → WIFI_AP_STA → WIFI_AP` safely when live-scanning in AP mode.
   - Thread-safe `getStatus()` (`mode`, `ssid`, `ip`, `rssi`, `mdns`, `statusDirty`).
2. Wire `WifiManager` into `src/main.cpp` and add serial harness commands to save/forget Wi-Fi credentials and run a **60 Hz BLE mouse + keystroke burst test** while Wi-Fi AP or STA is active.

**Verification:**
- Empty NVS boots into `ESP32-HID-XXXX` AP; valid saved Wi-Fi connects in STA mode and resolves `esp32-hid.local`; unreachable SSID falls back to AP within 15 s.
- **Coexistence & Memory Spike:** With both **AP mode + BLE connected** and **STA mode + BLE connected**, run sustained 60 Hz mouse + keyboard bursts for 5 minutes; confirm zero BLE disconnects, smooth Android cursor motion, and stable `ESP.getFreeHeap()` / `ESP.getMinFreeHeap()`.

---

## Milestone 5: Async Web Server, Binary WebSocket Bridge & Verified Streaming OTA

**Goal:** Wire HTTP routes, thread-safe binary WebSocket HID forwarding with keepalive watchdog, and hardened raw-binary OTA with verified rollback into `main.cpp`.

**Tasks:**
1. Implement `src/web_server.h/.cpp`:
   - Serve gzipped `index.html` at `/` and `settings.html` at `/settings` from `include/web_assets.h`; return `204` for `/favicon.ico`.
   - Captive-portal probe handlers (`/generate_204`, `/hotspot-detect.html`, `/ncsi.txt`, `/connecttest.txt`, `/canonical.html`, `/success.txt`, `/fwlink`) and AP-mode `onNotFound` (`302` to `http://192.168.4.1/` for non-API requests; JSON `404` for unknown `/api/*`).
   - REST API using `ArduinoJson@^7` with 512 B body cap: `GET /api/status`, `POST /api/wifi/scan`, `POST /api/wifi/save`, `POST /api/wifi/forget`, `POST /api/ble/name`, `POST /api/ble/advertise`, `POST /api/ble/forget`, `POST /api/system/reboot`, `POST /api/system/factory-reset`. All BLE/NVS/reboot mutations are queued via atomic flags for `loop()`.
   - Single-active-client WebSocket (`/ws`):
     - Safe takeover: send `{"type":"taken_over"}` to old client, swap `activeClientId` before closing old socket, enqueue `RELEASE_ALL`.
     - Guard `WS_EVT_DATA` & `WS_EVT_DISCONNECT` by `client->id() == activeClientId`.
     - Strictly validate `info->final && info->index == 0 && info->len == len && info->opcode == WS_BINARY`.
     - Handle `0x06` keepalive in `WebServerApp` (reset timestamp + reply); push `0x01..0x05` to `BleHidService` queue.
     - In `webServer.loop()`: enforce 4 s dead-client watchdog (`RELEASE_ALL` + close stale client), call `ws.cleanupClients()`, and broadcast JSON status (including `mdns`) when `statusDirty` is set (checking `client->canSend()`).
   - Hardened raw-binary OTA (`POST /api/ota`, `onBody` handler):
     - Atomic `otaInProgress` guard (`409` on concurrent).
     - Validate `total <= 0x1F0000`, `data[0] == 0xE9`, ESP32-S3 `chip_id == 0x0009` (offset 12), and `esp_app_desc_t` magic `0xABCD5432` (offset `0x20`).
     - Release HID, close WS clients, set `OTA_IN_PROGRESS` LED, call `bleHid.pauseForOta()`, stream to `Update.write()`, handle `request->onDisconnect` (`Update.abort()` + `bleHid.resumeAfterOta()` + brief `ERROR` LED), return `200 OK`, and schedule 500 ms deferred reboot.
2. Finalize `src/main.cpp`:
   - `extern "C" bool verifyRollbackLater() { return true; }`.
   - Boot sequence: `Serial.setTxTimeoutMs(0)`, log `esp_ota_get_state_partition()`, init `HardwareUI`, `ConfigStore`, `BleHidService`, `WifiManager`, `WebServerApp`.
   - Non-blocking `loop()`: service all subsystems, execute queued REST/button commands, and call `esp_ota_mark_app_valid_cancel_rollback()` after a **10-second stability timer**.

**Verification:**
- `pio run -e esp32-s3-zero` compiles cleanly and firmware size is **≤ 1,572,864 bytes (NFR-3)**.
- HTTP/WS API smoke tests pass; uploading `esp32-web-bt-hid-factory.bin` to `/api/ota` is rejected with `400`; uploading valid `firmware.bin` succeeds and preserves Wi-Fi + BLE bond.
- **OTA Rollback Test:** Flash a test OTA build that calls `abort()` at 3 s (before the 10 s stability timer) and confirm the bootloader automatically reverts to the previous working slot.

---

## Milestone 6: Minimal Control UI, Settings Frontend & JS Unit Tests

**Goal:** Build the offline-capable, zero-dependency frontend (`web/hid_protocol.js`, `web/index.html`, `web/settings.html`) with automated JS unit tests and a local mock WS server.

**Tasks:**
1. Implement `web/hid_protocol.js` (pure ES module, inlined into `index.html` at build time):
   - Full US-QWERTY `CODE_TO_HID` lookup map (`KeyboardEvent.code` → HID Usage ID).
   - Binary frame encoders (`0x01`..`0x06`) matching `lib/hid_core/hid_state` byte-for-byte.
   - `Mac Cmd → Android Ctrl` remap + **`metaChordKeys` stuck-key mitigation** + macOS `CapsLock` tap synthesis.
   - Browser-safe Android Back/Escape chords (`Ctrl+[` and `Alt+Backspace` → HID `0x29`, modifiers stripped).
   - Cross-browser `WheelEvent` normalization (`deltaMode` scaling, sign inversion, fractional detent accumulator).
2. Add `test/web/hid_protocol.test.mjs` (`node --test`) verifying golden binary frames, macOS `Meta` chord release, `Ctrl+[` / `Alt+Backspace` Escape mapping, wheel normalization across `PIXEL`/`LINE`/`PAGE`, and delta clamping.
3. Build `web/index.html`:
   - Compact dark status bar (BLE pill, WS dot, Wi-Fi IP/`esp32-hid.local`, `Lock Mouse` / `Touchpad` toggle, `Mac Cmd→Ctrl` toggle, `Mouse Speed` `0.2x–3.0x` slider, `Settings` link) with `.blur()` on toolbar inputs so typing is never stolen.
   - Full-viewport capture surface:
     - Defensive `requestPointerLock()` wrapper (Safari non-Promise + Chrome 130+ cooldown handling) and automatic Touchpad fallback with CNA hint if Pointer Lock is unavailable.
     - Explicit Touchpad mode (drag motion, `< 4 px` tap = Left click, right-click = Right click, wheel/two-finger scroll) without click-to-lock conflicts.
     - `requestAnimationFrame` (~60 Hz) mouse flush with `ws.bufferedAmount <= 512` backpressure guard.
     - `window.blur`, `visibilitychange`, and `pointerlockchange` `0x05` release-all handlers; `1.5 s` `0x06` keepalive timer; exponential-backoff WS reconnect (suppressed on `taken_over`).
4. Build `web/settings.html`:
   - 4 dark cards: Wi-Fi (async scan polling + AP live-rescan warning + dropdown/manual/open SSID + Save & Reboot + Forget), Bluetooth (status + bonded addr + name `1–24` chars + Re-advertise + Forget Bond), Firmware OTA (raw binary `XHR` to `/api/ota` with progress bar, factory-bin warning, error feedback, and post-reboot reconnect polling), System (version, free heap, uptime, Reboot, Factory Reset with confirmation).
5. Add `scripts/mock_ws_server.mjs` for rapid local browser testing without hardware.

**Verification:**
- `node --test test/web/hid_protocol.test.mjs` passes 100%.
- `scripts/embed_web.py` succeeds with combined gzipped assets **≤ 12 KB**, and `pio run -e esp32-s3-zero` stays **≤ 1.5 MB**.
- Manual verification via `mock_ws_server.mjs` and real ESP32-S3-Zero across desktop browsers.

---

## Milestone 7: CI/CD, GitHub Pages ESP Web Tools Flasher & Acceptance Matrix

**Goal:** Automate tests, builds, size gates, release binaries, and one-click Chrome/Edge USB-C flashing, and execute final end-to-end hardware verification.

**Tasks:**
1. Create `docs/flasher/index.html` and manifest template for **ESP Web Tools**:
   - `manifest.json` with `"chipFamily": "ESP32-S3"`, `"new_install_improv_wait_time": 0`, `"parts": [{ "path": "esp32-web-bt-hid-factory.bin", "offset": 0 }]` (same-origin relative path on GitHub Pages — avoids CORS failures).
   - Clear bootloader-entry instructions for Waveshare ESP32-S3-Zero (hold `BOOT` while plugging in USB-C if blank or unresponsive).
2. Create `.github/workflows/build.yml` with explicit permissions (`contents: write`, `pages: write`, `id-token: write`) and `workflow_dispatch`:
   - **On every push & PR:**
     1. Run `pio test -e native`.
     2. Run `node --test test/web/hid_protocol.test.mjs`.
     3. Run `pio run -e esp32-s3-zero` and fail if `firmware.bin > 1,572,864` bytes or gzipped web assets `> 12,288` bytes.
     4. Run `scripts/merge_bin.py` and verify merged `esp32-web-bt-hid-factory.bin` offsets/magic bytes.
     5. Upload build artifacts and post Flash/RAM summary.
   - **On `v*` tags (and manual `workflow_dispatch`):**
     1. Build with `-DFW_VERSION=\"${GITHUB_REF_NAME}\"`.
     2. Create GitHub Release attaching `firmware.bin` (Web OTA) and `esp32-web-bt-hid-factory.bin` (USB factory flash).
     3. Deploy `docs/flasher/` + `manifest.json` + `esp32-web-bt-hid-factory.bin` to GitHub Pages (`https://htappen.github.io/esp32-web-bt-hid/`).
3. Finalize `README.md` with quickstart, flashing options (Web Flasher, PlatformIO, Web OTA), LED legend, BOOT button controls, shortcuts (`Mac Cmd→Ctrl`, `Ctrl+[` / `Alt+Backspace`), and trusted-network disclaimer.

**Verification — End-to-End Hardware & Browser Acceptance Matrix:**
- [ ] **AC-1 / AC-2 (First Boot & AP Mode):** Factory flash boots into `ESP32-HID-XXXX`, solid blue LED, typing & mouse work over `http://192.168.4.1` with no STA Wi-Fi configured.
- [ ] **AC-3 (Android BLE HID):** Just Works pairing, solid green LED, survives ESP32 reboot (IRK RPA reconnect), rejects 2nd unbonded phone, re-pairs after Forget BLE Bond.
- [ ] **AC-4 (STA & Fallback):** Valid home Wi-Fi connects + resolves `esp32-hid.local`; unreachable SSID falls back to AP within 15 s.
- [ ] **AC-5 / AC-6 (Cross-Browser Matrix — NFR-4):** Verify Pointer Lock, Touchpad mode, `Mac Cmd→Ctrl` (no stuck keys on `Cmd+C`/`Cmd+V`), `Ctrl+[` / `Alt+Backspace` Android Back, and wheel scroll direction/speed across:
  - macOS Chrome, macOS Safari, macOS Firefox
  - Windows Chrome, Windows Edge, Windows Firefox
- [ ] **NFR-1 / NFR-2 (Latency & Soak):** Verify ≤ 30 ms feel (WS ping RTT + 11.25–15 ms BLE interval) and 10,000+ rapid HID frames + repeated WS takeovers with stable `freeHeap` in both AP and STA modes.
- [ ] **AC-7 (OTA & Rollback):** Valid `firmware.bin` flashes over Wi-Fi preserving NVS & BLE bond; `factory.bin` is rejected (`400`); mid-upload cancel recovers cleanly; forced pre-10 s crash rolls back automatically.
- [ ] **AC-8 (BOOT Button):** Short press re-advertises; 3 s hold cancels; 5 s hold factory-resets Wi-Fi & BLE bonds.
