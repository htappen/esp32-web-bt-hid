# Requirements Specification — `esp32-web-bt-hid`

## 1. Overview

`esp32-web-bt-hid` is a lean, standalone firmware for the **Waveshare ESP32-S3-Zero** that lets you use any **PC or Mac browser** as a live wireless **keyboard and mouse** for an **Android phone** over **Bluetooth Low Energy (BLE) HID**.

### Target User Flow
1. Plug the ESP32-S3-Zero into any USB-C power source (wall adapter, power bank, or PC USB port).
2. Connect your PC/Mac to the ESP32's Wi-Fi access point (`ESP32-HID-XXXX`) and open the captive portal (`http://192.168.4.1`).
3. *(Optional)* In Settings, enter your home Wi-Fi credentials so the ESP32 joins your LAN and becomes reachable at `http://esp32-hid.local` (or its DHCP IP) without disconnecting your computer from the internet.
4. On your Android phone, open Bluetooth settings and pair with `ESP32-HID`.
5. Open the ESP32's web page on your PC or Mac, click the capture surface, and type or move the mouse—input streams in real time to the phone.

---

## 2. Target Hardware & Constraints

| Attribute | Specification |
|---|---|
| Board | Waveshare **ESP32-S3-Zero** |
| SoC | ESP32-S3FH4R2 (Dual-core Xtensa LX7 @ 240 MHz) |
| Memory | 4 MB Flash, 2 MB Quad PSRAM |
| Radio | 2.4 GHz Wi-Fi (802.11 b/g/n) + **Bluetooth 5.0 LE** *(BLE only; no Classic Bluetooth)* |
| USB | Single USB-C port (native USB Serial/JTAG on GPIO19/20) |
| Onboard LED | 1× WS2812 RGB LED on **GPIO21** |
| Onboard Buttons | **BOOT** button on **GPIO0**, **RST** button |

**Hardware constraints:**
- **Single 2.4 GHz radio** shared by Wi-Fi and BLE; firmware must enable Wi-Fi/BLE coexistence and minimize radio contention.
- **USB-C port must remain in USB Serial/JTAG (CDC) mode** (not TinyUSB HID) so flashing and serial logging work reliably over the single port.
- **4 MB flash budget** must accommodate dual OTA firmware slots plus NVS without requiring a separate LittleFS/SPIFFS upload step.

---

## 3. Functional Requirements

### FR-1: Wi-Fi Provisioning, Fallback & Discovery
- **FR-1.1 First-Boot AP Mode:** When no Wi-Fi credentials are stored in NVS, the device boots into SoftAP mode with SSID `ESP32-HID-XXXX` (last 4 uppercase hex digits of the device MAC) and IP `192.168.4.1`.
- **FR-1.2 Captive Portal:** In AP mode, a DNS server redirects all domains to `192.168.4.1` and handles standard OS captive-portal probes (`/generate_204`, `/hotspot-detect.html`, `/ncsi.txt`, `/connecttest.txt`) so the browser opens the control UI directly.
- **FR-1.3 AP-Only Operation:** The device must be 100% usable for live keyboard/mouse control while in AP mode—configuring home Wi-Fi (STA) is strictly optional.
- **FR-1.4 Optional Home Wi-Fi (STA Mode):** Users can scan nearby 2.4 GHz networks (or enter an SSID manually) and save credentials to NVS via `/settings`. On reboot, the device connects to the saved network and serves the web UI over the LAN.
- **FR-1.5 mDNS Discovery:** In STA mode, the device advertises `esp32-hid.local` via mDNS (in addition to its DHCP IP).
- **FR-1.6 Automatic AP Fallback:** If saved STA Wi-Fi fails to connect within **15 seconds** at boot, the device automatically falls back to AP mode so the user is never locked out.
- **FR-1.7 Reconnect Resilience:** After successfully connecting to STA Wi-Fi, transient router drops automatically trigger Wi-Fi reconnection (`auto-reconnect`).

### FR-2: Bluetooth LE HID (Android-First)
- **FR-2.1 Composite BLE HID Device:** Advertise as a single HOGP-compliant BLE HID composite device exposing:
  - **Keyboard** (Report ID 1: 8-bit modifier mask, reserved byte, 6-key rollover array; Boot Keyboard compatible).
  - **Relative Mouse** (Report ID 2: button bitmask for Left/Right/Middle, relative `dx` int8, relative `dy` int8, vertical `wheel` int8).
  - Required GATT services: HID (`0x1812`), Device Information (`0x180A` with PnP ID), Battery (`0x180F`).
- **FR-2.2 Android Pairing Compatibility:** Use **Just Works** bonding with LE Secure Connections (`NO_IO`, bonding enabled, MITM disabled)—do not require a static passkey, which Android BLE HID does not reliably support.
- **FR-2.3 Single-Host Bond Policy:**
  - Support one bonded host at a time, persisted in NVS across reboots.
  - Automatically resume advertising after disconnect so the paired phone reconnects seamlessly.
  - Reject or ignore unbonded devices while a bond is active until the user explicitly forgets the bond.
- **FR-2.4 Forget / Re-pair:** Users can clear the stored BLE bond and restart advertising via `/settings` or the physical BOOT button.
- **FR-2.5 Stuck-Key Safety:** Immediately release all held keyboard keys and mouse buttons whenever:
  - The active WebSocket client disconnects.
  - The browser reports window blur, visibility hidden, or pointer-lock release (for held mouse buttons).
  - The BLE connection drops.
  - A new WebSocket client takes over control.

### FR-3: Minimal Web Control UI (`/`)
- **FR-3.1 Minimalist Design:** Single distraction-free page focused strictly on live keyboard and mouse capture. No paste boxes, no macro grids, no virtual on-screen keyboard, no authentication wall.
- **FR-3.2 Compact Status Header:** Displays Wi-Fi mode/IP (or hostname), WebSocket link status, BLE status (`Advertising` / `Connected`), Mac `Cmd → Ctrl` toggle, mouse sensitivity slider, and a link to `/settings`.
- **FR-3.3 Live Keyboard Capture:**
  - Captures real-time `keydown` and `keyup` events using physical key codes (`KeyboardEvent.code`) mapped 1:1 to standard US-QWERTY USB HID Usage IDs (Usage Page `0x07`).
  - Supports all 8 modifier bits (Left/Right Ctrl, Shift, Alt, GUI/Meta), alphanumerics, punctuation, Enter, Tab, Backspace, Delete, Insert, Home, End, PageUp, PageDown, Arrow keys, CapsLock, and F1–F12.
  - Calls `event.preventDefault()` while capture is active to suppress unwanted browser scrolling/shortcuts where permitted by the browser.
- **FR-3.4 Mac `Cmd → Android Ctrl` Remap Toggle:**
  - Optional toggle (persisted in `localStorage`, defaulting to `on` when macOS is detected).
  - When enabled, `MetaLeft`/`MetaRight` (`Cmd`) maps to HID `Left/Right Ctrl` so standard shortcuts (`Cmd+C`, `Cmd+V`, `Cmd+A`, `Cmd+Z`) work naturally on Android.
- **FR-3.5 Mouse Capture (Pointer Lock + Drag Fallback):**
  - **Primary (Pointer Lock):** Clicking the capture surface requests browser Pointer Lock for true 1:1 relative mouse movement (`movementX`/`movementY`), Left/Right/Middle clicks, click-and-drag, and vertical scroll wheel, while simultaneously capturing all live keyboard input.
  - **Fallback (Drag Touchpad):** When Pointer Lock is not active (or unsupported), dragging inside the capture surface sends relative mouse motion, clicking/tapping sends mouse buttons, and wheel/two-finger gestures send vertical scroll.
  - **Sensitivity:** Client-side mouse sensitivity multiplier persisted in `localStorage`.
- **FR-3.6 Escape Key Handling:** Because browsers reserve `Esc` to exit Pointer Lock, provide a documented chord (`Shift+Esc`) to transmit an actual HID `Escape` (Android Back) while Pointer Lock stays engaged, and send plain `Esc` normally when keyboard capture is active without Pointer Lock.
- **FR-3.7 Single Active Controller:** If a second browser tab connects to the WebSocket, the firmware cleanly releases any held keys/buttons from the previous session and transfers control to the newest connection (notifying the replaced tab).

### FR-4: Settings & Maintenance Page (`/settings`)
- **FR-4.1 Wi-Fi Management:** View current mode/SSID/IP/RSSI, trigger 2.4 GHz Wi-Fi scan, enter SSID & password, Save & Reboot, or Forget Saved Wi-Fi (return to AP mode).
- **FR-4.2 Bluetooth Management:** View BLE status (Advertising / Connected / Bonded peer address), configure BLE advertised device name (default `ESP32-HID`, persisted in NVS), trigger Re-advertise, or Forget BLE Bond.
- **FR-4.3 Web OTA Firmware Update:** Upload a compiled `firmware.bin` directly over HTTP (`POST /api/ota`) with a live upload progress indicator, partition verification, automatic reboot into the new slot, and ESP-IDF/Arduino OTA rollback safety.
- **FR-4.4 System Controls:** Show firmware version, free heap RAM, uptime, Reboot button, and Factory Reset button (erases Wi-Fi, BLE bond, and settings).

### FR-5: Onboard Hardware Controls & LED Feedback
- **FR-5.1 WS2812 RGB LED (GPIO21)** *(capped at ~15–20% brightness so it isn't blinding)*:

| State | LED Pattern |
|---|---|
| Booting / Connecting to saved STA Wi-Fi | Blinking Amber |
| AP Mode active, BLE advertising (unconnected) | Solid Blue |
| STA Wi-Fi connected, BLE advertising (unconnected) | Pulsing Cyan |
| Wi-Fi ready (AP or STA) + BLE connected to phone | Solid Green |
| OTA update in progress | Blinking Purple |
| BOOT button held for factory reset / Error | Fast Blinking Red |

- **FR-5.2 BOOT Button (GPIO0)** *(evaluated after boot to avoid interfering with ROM download strapping)*:
  - **Short press (50 ms – 2 s):** Disconnect active BLE link (if any) and restart BLE advertising.
  - **Long hold (≥ 5 s):** Release all HID state, erase NVS (Wi-Fi credentials, settings, and BLE bonds), blink LED red, and reboot into first-boot AP mode.

### FR-6: Build, Packaging & Distribution
- **FR-6.1 PlatformIO Build:** Reproducible PlatformIO project targeting the Waveshare ESP32-S3-Zero using Arduino-ESP32 (3.x via `pioarduino`) + `NimBLE-Arduino` 2.x.
- **FR-6.2 Single-Binary Embedded Web UI:** Frontend HTML/CSS/JS is minified, gzipped, and compiled into a C header inside the firmware binary—no separate filesystem flashing step.
- **FR-6.3 GitHub Actions CI & Releases:**
  - Automatically builds firmware on every push and pull request.
  - On tagged releases, attaches both `firmware.bin` (for Web OTA via `/settings`) and a merged `esp32-web-bt-hid-factory.bin` (for initial USB flashing).
  - Publishes an **ESP Web Tools** browser flasher page via GitHub Pages (`https://htappen.github.io/esp32-web-bt-hid/`) so users can perform initial USB-C flashing from Chrome/Edge without installing PlatformIO.

---

## 4. Non-Functional Requirements

- **NFR-1 Latency:** End-to-end keystroke and mouse latency ≤ 30 ms on a local Wi-Fi network (binary WebSocket framing, ~60 Hz mouse movement coalescing, low BLE connection interval 7.5–15 ms).
- **NFR-2 Stability & Memory:** Zero dynamic-allocation leaks in the hot HID path; stable operation over multi-hour sessions with Wi-Fi + BLE coexistence active.
- **NFR-3 Flash Footprint:** Compiled firmware binary ≤ 1.5 MB so it fits comfortably inside dual ~1.9 MB OTA slots on 4 MB flash.
- **NFR-4 Cross-Browser Support:** Works on modern Chrome, Edge, Safari, and Firefox on macOS and Windows.
- **NFR-5 Trust Boundary (Zero Auth):** By design, the web UI and WebSocket endpoints have no authentication. Documentation must prominently state that the device is intended for trusted private networks only.

---

## 5. Explicit Non-Goals (Out of Scope for v1)

- No USB HID output mode (USB-C stays Serial/JTAG for power & flashing).
- No paste/text-typing box, canned macros, DuckyScript, or mouse jiggler.
- No on-screen virtual keyboard or dedicated Android media/navigation button bar.
- No login/PIN/TLS encryption on the web UI.
- No multi-host BLE slot switching (single bonded phone at a time).
- No ESPHome, Home Assistant, MQTT, or IR integration.
- No non-US firmware keymap tables (raw US-QWERTY `event.code` scancodes; Android handles OS keyboard layout).

---

## 6. Acceptance Criteria

1. Flashing the factory binary to an ESP32-S3-Zero via USB-C (PlatformIO or ESP Web Tools) boots into `ESP32-HID-XXXX` AP mode with solid blue LED.
2. Connecting from a PC or Mac opens the web UI at `http://192.168.4.1` (captive portal or direct navigation) and allows immediate typing and mouse movement once paired—without configuring home Wi-Fi.
3. Pairing an Android phone via Bluetooth Settings succeeds with "Just Works" (no PIN prompt), turns the LED solid green, and survives ESP32 power cycles via saved NVS bond.
4. Saving home Wi-Fi credentials on `/settings` connects the ESP32 to the LAN, makes it reachable at `http://esp32-hid.local` and its DHCP IP, and falls back to AP mode within 15 seconds if the router is unavailable.
5. Clicking the capture surface enables Pointer Lock: typing (including Shift/Ctrl/Alt/Arrows/Mac Cmd→Ctrl) and moving/clicking/scrolling the mouse control the Android phone smoothly with no stuck keys on tab close or disconnect.
6. Dragging without Pointer Lock works as a touchpad fallback.
7. Uploading a newly built `firmware.bin` via `/settings` OTA updates the device over Wi-Fi and reboots cleanly without losing saved Wi-Fi or BLE bond data.
8. Holding the BOOT button for 5 seconds wipes Wi-Fi credentials and BLE bonds and reboots cleanly into AP mode.
