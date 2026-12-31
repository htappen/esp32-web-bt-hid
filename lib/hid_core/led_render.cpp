#include "led_render.h"

namespace hidcore {

namespace {

bool isBlinkOn(uint32_t nowMs, uint32_t halfPeriodMs) {
    return ((nowMs / halfPeriodMs) & 1u) == 0u;
}

}  // namespace

RgbColor renderLedPattern(LedState state, uint32_t nowMs, uint8_t maxBrightness) {
    if (maxBrightness == 0) {
        return RgbColor{0, 0, 0};
    }

    switch (state) {
        case LedState::FactoryResetHold:
            return isBlinkOn(nowMs, 100u) ? RgbColor{maxBrightness, 0, 0}
                                          : RgbColor{0, 0, 0};

        case LedState::OtaInProgress:
            return isBlinkOn(nowMs, 200u) ? RgbColor{maxBrightness, 0, maxBrightness}
                                          : RgbColor{0, 0, 0};

        case LedState::Error:
            return isBlinkOn(nowMs, 250u) ? RgbColor{maxBrightness, 0, 0}
                                          : RgbColor{0, 0, 0};

        case LedState::StaConnecting: {
            const uint8_t amberGreen = static_cast<uint8_t>(maxBrightness / 2u);
            return isBlinkOn(nowMs, 500u) ? RgbColor{maxBrightness, amberGreen, 0}
                                          : RgbColor{0, 0, 0};
        }

        case LedState::BleConnected:
            return RgbColor{0, maxBrightness, 0};

        case LedState::StaAdvertising: {
            uint8_t minLevel = static_cast<uint8_t>(maxBrightness / 8u);
            if (minLevel == 0) {
                minLevel = 1;
            }
            const uint64_t span = static_cast<uint64_t>(maxBrightness - minLevel);
            const uint32_t phase = nowMs % 2000u;
            const uint64_t t = (phase < 1000u) ? phase : (2000u - phase);
            const uint64_t smooth =
                (3ULL * t * t * 1000ULL - 2ULL * t * t * t) / 1000000ULL;
            const uint8_t level = static_cast<uint8_t>(
                minLevel + (span * smooth + 500ULL) / 1000ULL);
            return RgbColor{0, level, level};
        }

        case LedState::ApAdvertising:
        default:
            return RgbColor{0, 0, maxBrightness};
    }
}

}  // namespace hidcore
