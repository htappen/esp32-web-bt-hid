#include "button_fsm.h"

namespace hidcore {

ButtonFsm::ButtonFsm(bool initiallyPressed)
    : debouncedPressed_(initiallyPressed),
      lastRawPressed_(initiallyPressed),
      ignoreUntilRelease_(initiallyPressed) {}

ButtonAction ButtonFsm::update(bool rawPressed, uint32_t nowMs) {
    if (rawPressed != debouncedPressed_) {
        if (rawPressed != lastRawPressed_) {
            lastRawPressed_ = rawPressed;
            rawChangeMs_ = nowMs;
        } else if (static_cast<uint32_t>(nowMs - rawChangeMs_) >= kDebounceMs) {
            debouncedPressed_ = rawPressed;
            if (debouncedPressed_) {
                if (!ignoreUntilRelease_) {
                    pressStartMs_ = rawChangeMs_;
                    factoryResetFired_ = false;
                    resetWarningActive_ = false;
                }
            } else {
                if (ignoreUntilRelease_) {
                    ignoreUntilRelease_ = false;
                    resetWarningActive_ = false;
                } else {
                    resetWarningActive_ = false;
                    const uint32_t heldMs = static_cast<uint32_t>(rawChangeMs_ - pressStartMs_);
                    if (!factoryResetFired_ &&
                        heldMs >= kShortPressMinMs &&
                        heldMs < kResetWarningMs) {
                        return ButtonAction::ReAdvertise;
                    }
                }
            }
        }
    } else {
        lastRawPressed_ = rawPressed;
    }

    if (debouncedPressed_ && !ignoreUntilRelease_ && lastRawPressed_) {
        if (!factoryResetFired_) {
            const uint32_t heldMs = static_cast<uint32_t>(nowMs - pressStartMs_);
            if (heldMs >= kFactoryResetMs) {
                factoryResetFired_ = true;
                resetWarningActive_ = false;
                return ButtonAction::FactoryReset;
            }
            resetWarningActive_ = (heldMs >= kResetWarningMs);
        } else {
            resetWarningActive_ = false;
        }
    } else {
        resetWarningActive_ = false;
    }

    return ButtonAction::None;
}

}  // namespace hidcore
