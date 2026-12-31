#include "hardware_ui.h"

void HardwareUI::begin() {
    pinMode(PIN_BOOT_BTN, INPUT_PULLUP);
    const bool initiallyPressed = (digitalRead(PIN_BOOT_BTN) == LOW);
    buttonFsm_ = hidcore::ButtonFsm(initiallyPressed);

    lastColor_ = hidcore::RgbColor{0, 0, 0};
    ledInitialized_ = true;
    rgbLedWriteOrdered(PIN_RGB_LED, LED_COLOR_ORDER, 0, 0, 0);
}

void HardwareUI::triggerError(uint32_t nowMs, uint32_t durationMs) {
    if (durationMs == 0) {
        portENTER_CRITICAL(&errorMux_);
        errorArmed_ = false;
        portEXIT_CRITICAL(&errorMux_);
        return;
    }

    if (durationMs > 0x7FFFFFFFu) {
        durationMs = 0x7FFFFFFFu;
    }

    const uint32_t newUntil = nowMs + durationMs;

    portENTER_CRITICAL(&errorMux_);
    if (!errorArmed_ ||
        static_cast<int32_t>(errorUntilMs_ - nowMs) <= 0 ||
        static_cast<int32_t>(newUntil - errorUntilMs_) > 0) {
        errorUntilMs_ = newUntil;
    }
    errorArmed_ = true;
    portEXIT_CRITICAL(&errorMux_);
}

bool HardwareUI::isErrorActive(uint32_t nowMs) const {
    bool active = false;

    portENTER_CRITICAL(&errorMux_);
    if (errorArmed_) {
        if (static_cast<int32_t>(errorUntilMs_ - nowMs) > 0) {
            active = true;
        } else {
            errorArmed_ = false;
        }
    }
    portEXIT_CRITICAL(&errorMux_);

    return active;
}

hidcore::ButtonAction HardwareUI::loop(uint32_t nowMs, hidcore::LedInputs inputs) {
    const bool pressed = (digitalRead(PIN_BOOT_BTN) == LOW);
    const hidcore::ButtonAction action = buttonFsm_.update(pressed, nowMs);

    inputs.factoryResetHold = buttonFsm_.isResetWarningActive();
    inputs.errorActive = inputs.errorActive || isErrorActive(nowMs);

    const hidcore::LedState state = hidcore::resolveLedState(inputs);
    const hidcore::RgbColor color =
        hidcore::renderLedPattern(state, nowMs, LED_MAX_BRIGHTNESS);

    if (!ledInitialized_ || color != lastColor_) {
        rgbLedWriteOrdered(PIN_RGB_LED, LED_COLOR_ORDER, color.r, color.g, color.b);
        lastColor_ = color;
        ledInitialized_ = true;
    }

    return action;
}
