#include "hid_state.h"

namespace hidcore {

namespace {

int8_t clamp127(int32_t value) {
    if (value > 127) {
        return 127;
    }
    if (value < -127) {
        return -127;
    }
    return static_cast<int8_t>(value);
}

bool isValidKeycode(uint8_t keycode) {
    return keycode >= 0x04 && keycode <= 0xDF;
}

}  // namespace

bool decodeBinaryFrame(const uint8_t* data, size_t len, HidEvent& out) {
    if (data == nullptr || len == 0) {
        return false;
    }

    HidEvent decoded{};
    switch (data[0]) {
        case static_cast<uint8_t>(HidEventType::KeyDown):
            if (len != 3) {
                return false;
            }
            decoded.type = HidEventType::KeyDown;
            decoded.keycode = data[1];
            decoded.modifiers = data[2];
            break;

        case static_cast<uint8_t>(HidEventType::KeyUp):
            if (len != 3) {
                return false;
            }
            decoded.type = HidEventType::KeyUp;
            decoded.keycode = data[1];
            decoded.modifiers = data[2];
            break;

        case static_cast<uint8_t>(HidEventType::MouseMove):
            if (len != 4) {
                return false;
            }
            decoded.type = HidEventType::MouseMove;
            decoded.dx = static_cast<int8_t>(data[1]);
            decoded.dy = static_cast<int8_t>(data[2]);
            decoded.wheel = static_cast<int8_t>(data[3]);
            break;

        case static_cast<uint8_t>(HidEventType::MouseButtons):
            if (len != 2) {
                return false;
            }
            decoded.type = HidEventType::MouseButtons;
            decoded.buttons = static_cast<uint8_t>(data[1] & 0x07u);
            break;

        case static_cast<uint8_t>(HidEventType::ReleaseAll):
            if (len != 1) {
                return false;
            }
            decoded.type = HidEventType::ReleaseAll;
            break;

        case static_cast<uint8_t>(HidEventType::Ping):
            if (len != 1) {
                return false;
            }
            decoded.type = HidEventType::Ping;
            break;

        default:
            return false;
    }

    out = decoded;
    return true;
}

bool HidState::applyKeyDown(uint8_t keycode, uint8_t modifiers) {
    bool changed = false;
    if (kbd_.modifiers != modifiers) {
        kbd_.modifiers = modifiers;
        changed = true;
    }

    if (!isValidKeycode(keycode)) {
        return changed;
    }

    // Idempotent if already present; otherwise insert into first free slot.
    size_t freeIndex = 6;
    for (size_t i = 0; i < 6; ++i) {
        if (kbd_.keys[i] == keycode) {
            return changed;
        }
        if (kbd_.keys[i] == 0 && freeIndex == 6) {
            freeIndex = i;
        }
    }

    if (freeIndex < 6) {
        kbd_.keys[freeIndex] = keycode;
        changed = true;
    }
    // 7th simultaneous non-modifier key is dropped cleanly (no RollOverError 0x01).
    return changed;
}

bool HidState::applyKeyUp(uint8_t keycode, uint8_t modifiers) {
    bool changed = false;
    if (kbd_.modifiers != modifiers) {
        kbd_.modifiers = modifiers;
        changed = true;
    }

    if (!isValidKeycode(keycode)) {
        return changed;
    }

    for (size_t i = 0; i < 6; ++i) {
        if (kbd_.keys[i] == keycode) {
            for (size_t j = i; j < 5; ++j) {
                kbd_.keys[j] = kbd_.keys[j + 1];
            }
            kbd_.keys[5] = 0;
            changed = true;
            break;
        }
    }

    return changed;
}

bool HidState::applyMouseButtons(uint8_t buttons) {
    const uint8_t masked = static_cast<uint8_t>(buttons & 0x07u);
    if (mouseButtons_ == masked) {
        return false;
    }
    mouseButtons_ = masked;
    return true;
}

bool HidState::releaseAll() {
    bool hadActiveState = (kbd_.modifiers != 0) || (mouseButtons_ != 0);
    for (size_t i = 0; i < 6; ++i) {
        if (kbd_.keys[i] != 0) {
            hadActiveState = true;
            break;
        }
    }

    kbd_ = KeyboardReport{};
    mouseButtons_ = 0;
    return hadActiveState;
}

MouseReport HidState::mouseReport(int8_t dx, int8_t dy, int8_t wheel) const {
    MouseReport rpt{};
    rpt.buttons = mouseButtons_;
    rpt.dx = clamp127(static_cast<int32_t>(dx));
    rpt.dy = clamp127(static_cast<int32_t>(dy));
    rpt.wheel = clamp127(static_cast<int32_t>(wheel));
    return rpt;
}

void MouseDeltaAccumulator::add(int8_t dx, int8_t dy, int8_t wheel) {
    dx_ += static_cast<int32_t>(dx);
    dy_ += static_cast<int32_t>(dy);
    wheel_ += static_cast<int32_t>(wheel);
}

void MouseDeltaAccumulator::reset() {
    dx_ = 0;
    dy_ = 0;
    wheel_ = 0;
}

bool MouseDeltaAccumulator::hasPending() const {
    return dx_ != 0 || dy_ != 0 || wheel_ != 0;
}

bool MouseDeltaAccumulator::popChunk(MouseReport& out, uint8_t buttons) {
    out.buttons = static_cast<uint8_t>(buttons & 0x07u);
    if (!hasPending()) {
        out.dx = 0;
        out.dy = 0;
        out.wheel = 0;
        return false;
    }

    out.dx = clamp127(dx_);
    out.dy = clamp127(dy_);
    out.wheel = clamp127(wheel_);

    dx_ -= static_cast<int32_t>(out.dx);
    dy_ -= static_cast<int32_t>(out.dy);
    wheel_ -= static_cast<int32_t>(out.wheel);
    return true;
}

}  // namespace hidcore
