#pragma once

#include <Arduino.h>

#include <cstdint>

#include "button_fsm.h"
#include "config.h"
#include "led_priority.h"
#include "led_render.h"

class HardwareUI {
public:
    void begin();

    void triggerError(uint32_t nowMs, uint32_t durationMs = 5000);
    bool isErrorActive(uint32_t nowMs) const;

    hidcore::ButtonAction loop(uint32_t nowMs, hidcore::LedInputs inputs);

private:
    hidcore::ButtonFsm buttonFsm_{false};
    hidcore::RgbColor lastColor_{0, 0, 0};
    bool ledInitialized_{false};

    mutable portMUX_TYPE errorMux_ = portMUX_INITIALIZER_UNLOCKED;
    mutable bool errorArmed_{false};
    uint32_t errorUntilMs_{0};
};
