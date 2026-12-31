#pragma once

#include <cstdint>

#include "led_priority.h"

namespace hidcore {

struct RgbColor {
    uint8_t r{0};
    uint8_t g{0};
    uint8_t b{0};

    bool operator==(const RgbColor& other) const {
        return r == other.r && g == other.g && b == other.b;
    }

    bool operator!=(const RgbColor& other) const {
        return !(*this == other);
    }
};

RgbColor renderLedPattern(LedState state, uint32_t nowMs, uint8_t maxBrightness);

}  // namespace hidcore
