---
description: Repository workflow, auto-merge policy, hardware invariants, and verification gates for esp32-web-bt-hid.
---

# Repository Agent Guidelines (`esp32-web-bt-hid`)

## Git & Pull Request Workflow

- Develop changes on a short-lived feature branch and open a pull request targeting `main`.
- **Auto-merge authorized:** Once all local tests, firmware build/size gates, and CI checks pass (and any independent review findings are resolved), **merge pull requests directly into `main` and delete the feature branch** (`gh pr merge <num> --merge --delete-branch`) without waiting for manual merge approval—unless the user explicitly asks to leave a PR open for review.
- Avoid squashing stacked PR base branches while child PRs target them; prefer merge commits (`--merge`) or retarget child branches cleanly.

## Engineering & Testing Workflow

- **TDD + Review:** Write unit tests before implementing new logic, and run an independent review pass on non-trivial changes before merging.
- **Keep `lib/hid_core/` pure C++17:** Never include `<Arduino.h>`, FreeRTOS, or ESP-IDF headers in `lib/hid_core/` so `[env:native]` unit tests always compile on the host.
- **Hardware invariants (Waveshare ESP32-S3-Zero):**
  - Keep USB-C in Hardware CDC / Serial-JTAG mode (`ARDUINO_USB_MODE=1`, `ARDUINO_USB_CDC_ON_BOOT=1`, `Serial.setTxTimeoutMs(0)`); never switch to TinyUSB HID.
  - Keep `LED_COLOR_ORDER_RGB` via `rgbLedWriteOrdered()` for GPIO21 WS2812.
  - Keep `extern "C" bool verifyRollbackLater() { return true; }` in `src/main.cpp` and confirm OTA only after the stability window.
  - Call `esp_wifi_set_ps(WIFI_PS_MIN_MODEM)` in STA mode only (never AP-only mode), and keep `WiFi.persistent(false)`.
- **Size budgets:**
  - `firmware.bin` must stay `<= 1,572,864` bytes (1.5 MB).
  - Combined gzipped web UI (`include/web_assets.h`) must stay `<= 12,288` bytes (12 KB).

## Required Verification Before Merging

```bash
python3 -m unittest discover -s scripts -p 'test_*.py' -v
node --test test/web/hid_protocol.test.mjs
pio test -e native -v
pio run -e esp32-s3-zero
python3 scripts/merge_bin.py --build-dir .pio/build/esp32-s3-zero --output /tmp/factory.bin && rm -f /tmp/factory.bin
```
