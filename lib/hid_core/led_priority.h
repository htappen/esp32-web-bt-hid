#pragma once

#include <cstdint>

namespace hidcore {

enum class LedState : uint8_t {
    FactoryResetHold,
    OtaInProgress,
    Error,
    StaConnecting,
    BleConnected,
    StaAdvertising,
    ApAdvertising
};

struct LedInputs {
    bool factoryResetHold{false};
    bool otaInProgress{false};
    bool errorActive{false};
    bool staConnecting{false};
    bool bleConnected{false};
    bool staConnected{false};
};

LedState resolveLedState(const LedInputs& in);

}  // namespace hidcore
