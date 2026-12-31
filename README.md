# esp32-web-bt-hid

Use any **PC or Mac browser** as a live wireless **keyboard and mouse** for an **Android phone** via a **Waveshare ESP32-S3-Zero**.

## How It Works

1. Power the **ESP32-S3-Zero** from any USB-C port (wall adapter, power bank, or computer).
2. Connect to its Wi-Fi Access Point (`ESP32-HID-XXXX`, `http://192.168.4.1`) — or optionally save your home Wi-Fi credentials in `/settings` to reach it at `http://esp32-hid.local`.
3. Pair your Android phone via Bluetooth settings to `ESP32-HID` (BLE HID Keyboard + Mouse, "Just Works" pairing).
4. Open the web page on your PC or Mac, click the capture surface, and type or move your mouse directly into your phone.

> **Security Notice:** By design, the web interface has no authentication for zero-friction local use. Only connect the device to trusted private networks.

## Project Documentation

- [Requirements Specification](docs/requirements.md)
- [Architecture & Design](docs/design.md)
- [Implementation Plan](docs/implementation-plan.md)

## Status

Planning & design complete. Firmware and web UI implementation next (see [Implementation Plan](docs/implementation-plan.md)).
