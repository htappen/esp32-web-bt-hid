#pragma once

#include <cstddef>
#include <cstdint>

namespace hidcore {

enum class HidEventType : uint8_t {
    KeyDown = 0x01,
    KeyUp = 0x02,
    MouseMove = 0x03,
    MouseButtons = 0x04,
    ReleaseAll = 0x05,
    Ping = 0x06
};

struct HidEvent {
    HidEventType type;
    uint8_t keycode;
    uint8_t modifiers;
    uint8_t buttons;
    int8_t dx;
    int8_t dy;
    int8_t wheel;
    uint8_t reserved;
};

static_assert(sizeof(HidEvent) == 8, "HidEvent must be 8 bytes");

struct KeyboardReport {
    uint8_t modifiers{0};
    uint8_t reserved{0};
    uint8_t keys[6]{0, 0, 0, 0, 0, 0};
};

static_assert(sizeof(KeyboardReport) == 8, "KeyboardReport must be 8 bytes");

struct MouseReport {
    uint8_t buttons{0};
    int8_t dx{0};
    int8_t dy{0};
    int8_t wheel{0};
};

static_assert(sizeof(MouseReport) == 4, "MouseReport must be 4 bytes");

bool decodeBinaryFrame(const uint8_t* data, size_t len, HidEvent& out);

class HidState {
public:
    bool applyKeyDown(uint8_t keycode, uint8_t modifiers);
    bool applyKeyUp(uint8_t keycode, uint8_t modifiers);
    bool applyMouseButtons(uint8_t buttons);
    bool releaseAll();

    const KeyboardReport& keyboardReport() const { return kbd_; }
    uint8_t mouseButtons() const { return mouseButtons_; }
    MouseReport mouseReport(int8_t dx = 0, int8_t dy = 0, int8_t wheel = 0) const;

private:
    KeyboardReport kbd_{};
    uint8_t mouseButtons_{0};
};

class MouseDeltaAccumulator {
public:
    void add(int8_t dx, int8_t dy, int8_t wheel);
    void reset();
    bool hasPending() const;
    bool popChunk(MouseReport& out, uint8_t buttons);

    int32_t pendingDx() const { return dx_; }
    int32_t pendingDy() const { return dy_; }
    int32_t pendingWheel() const { return wheel_; }

private:
    int32_t dx_{0};
    int32_t dy_{0};
    int32_t wheel_{0};
};

}  // namespace hidcore
