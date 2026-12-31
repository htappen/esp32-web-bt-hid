#include "led_priority.h"

namespace hidcore {

LedState resolveLedState(const LedInputs& in) {
    if (in.factoryResetHold) {
        return LedState::FactoryResetHold;
    }
    if (in.otaInProgress) {
        return LedState::OtaInProgress;
    }
    if (in.errorActive) {
        return LedState::Error;
    }
    if (in.staConnecting) {
        return LedState::StaConnecting;
    }
    if (in.bleConnected) {
        return LedState::BleConnected;
    }
    if (in.staConnected) {
        return LedState::StaAdvertising;
    }
    return LedState::ApAdvertising;
}

}  // namespace hidcore
