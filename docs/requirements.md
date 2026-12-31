# Requirements Specification — `esp32-web-bt-hid`

## 1. Overview

`esp32-web-bt-hid` is a lean, standalone firmware for the **Waveshare ESP32-S3-Zero** that lets you use any **PC or Mac browser** as a live wireless **keyboard and mouse** for an **Android phone** over **Bluetooth Low Energy (BLE) HID**.

### Target User Flow
1. Plug the ESP32-S3-Zero into any USB-C power source (wall adapter, power bank, or PC USB port).
2. Connect your PC/Mac to the ESP32's Wi-Fi access point (`ESP32-HID-XXXX`) and open `http://192.168.4.1` (via captive portal or browser).
3. *(Optional)* In `/settings`, enter your home Wi-Fi credentials so the ESP32 joins your LAN and becomes reachable at `http://esp32-hid.local` (or its DHCP IP) without disconnecting your computer from the internet.
4. On your Android phone, open Bluetooth settings and pair with `ESP32-HID`.
5. Open the ESP32's web page on your PC or Mac, engage mouse/keyboard capture, and type or move the mouse—input streams in real time to the phone.

---

## 2. Target Hardware & Constraints

| Attribute | Specification |
|---|---|
| Board | Waveshare **ESP32-S3-Zero** (`waveshare_esp32_s3_zero`) |
| SoC | ESP32-S3FH4R2 (Dual-core Xtensa LX7 @ 240 MHz) |
| Memory | 4 MB Flash, 512 KB internal SRAM (+ 2 MB Quad PSRAM on-chip, disabled by default to avoid SPI-flash cache stalls during OTA) |
| Radio | 2.4 GHz Wi-Fi (802.11 b/g/n) + **Bluetooth 5.0 LE** *(BLE only; no Classic Bluetooth)* |
| USB | Single USB-C port (native USB Serial/JTAG on GPIO19/20; no external USB-UART auto-reset chip) |
| Onboard LED | 1× WS2812 RGB LED on **GPIO21** (**RGB** color order on Waveshare boards, configurable) |
| Onboard Buttons | **BOOT** button on **GPIO0**, **RST** button |

**Hardware constraints:**
- **Single 2.4 GHz radio** shared by Wi-Fi and BLE; firmware must configure ESP-IDF software coexistence and tune BLE intervals so both AP and STA modes remain responsive.
- **USB-C port must remain in USB Serial/JTAG (HWCDC) mode** (not TinyUSB HID) with non-blocking TX (`Serial.setTxTimeoutMs(0)`) so wall-adapter power never stalls `loop()` and USB flashing stays reliable.
- **4 MB flash budget** must accommodate dual OTA firmware slots plus NVS without requiring a separate LittleFS/SPIFFS upload step.

---

## 3. Functional Requirements

### FR-1: Wi-Fi Provisioning, Fallback & Discovery
- **FR-1.1 First-Boot AP Mode:** When no Wi-Fi credentials are stored in NVS, the device boots into open SoftAP mode with SSID `ESP32-HID-XXXX` (last 4 uppercase hex digits of the device MAC) and IP `192.168.4.1`.
- **FR-1.2 Captive Portal:** In AP mode, a DNS server redirects all queries to `192.168.4.1` and handles standard OS captive-portal probes (`/generate_204`, `/hotspot-detect.html`, `/ncsi.txt`, `/connecttest.txt`, `/canonical.html`, `/success.txt`, `/fwlink`), returning `204` for `/favicon.ico` and JSON `404` for unknown `/api/*` paths.
- **FR-1.3 AP-Only Operation:** The device must be usable for live keyboard/mouse control while in AP mode—configuring home Wi-Fi (STA) is strictly optional. *(If opened inside a restricted OS captive-portal sheet such as macOS CNA where Pointer Lock is unavailable, the UI automatically falls back to Touchpad mode and hints to open `http://192.168.4.1` in a full browser.)*
- **FR-1.4 Optional Home Wi-Fi (STA Mode):** Users can scan nearby 2.4 GHz networks, enter an SSID manually (including hidden SSIDs), or connect to open networks (empty password) and save credentials to NVS via `/settings`. On reboot, the device connects to the saved network and serves the web UI over the LAN.
- **FR-1.5 mDNS Discovery:** In STA mode, the device advertises `esp32-hid.local` via mDNS (in addition to its DHCP IP).
- **FR-1.6 Automatic AP Fallback:** If saved STA Wi-Fi fails to connect within **15 seconds** at boot, the device automatically falls back to AP mode so the user is never locked out.
- **FR-1.7 Reconnect Resilience:** After successfully connecting to STA Wi-Fi, transient router drops automatically trigger Wi-Fi reconnection (`auto-reconnect`).

### FR-2: Bluetooth LE HID (Android-First)
- **FR-2.1 Composite BLE HID Device:** Advertise as a single HOGP-compliant BLE HID composite device (Report Protocol, standard 8-byte 6KRO Keyboard layout + Relative Mouse) exposing:
  - **Keyboard** (Report ID 1: 8-bit modifier mask, reserved byte, 6-key rollover array; plus 1-byte LED output report).
  - **Relative Mouse** (Report ID 2: button bitmask for Left/Right/Middle, relative `dx` int8, relative `dy` int8, vertical `wheel` int8).
  - Required GATT services: HID (`0x1812`), Device Information (`0x180A` with PnP ID), Battery (`0x180F`).
- **FR-2.2 Android Pairing Compatibility:** Use **Just Works** bonding with LE Secure Connections (`NO_IO`, bonding enabled, MITM disabled) and IRK distribution so Android's rotated Resolvable Private Addresses (RPAs) reconnect reliably across reboots. Do not require a static passkey.
- **FR-2.3 Single-Host Bond Policy:**
  - Support one bonded host at a time, persisted in NVS across reboots.
  - Automatically resume advertising after disconnect so the paired phone reconnects seamlessly.
  - Enforce single-host exclusivity via NimBLE Filter Accept List (whitelist) + resolved identity-address verification + unauthenticated connection timeout (10 s) so unbonded devices cannot hijack, evict, or squat on the BLE connection.
- **FR-2.4 Forget / Re-pair:** Users can clear the stored BLE bond (without wiping Wi-Fi credentials) via `/settings` → **Forget BLE Bond**, or wipe both Wi-Fi and BLE bonds via a 5-second hold on the physical BOOT button (or `/settings` → Factory Reset).
- **FR-2.5 Stuck-Key Safety:** Immediately release all held keyboard keys and mouse buttons whenever:
  - The active WebSocket client disconnects or misses server keepalive timeout (4 s).
  - The browser reports window blur, visibility hidden, or pointer-lock release (for held mouse buttons).
  - A macOS `Meta` (`Cmd`) chord completes (compensating for macOS's missing `keyup` events).
  - The BLE connection drops, a new WebSocket client takes over, or an OTA update begins.

### FR-3: Minimal Web Control UI (`/`)
- **FR-3.1 Minimalist Design:** Single distraction-free page focused strictly on live keyboard and mouse capture. No paste boxes, no macro grids, no virtual on-screen keyboard, no authentication wall.
- **FR-3.2 Compact Status Header:** Displays Wi-Fi mode/IP (and `esp32-hid.local` in STA mode), WebSocket link status, BLE status (`Advertising` / `Connected`), capture mode toggle (`Pointer Lock` / `Touchpad`), Mac `Cmd → Ctrl` toggle, mouse sensitivity slider (`0.2x – 3.0x`), and a link to `/settings`.
- **FR-3.3 Live Keyboard Capture:**
  - Captures real-time `keydown` and `keyup` events using physical key codes (`KeyboardEvent.code`) mapped 1:1 to standard US-QWERTY USB HID Usage IDs (Usage Page `0x07`).
  - Supports all 8 modifier bits (Left/Right Ctrl, Shift, Alt, GUI/Meta), alphanumerics, punctuation, Enter, Tab, Backspace, Delete, Insert, Home, End, PageUp, PageDown, Arrow keys, CapsLock, and F1–F12.
  - Ignores IME composition events (`isComposing`) and header control focus so toolbar widgets don't steal typing.
- **FR-3.4 Mac `Cmd → Android Ctrl` Remap Toggle:**
  - Optional toggle (persisted in `localStorage`, defaulting to `on` when macOS is detected).
  - When enabled, `MetaLeft`/`MetaRight` (`Cmd`) maps to HID `Left/Right Ctrl` and compensates for macOS browsers swallowing `keyup` events during `Cmd+<key>` chords so keys never stick.
- **FR-3.5 Mouse Capture (Pointer Lock + Drag-Touchpad Mode):**
  - **Pointer Lock Mode (Default):** Clicking the capture surface (in Pointer Lock mode) locks the cursor for true 1:1 relative mouse movement (`movementX`/`movementY`), Left/Right/Middle clicks, click-and-drag, and normalized vertical scroll wheel, while simultaneously capturing live keyboard input.
  - **Touchpad Fallback Mode:** Explicit toggle (and automatic fallback when Pointer Lock is unsupported or rejected) where dragging inside the capture surface moves the cursor, short taps (< 4 px travel) send Left click, right-click sends Right click, and wheel/two-finger gestures send normalized vertical scroll without locking the cursor.
  - **Sensitivity:** Client-side mouse sensitivity multiplier (`0.2x – 3.0x`) persisted in `localStorage`.
- **FR-3.6 Escape / Android Back Key Handling:** Because browsers reserve `Esc` to exit Pointer Lock (and Chrome/Edge on Windows/Linux reserve `Shift+Esc` for Task Manager), provide browser-safe chords **`Ctrl+[`** (`Ctrl+BracketLeft`) and **`Alt+Backspace`** (plus Mouse Back button 3 if present) to transmit HID `Escape` (`0x29`, Android Back) while Pointer Lock stays engaged. Plain `Esc` exits Pointer Lock, and sends HID `Escape` directly when unlocked.
- **FR-3.7 Single Active Controller:** If a second browser tab connects to the WebSocket, the firmware cleanly releases any held keys/buttons from the previous session, notifies the displaced tab (`taken_over`), and transfers control to the newest connection.

### FR-4: Settings & Maintenance Page (`/settings`)
- **FR-4.1 Wi-Fi Management:** View current mode/SSID/IP/RSSI, trigger non-blocking 2.4 GHz Wi-Fi scan (with brief notice when live-scanning in AP mode), select a scanned SSID or enter one manually (open or WPA/WPA2/WPA3), Save & Reboot, or Forget Saved Wi-Fi.
- **FR-4.2 Bluetooth Management:** View BLE status (Advertising / Connected / Bonded peer identity address), configure BLE advertised device name (1–24 printable ASCII chars, default `ESP32-HID`, persisted in NVS), trigger Re-advertise (reconnects paired host), or Forget BLE Bond (allows pairing a new phone).
- **FR-4.3 Web OTA Firmware Update:** Upload a compiled `firmware.bin` directly over HTTP (`POST /api/ota`) with a live progress bar, ESP32-S3 app-image header validation (rejecting merged factory binaries and wrong chips), concurrent-upload protection, clean abort on disconnect, automatic reboot into the new slot, and verified OTA rollback protection if the new firmware fails to stabilize.
- **FR-4.4 System Controls:** Show firmware version, free heap RAM, uptime, Reboot button, and Factory Reset button (with confirmation prompt; erases Wi-Fi, BLE bond, and settings).

### FR-5: Onboard Hardware Controls & LED Feedback
- **FR-5.1 WS2812 RGB LED (GPIO21)** *(capped at ~15% brightness, RGB color order; highest-priority state wins)*:

| Priority | State | LED Pattern |
|---|---|---|
| 1 (Highest) | BOOT button factory-reset hold (`2–5 s`) | Fast Blinking Red (100 ms) |
| 2 | OTA update in progress | Blinking Purple (200 ms) |
| 3 | Fatal / OTA error (brief 5 s indication) | Fast Blinking Red (250 ms) |
| 4 | Booting / Connecting / Reconnecting STA Wi-Fi | Blinking Amber (500 ms) |
| 5 | Wi-Fi ready (AP or STA) + BLE connected | Solid Green |
| 6 | STA Wi-Fi connected, BLE advertising | Pulsing Cyan |
| 7 (Lowest) | AP Mode active, BLE advertising | Solid Blue |

- **FR-5.2 BOOT Button (GPIO0)** *(evaluated only after released post-boot to avoid interfering with ROM download strapping)*:
  - **Short press (`50 ms – 2 s`):** Disconnect active BLE link (if any) and restart BLE advertising (for reconnecting the paired phone).
  - **Cancelled hold (`2 s – 5 s` release):** Cancels factory reset and restores the normal status LED with no action.
  - **Long hold (`≥ 5 s`):** Release all HID state, erase NVS (Wi-Fi credentials, settings) and BLE bonds, and reboot into first-boot AP mode.

### FR-6: Build, Packaging & Distribution
- **FR-6.1 PlatformIO Build:** Reproducible PlatformIO project targeting `waveshare_esp32_s3_zero` using pinned `pioarduino` (Arduino-ESP32 3.x) + `NimBLE-Arduino` `>= 2.2.3`.
- **FR-6.2 Single-Binary Embedded Web UI:** Frontend HTML/CSS/JS is minified, gzipped, and compiled into a C header inside the firmware binary—no separate filesystem flashing step.
- **FR-6.3 GitHub Actions CI & Releases:**
  - Automatically runs native C++ unit tests, JS frontend unit tests, PlatformIO ESP32-S3 firmware compile, flash-budget checks, and merged factory binary validation on every push and pull request.
  - On tagged releases (`v*`), injects `FW_VERSION` from the tag, attaches `firmware.bin` (for Web OTA via `/settings`) and `esp32-web-bt-hid-factory.bin` (merged `0x0` image for initial USB flashing), and publishes an **ESP Web Tools** browser flasher page via GitHub Pages (`https://htappen.github.io/esp32-web-bt-hid/`).

---

## 4. Non-Functional Requirements

- **NFR-1 Latency:** End-to-end keystroke and mouse latency ≤ 30 ms on a local Wi-Fi network (binary WebSocket framing, ~60 Hz mouse coalescing, 11.25–15 ms BLE connection interval).
- **NFR-2 Stability & Memory:** Zero heap leaks in the hot HID path; stable operation over multi-hour sessions with Wi-Fi (AP and STA) + BLE coexistence active.
- **NFR-3 Flash & Asset Budgets:** Compiled firmware binary **≤ 1.5 MB (`1,572,864` bytes)** (leaving ≥ 400 KB headroom in each 1.94 MB OTA slot); combined gzipped embedded web UI **≤ 12 KB**.
- **NFR-4 Cross-Browser Support:** Works on modern Chrome, Edge, Safari, and Firefox on macOS and Windows.
- **NFR-5 Trust Boundary (Zero Auth):** By design, the web UI and WebSocket endpoints have no authentication. Documentation must prominently state that the device is intended for trusted private networks only.

---

## 5. Explicit Non-Goals (Out of Scope for v1)

- No USB HID output mode (USB-C stays HWCDC Serial/JTAG for power & flashing).
- No BLE Boot Protocol mode (Android exclusively uses HOGP Report Protocol).
- No paste/text-typing box, canned macros, DuckyScript, or mouse jiggler.
- No on-screen virtual keyboard or dedicated Android media/navigation button bar.
- No login/PIN/TLS encryption on the web UI.
- No multi-host BLE slot switching (single bonded phone at a time).
- No ESPHome, Home Assistant, MQTT, or IR integration.
- No non-US firmware keymap tables (raw US-QWERTY `event.code` scancodes; Android handles OS keyboard layout).

---

## 6. Acceptance Criteria

1. Flashing `esp32-web-bt-hid-factory.bin` to an ESP32-S3-Zero via USB-C (PlatformIO or ESP Web Tools) boots into `ESP32-HID-XXXX` AP mode with solid blue LED (correct RGB color order).
2. Connecting from a PC or Mac opens the web UI at `http://192.168.4.1` and allows live typing and mouse movement in AP mode without ever configuring home Wi-Fi.
3. Pairing an Android phone via Bluetooth Settings succeeds with "Just Works" (no PIN prompt), turns the LED solid green, survives ESP32 power cycles via saved NVS bond + IRK resolution, rejects a second unbonded phone, and allows re-pairing after `/settings` → Forget BLE Bond.
4. Saving home Wi-Fi credentials on `/settings` connects the ESP32 in STA mode (`http://esp32-hid.local` and DHCP IP), and falls back to AP mode within 15 seconds if the router is unavailable.
5. In Pointer Lock mode, live typing (including `Mac Cmd → Ctrl` without stuck keys, and `Ctrl+[` / `Alt+Backspace` for Android Back) and 1:1 mouse movement/clicks/normalized scroll control the Android phone cleanly with no stuck keys on blur, tab close, or Wi-Fi drop.
6. Touchpad mode works cleanly without Pointer Lock (drag moves cursor, short tap clicks, no accidental Pointer Lock).
7. Uploading a newly built `firmware.bin` via `/settings` OTA updates the device over Wi-Fi while rejecting a merged factory binary, preserves saved Wi-Fi and BLE bond data, and automatically rolls back if an unverified OTA image crashes before stabilization.
8. Holding the BOOT button for 5 seconds wipes Wi-Fi credentials and BLE bonds and reboots cleanly into AP mode (releasing at 2–5 s cancels cleanly).
