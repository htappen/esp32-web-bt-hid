#pragma once

#include <cstdint>

namespace hidcore {

enum class ButtonAction : uint8_t {
    None = 0,
    ReAdvertise = 1,
    FactoryReset = 2
};

class ButtonFsm {
public:
    static constexpr uint32_t kDebounceMs = 40;
    static constexpr uint32_t kShortPressMinMs = 50;
    static constexpr uint32_t kResetWarningMs = 2000;
    static constexpr uint32_t kFactoryResetMs = 5000;

    explicit ButtonFsm(bool initiallyPressed = false);

    ButtonAction update(bool rawPressed, uint32_t nowMs);
    bool isResetWarningActive() const { return resetWarningActive_; }
    bool isDebouncedPressed() const { return debouncedPressed_; }

private:
    bool debouncedPressed_{false};
    bool lastRawPressed_{false};
    bool ignoreUntilRelease_{false};
    bool factoryResetFired_{false};
    bool resetWarningActive_{false};
    uint32_t rawChangeMs_{0};
    uint32_t pressStartMs_{0};
};

}  // namespace hidcore
