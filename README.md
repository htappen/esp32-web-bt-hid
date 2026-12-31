# esp32-web-bt-hid

Use any **PC or Mac browser** as a live wireless **keyboard and mouse** for an **Android phone** over **Bluetooth Low Energy (BLE) HID**, powered by a **Waveshare ESP32-S3-Zero**.

> **Security Notice:** By design, the web UI and WebSocket endpoints have **no authentication or TLS encryption** for zero-friction local use. Connect this device only to **trusted private networks**.

---

## How It Works

1. Plug the **ESP32-S3-Zero** into any USB-C power source (wall adapter, power bank, or PC USB port).
2. Connect your PC or Mac to the ESP32's SoftAP Wi-Fi (`ESP32-HID-XXXX`) and open **`http://192.168.4.1`**.
   - *(Optional)* In `/settings`, save your home Wi-Fi credentials so the device joins your LAN at **`http://esp32-hid.local`** (with automatic 15 s fallback to AP mode if the router is unreachable).
3. On your Android phone, open Bluetooth settings and pair with **`ESP32-HID`** ("Just Works" pairing — no PIN prompt).
4. Click the capture surface in your browser and type or move the mouse directly into your phone.

---

## Hardware

| Component | Specification |
|---|---|
| Board | **Waveshare ESP32-S3-Zero** (`waveshare_esp32_s3_zero`) |
| SoC | ESP32-S3FH4R2 (Dual-core Xtensa LX7 @ 240 MHz, 4 MB Flash) |
| Wireless | 2.4 GHz Wi-Fi (AP/STA) + Bluetooth 5.0 LE HID (Keyboard + Relative Mouse) |
| USB | Native USB-C Serial/JTAG (power & flashing; no external USB-UART bridge) |
| Status LED | 1× WS2812 RGB LED on **GPIO21** (Waveshare RGB color order) |
| Button | **BOOT** button on **GPIO0** (+ **RST** button) |

---

## Flashing & Updating

### 1. Browser Web Flasher (Recommended for First Install)

Flash directly from desktop **Google Chrome** or **Microsoft Edge** over USB-C using ESP Web Tools:

- **Web Flasher:** **https://htappen.github.io/esp32-web-bt-hid/**
- If the board is blank or does not appear in the serial port picker, hold **BOOT** (`GPIO0`), plug in **USB-C** (or press **RST** while holding **BOOT**), release **BOOT**, and click **Install**.

### 2. PlatformIO CLI

```bash
# Build firmware (embeds minified/gzipped web UI automatically)
pio run -e esp32-s3-zero

# Flash directly over USB-C
pio run -e esp32-s3-zero -t upload

# Create & validate merged 0x0 factory image (esp32-web-bt-hid-factory.bin)
python3 scripts/merge_bin.py --build-dir .pio/build/esp32-s3-zero --output dist/esp32-web-bt-hid-factory.bin
```

### 3. Wireless Web OTA (`/settings`)

1. Download `firmware.bin` from [GitHub Releases](https://github.com/htappen/esp32-web-bt-hid/releases) (or build it with `pio run -e esp32-s3-zero`).
2. Open **`/settings`** on the device (`http://192.168.4.1/settings` or `http://esp32-hid.local/settings`) and upload **`firmware.bin`** in the **Firmware Update (OTA)** card.
3. **Do not** upload `esp32-web-bt-hid-factory.bin` to Web OTA (the server validates the ESP32-S3 app header and rejects merged factory binaries).

---

## Capture Modes & Shortcuts

| Feature / Shortcut | Behavior |
|---|---|
| **Pointer Lock** (default) | Click the capture surface to lock the cursor for 1:1 relative mouse movement, clicks, drag, and vertical scroll alongside live keyboard input. |
| **Touchpad** mode | Non-locking fallback (and selectable toggle): drag moves cursor, short tap (`< 4 px`) sends Left click, right-click sends Right click, wheel/two-finger gesture scrolls. |
| **`Mac Cmd→Ctrl`** toggle | Maps macOS `Cmd` (`Meta`) to Android `Ctrl` (enabled by default on macOS) and releases chorded keys automatically so `Cmd+C`/`Cmd+V` never stick. |
| **`Ctrl+[`** or **`Alt+Backspace`** | Sends HID **Escape** (Android **Back**) without exiting Pointer Lock (also mapped to Mouse Back button 3). |
| **Plain `Esc`** | Exits Pointer Lock (or sends HID **Escape** when Pointer Lock is not active). |
| **Mouse Speed** | Client-side sensitivity slider (`0.2x – 3.0x`), saved in `localStorage`. |

---

## LED Status Legend (`GPIO21`)

Highest-priority active state wins:

| Priority | State | LED Pattern |
|---|---|---|
| 1 | BOOT button factory-reset hold (`2–5 s`) | Fast Blinking Red (100 ms) |
| 2 | OTA update in progress | Blinking Purple (200 ms) |
| 3 | Fatal / OTA error (5 s indication) | Fast Blinking Red (250 ms) |
| 4 | Booting / Connecting / Reconnecting STA Wi-Fi | Blinking Amber (500 ms) |
| 5 | Wi-Fi ready (AP or STA) + BLE connected | Solid Green |
| 6 | STA Wi-Fi connected, BLE advertising | Pulsing Cyan |
| 7 | AP mode active, BLE advertising | Solid Blue |

---

## BOOT Button Controls (`GPIO0`)

Evaluated only after release post-boot so ROM download strapping is unaffected:

- **Short press (`50 ms – 2 s`):** Disconnects active BLE link (if any) and restarts BLE advertising for the paired phone.
- **Cancelled hold (`2 s – 5 s` release):** Cancels factory reset and restores the normal status LED without erasing anything.
- **Long hold (`≥ 5 s`):** Releases all held HID keys/buttons, erases Wi-Fi credentials, settings, and BLE bonds, and reboots into first-boot AP mode.

---

## Local Development & Testing

```bash
# Native C++ core unit tests (protocol parser, 6KRO FSM, button FSM, LED priority, validation)
pio test -e native -v

# JavaScript frontend protocol & keymap tests
node --test test/web/hid_protocol.test.mjs

# Python build-script & CI-asset unit tests
python3 -m unittest discover -s scripts -p 'test_*.py' -v

# Local mock WebSocket/HTTP server for desktop browser UI testing (no ESP32 required)
node scripts/mock_ws_server.mjs
```

---

## Documentation

- [Requirements Specification](docs/requirements.md)
- [Architecture & Design](docs/design.md)
- [Implementation Plan](docs/implementation-plan.md)
