#include <unity.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <type_traits>
#include <vector>

#include "button_fsm.h"
#include "hid_state.h"
#include "led_priority.h"
#include "ota_validate.h"
#include "validation.h"

using namespace hidcore;

void setUp(void) {}
void tearDown(void) {}

// --- Compile-time layout guarantees ---
static_assert(sizeof(HidEvent) == 8, "HidEvent must be exactly 8 bytes");
static_assert(std::is_standard_layout<HidEvent>::value, "HidEvent must be standard layout");
static_assert(std::is_trivially_copyable<HidEvent>::value, "HidEvent must be trivially copyable");
static_assert(sizeof(KeyboardReport) == 8, "KeyboardReport must be 8 bytes");
static_assert(sizeof(MouseReport) == 4, "MouseReport must be 4 bytes");

// ============================================================================
// 1. Binary Protocol Decoder Tests
// ============================================================================

void test_decode_valid_frames(void) {
    HidEvent ev{};

    // 0x01 KeyDown
    const uint8_t kd[] = {0x01, 0x04, 0x02};
    TEST_ASSERT_TRUE(decodeBinaryFrame(kd, sizeof(kd), ev));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(HidEventType::KeyDown),
                            static_cast<uint8_t>(ev.type));
    TEST_ASSERT_EQUAL_UINT8(0x04, ev.keycode);
    TEST_ASSERT_EQUAL_UINT8(0x02, ev.modifiers);

    // 0x02 KeyUp
    const uint8_t ku[] = {0x02, 0x29, 0x01};
    TEST_ASSERT_TRUE(decodeBinaryFrame(ku, sizeof(ku), ev));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(HidEventType::KeyUp),
                            static_cast<uint8_t>(ev.type));
    TEST_ASSERT_EQUAL_UINT8(0x29, ev.keycode);
    TEST_ASSERT_EQUAL_UINT8(0x01, ev.modifiers);

    // 0x03 MouseMove (signed int8 values including -128 and 127)
    const uint8_t mm[] = {0x03, 0xFE, 0x7F, 0x80};
    TEST_ASSERT_TRUE(decodeBinaryFrame(mm, sizeof(mm), ev));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(HidEventType::MouseMove),
                            static_cast<uint8_t>(ev.type));
    TEST_ASSERT_EQUAL_INT8(-2, ev.dx);
    TEST_ASSERT_EQUAL_INT8(127, ev.dy);
    TEST_ASSERT_EQUAL_INT8(-128, ev.wheel);

    // 0x04 MouseButtons (must mask to 0x07)
    const uint8_t mb[] = {0x04, 0xFD};
    TEST_ASSERT_TRUE(decodeBinaryFrame(mb, sizeof(mb), ev));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(HidEventType::MouseButtons),
                            static_cast<uint8_t>(ev.type));
    TEST_ASSERT_EQUAL_UINT8(0x05, ev.buttons);

    // 0x05 ReleaseAll
    const uint8_t ra[] = {0x05};
    TEST_ASSERT_TRUE(decodeBinaryFrame(ra, sizeof(ra), ev));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(HidEventType::ReleaseAll),
                            static_cast<uint8_t>(ev.type));

    // 0x06 Ping
    const uint8_t pg[] = {0x06};
    TEST_ASSERT_TRUE(decodeBinaryFrame(pg, sizeof(pg), ev));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(HidEventType::Ping),
                            static_cast<uint8_t>(ev.type));
}

void test_decode_rejects_malformed_frames(void) {
    HidEvent ev{};

    // Null and empty
    TEST_ASSERT_FALSE(decodeBinaryFrame(nullptr, 0, ev));
    TEST_ASSERT_FALSE(decodeBinaryFrame(nullptr, 3, ev));
    const uint8_t dummy[] = {0x01, 0x04, 0x00};
    TEST_ASSERT_FALSE(decodeBinaryFrame(dummy, 0, ev));

    // Truncated frames
    const uint8_t kd_short[] = {0x01, 0x04};
    TEST_ASSERT_FALSE(decodeBinaryFrame(kd_short, sizeof(kd_short), ev));
    const uint8_t ku_short[] = {0x02};
    TEST_ASSERT_FALSE(decodeBinaryFrame(ku_short, sizeof(ku_short), ev));
    const uint8_t mm_short[] = {0x03, 0x01, 0x02};
    TEST_ASSERT_FALSE(decodeBinaryFrame(mm_short, sizeof(mm_short), ev));
    const uint8_t mb_short[] = {0x04};
    TEST_ASSERT_FALSE(decodeBinaryFrame(mb_short, sizeof(mb_short), ev));

    // Overlong frames
    const uint8_t kd_long[] = {0x01, 0x04, 0x00, 0x00};
    TEST_ASSERT_FALSE(decodeBinaryFrame(kd_long, sizeof(kd_long), ev));
    const uint8_t ku_long[] = {0x02, 0x04, 0x00, 0x00};
    TEST_ASSERT_FALSE(decodeBinaryFrame(ku_long, sizeof(ku_long), ev));
    const uint8_t mm_long[] = {0x03, 0x01, 0x02, 0x03, 0x04};
    TEST_ASSERT_FALSE(decodeBinaryFrame(mm_long, sizeof(mm_long), ev));
    const uint8_t mb_long[] = {0x04, 0x01, 0x00};
    TEST_ASSERT_FALSE(decodeBinaryFrame(mb_long, sizeof(mb_long), ev));
    const uint8_t ra_long[] = {0x05, 0x00};
    TEST_ASSERT_FALSE(decodeBinaryFrame(ra_long, sizeof(ra_long), ev));
    const uint8_t pg_long[] = {0x06, 0x00};
    TEST_ASSERT_FALSE(decodeBinaryFrame(pg_long, sizeof(pg_long), ev));

    // Unknown opcodes
    const uint8_t unk0[] = {0x00};
    const uint8_t unk7[] = {0x07};
    const uint8_t unkff[] = {0xFF, 0x01, 0x02};
    TEST_ASSERT_FALSE(decodeBinaryFrame(unk0, sizeof(unk0), ev));
    TEST_ASSERT_FALSE(decodeBinaryFrame(unk7, sizeof(unk7), ev));
    TEST_ASSERT_FALSE(decodeBinaryFrame(unkff, sizeof(unkff), ev));
}

// ============================================================================
// 2. HidState 6KRO & MouseDeltaAccumulator Tests
// ============================================================================

void test_hid_state_keyboard_6kro_and_modifiers(void) {
    HidState state;
    TEST_ASSERT_FALSE(state.releaseAll());

    // Modifier-only keydown (0x00) updates modifiers without adding to keys[6]
    TEST_ASSERT_TRUE(state.applyKeyDown(0x00, 0x01));
    TEST_ASSERT_EQUAL_UINT8(0x01, state.keyboardReport().modifiers);
    TEST_ASSERT_EQUAL_UINT8(0x00, state.keyboardReport().reserved);
    for (int i = 0; i < 6; ++i) {
        TEST_ASSERT_EQUAL_UINT8(0x00, state.keyboardReport().keys[i]);
    }
    // Same modifier-only again -> no change
    TEST_ASSERT_FALSE(state.applyKeyDown(0x00, 0x01));

    // Reject >= 0xE0 and 0x01..0x03 from keys[6] while updating modifiers
    TEST_ASSERT_TRUE(state.applyKeyDown(0xE0, 0x03));
    TEST_ASSERT_EQUAL_UINT8(0x03, state.keyboardReport().modifiers);
    TEST_ASSERT_EQUAL_UINT8(0x00, state.keyboardReport().keys[0]);

    TEST_ASSERT_FALSE(state.applyKeyDown(0xE7, 0x03));
    TEST_ASSERT_EQUAL_UINT8(0x00, state.keyboardReport().keys[0]);

    TEST_ASSERT_FALSE(state.applyKeyDown(0x01, 0x03));
    TEST_ASSERT_FALSE(state.applyKeyDown(0x03, 0x03));
    TEST_ASSERT_EQUAL_UINT8(0x00, state.keyboardReport().keys[0]);

    // Press 6 valid keys: 0x04..0x09
    for (uint8_t k = 0x04; k <= 0x09; ++k) {
        TEST_ASSERT_TRUE(state.applyKeyDown(k, 0x03));
    }
    for (int i = 0; i < 6; ++i) {
        TEST_ASSERT_EQUAL_UINT8(0x04 + i, state.keyboardReport().keys[i]);
    }

    // Duplicate keydown is idempotent
    TEST_ASSERT_FALSE(state.applyKeyDown(0x05, 0x03));
    // Duplicate keydown with modifier change returns true without duplicating key
    TEST_ASSERT_TRUE(state.applyKeyDown(0x05, 0x07));
    TEST_ASSERT_EQUAL_UINT8(0x07, state.keyboardReport().modifiers);

    // 7th simultaneous non-modifier key is dropped cleanly (no 0x01 RollOverError)
    TEST_ASSERT_FALSE(state.applyKeyDown(0x0A, 0x07));
    for (int i = 0; i < 6; ++i) {
        TEST_ASSERT_NOT_EQUAL(0x01, state.keyboardReport().keys[i]);
        TEST_ASSERT_NOT_EQUAL(0x0A, state.keyboardReport().keys[i]);
    }

    // Release middle key 0x06
    TEST_ASSERT_TRUE(state.applyKeyUp(0x06, 0x07));
    // Releasing non-held key with same modifiers returns false
    TEST_ASSERT_FALSE(state.applyKeyUp(0x06, 0x07));

    // Now 0x0A fits into freed slot
    TEST_ASSERT_TRUE(state.applyKeyDown(0x0A, 0x07));
    bool found0A = false;
    for (int i = 0; i < 6; ++i) {
        if (state.keyboardReport().keys[i] == 0x0A) {
            found0A = true;
        }
    }
    TEST_ASSERT_TRUE(found0A);

    // ReleaseAll clears everything and returns true
    TEST_ASSERT_TRUE(state.releaseAll());
    TEST_ASSERT_EQUAL_UINT8(0x00, state.keyboardReport().modifiers);
    for (int i = 0; i < 6; ++i) {
        TEST_ASSERT_EQUAL_UINT8(0x00, state.keyboardReport().keys[i]);
    }
    TEST_ASSERT_FALSE(state.releaseAll());
}

void test_hid_state_mouse_buttons_and_release(void) {
    HidState state;

    TEST_ASSERT_FALSE(state.applyMouseButtons(0x00));
    TEST_ASSERT_TRUE(state.applyMouseButtons(0xF9));  // masked to 0x01
    TEST_ASSERT_EQUAL_UINT8(0x01, state.mouseButtons());
    TEST_ASSERT_FALSE(state.applyMouseButtons(0x09));  // still 0x01 after mask
    TEST_ASSERT_TRUE(state.applyMouseButtons(0x07));
    TEST_ASSERT_EQUAL_UINT8(0x07, state.mouseButtons());

    // mouseReport() clamps -128 to -127 consistently with MouseDeltaAccumulator
    const MouseReport clamped = state.mouseReport(-128, -128, -128);
    TEST_ASSERT_EQUAL_UINT8(0x07, clamped.buttons);
    TEST_ASSERT_EQUAL_INT8(-127, clamped.dx);
    TEST_ASSERT_EQUAL_INT8(-127, clamped.dy);
    TEST_ASSERT_EQUAL_INT8(-127, clamped.wheel);

    const MouseReport passthrough = state.mouseReport(127, 0, -5);
    TEST_ASSERT_EQUAL_INT8(127, passthrough.dx);
    TEST_ASSERT_EQUAL_INT8(0, passthrough.dy);
    TEST_ASSERT_EQUAL_INT8(-5, passthrough.wheel);

    TEST_ASSERT_TRUE(state.releaseAll());
    TEST_ASSERT_EQUAL_UINT8(0x00, state.mouseButtons());
    TEST_ASSERT_FALSE(state.releaseAll());
}

void test_mouse_delta_accumulator_clamping_and_flicks(void) {
    MouseDeltaAccumulator acc;
    MouseReport rpt{};

    TEST_ASSERT_FALSE(acc.hasPending());
    TEST_ASSERT_FALSE(acc.popChunk(rpt, 0x01));
    TEST_ASSERT_EQUAL_UINT8(0x01, rpt.buttons);
    TEST_ASSERT_EQUAL_INT8(0, rpt.dx);

    // Exact -128 must NEVER be emitted in a MouseReport: split into -127 and -1
    acc.add(0, -128, -128);
    TEST_ASSERT_TRUE(acc.hasPending());
    TEST_ASSERT_TRUE(acc.popChunk(rpt, 0xFF));
    TEST_ASSERT_EQUAL_UINT8(0x07, rpt.buttons);
    TEST_ASSERT_EQUAL_INT8(0, rpt.dx);
    TEST_ASSERT_EQUAL_INT8(-127, rpt.dy);
    TEST_ASSERT_EQUAL_INT8(-127, rpt.wheel);
    TEST_ASSERT_TRUE(acc.hasPending());

    TEST_ASSERT_TRUE(acc.popChunk(rpt, 0x02));
    TEST_ASSERT_EQUAL_UINT8(0x02, rpt.buttons);
    TEST_ASSERT_EQUAL_INT8(0, rpt.dx);
    TEST_ASSERT_EQUAL_INT8(-1, rpt.dy);
    TEST_ASSERT_EQUAL_INT8(-1, rpt.wheel);
    TEST_ASSERT_FALSE(acc.hasPending());

    // Fast flick coalescing: +120 + +120 = +240 -> 127 + 113
    acc.add(120, -100, 10);
    acc.add(120, -100, 5);
    TEST_ASSERT_TRUE(acc.popChunk(rpt, 0x00));
    TEST_ASSERT_EQUAL_INT8(127, rpt.dx);
    TEST_ASSERT_EQUAL_INT8(-127, rpt.dy);
    TEST_ASSERT_EQUAL_INT8(15, rpt.wheel);
    TEST_ASSERT_TRUE(acc.hasPending());

    TEST_ASSERT_TRUE(acc.popChunk(rpt, 0x00));
    TEST_ASSERT_EQUAL_INT8(113, rpt.dx);
    TEST_ASSERT_EQUAL_INT8(-73, rpt.dy);
    TEST_ASSERT_EQUAL_INT8(0, rpt.wheel);
    TEST_ASSERT_FALSE(acc.hasPending());

    // Reset clears pending
    acc.add(50, 50, 1);
    TEST_ASSERT_TRUE(acc.hasPending());
    acc.reset();
    TEST_ASSERT_FALSE(acc.hasPending());
}

// ============================================================================
// 3. ButtonFsm Tests
// ============================================================================

void test_button_fsm_debounce_and_short_press(void) {
    ButtonFsm fsm(false);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(false, 0)));
    TEST_ASSERT_FALSE(fsm.isResetWarningActive());

    // Bounce shorter than 40 ms is ignored
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(true, 100)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(false, 130)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(false, 200)));

    // Debounced press shorter than 50 ms (press 1000..1045) -> None
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(true, 1000)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(true, 1040)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(false, 1045)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(false, 1085)));

    // Valid short press: 50 ms boundary -> ReAdvertise on debounced release
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(true, 2000)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(true, 2040)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(false, 2050)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::ReAdvertise),
                            static_cast<uint8_t>(fsm.update(false, 2090)));

    // Valid short press: 1999 ms -> ReAdvertise
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(true, 3000)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(true, 3040)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(false, 4999)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::ReAdvertise),
                            static_cast<uint8_t>(fsm.update(false, 5039)));
}

void test_button_fsm_warning_cancel_and_factory_reset(void) {
    ButtonFsm fsm(false);

    // Hold into 2s..5s warning window, then cancel
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(true, 100)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(true, 140)));
    TEST_ASSERT_FALSE(fsm.isResetWarningActive());

    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(true, 2099)));
    TEST_ASSERT_FALSE(fsm.isResetWarningActive());

    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(true, 2100)));
    TEST_ASSERT_TRUE(fsm.isResetWarningActive());

    // Release at 3500 ms -> cancels cleanly, returns None
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(false, 3500)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(false, 3540)));
    TEST_ASSERT_FALSE(fsm.isResetWarningActive());

    // Hold >= 5000 ms -> triggers FactoryReset exactly once
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(true, 5000)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(true, 5040)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(true, 9999)));
    TEST_ASSERT_TRUE(fsm.isResetWarningActive());

    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::FactoryReset),
                            static_cast<uint8_t>(fsm.update(true, 10000)));
    TEST_ASSERT_FALSE(fsm.isResetWarningActive());

    // Still held -> None (fires once per hold)
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(true, 11000)));

    // Release after FactoryReset -> None
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(false, 11100)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(false, 11140)));
}

void test_button_fsm_boot_held_guard_and_wraparound(void) {
    // Held at boot: ignores even 10s hold until first debounced release
    ButtonFsm fsm(true);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(true, 0)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(true, 6000)));
    TEST_ASSERT_FALSE(fsm.isResetWarningActive());

    // Brief release bounce (< 40 ms) does not clear boot guard
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(false, 6100)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(true, 6120)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(true, 12000)));
    TEST_ASSERT_FALSE(fsm.isResetWarningActive());

    // Full debounced release clears boot guard
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(false, 12100)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(false, 12140)));

    // Subsequent press across uint32_t wraparound works normally
    const uint32_t t0 = 0xFFFFFF80u;
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(true, t0)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(true, t0 + 40u)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(false, t0 + 200u)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::ReAdvertise),
                            static_cast<uint8_t>(fsm.update(false, t0 + 240u)));
}

void test_button_fsm_release_during_debounce_no_escalation(void) {
    ButtonFsm fsm(false);

    // Release starts at 1990 ms; updates at 2010 ms during debounce must not flash warning
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(true, 0)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(true, 40)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(false, 1990)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(false, 2010)));
    TEST_ASSERT_FALSE(fsm.isResetWarningActive());
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::ReAdvertise),
                            static_cast<uint8_t>(fsm.update(false, 2030)));
    TEST_ASSERT_FALSE(fsm.isResetWarningActive());

    // Release starts at 4990 ms; updates at 5010 ms during debounce must not escalate to FactoryReset
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(true, 10000)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(true, 10040)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(true, 12000)));
    TEST_ASSERT_TRUE(fsm.isResetWarningActive());
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(false, 14990)));
    TEST_ASSERT_FALSE(fsm.isResetWarningActive());
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(false, 15010)));
    TEST_ASSERT_FALSE(fsm.isResetWarningActive());
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ButtonAction::None),
                            static_cast<uint8_t>(fsm.update(false, 15030)));
    TEST_ASSERT_FALSE(fsm.isResetWarningActive());
}

// ============================================================================
// 4. LED Priority Resolver Tests
// ============================================================================

void test_led_priority_all_levels(void) {
    // 7 (Lowest): AP Mode active, BLE advertising
    LedInputs in{};
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(LedState::ApAdvertising),
                            static_cast<uint8_t>(resolveLedState(in)));

    // 6: STA Wi-Fi connected, BLE advertising
    in.staConnected = true;
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(LedState::StaAdvertising),
                            static_cast<uint8_t>(resolveLedState(in)));

    // 5: BLE connected (both AP and STA)
    in.bleConnected = true;
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(LedState::BleConnected),
                            static_cast<uint8_t>(resolveLedState(in)));
    in.staConnected = false;
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(LedState::BleConnected),
                            static_cast<uint8_t>(resolveLedState(in)));

    // 4: STA connecting/reconnecting overrides BLE connected
    in.staConnected = true;
    in.staConnecting = true;
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(LedState::StaConnecting),
                            static_cast<uint8_t>(resolveLedState(in)));

    // 3: Error overrides STA connecting
    in.errorActive = true;
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(LedState::Error),
                            static_cast<uint8_t>(resolveLedState(in)));

    // 2: OTA in progress overrides Error
    in.otaInProgress = true;
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(LedState::OtaInProgress),
                            static_cast<uint8_t>(resolveLedState(in)));

    // 1 (Highest): Factory reset hold overrides everything
    in.factoryResetHold = true;
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(LedState::FactoryResetHold),
                            static_cast<uint8_t>(resolveLedState(in)));
}

// ============================================================================
// 5. Validation & Wi-Fi Scan Dedup/Sort Tests
// ============================================================================

void test_validation_ssid_password_ble_name(void) {
    // SSID: 1..32 bytes, no ASCII control chars, not whitespace-only, UTF-8 allowed
    TEST_ASSERT_FALSE(isValidSsid(""));
    TEST_ASSERT_TRUE(isValidSsid("a"));
    TEST_ASSERT_TRUE(isValidSsid("My WiFi"));
    TEST_ASSERT_TRUE(isValidSsid(std::string(32, 'x')));
    TEST_ASSERT_FALSE(isValidSsid(std::string(33, 'x')));
    TEST_ASSERT_FALSE(isValidSsid(" "));
    TEST_ASSERT_FALSE(isValidSsid("   "));
    TEST_ASSERT_FALSE(isValidSsid(std::string("bad\x00ssid", 8)));
    TEST_ASSERT_FALSE(isValidSsid("bad\x01ssid"));
    TEST_ASSERT_FALSE(isValidSsid("bad\nssid"));
    TEST_ASSERT_FALSE(isValidSsid("bad\x7Fssid"));
    // UTF-8 32 bytes (16 x 2-byte 'é') valid vs 33 bytes invalid
    std::string utf8_32;
    for (int i = 0; i < 16; ++i) {
        utf8_32 += "\xC3\xA9";
    }
    TEST_ASSERT_EQUAL_UINT32(32, static_cast<uint32_t>(utf8_32.size()));
    TEST_ASSERT_TRUE(isValidSsid(utf8_32));
    TEST_ASSERT_FALSE(isValidSsid(utf8_32 + "a"));

    // Password: 0 or 8..63 bytes, no ASCII control chars
    TEST_ASSERT_TRUE(isValidPassword(""));
    TEST_ASSERT_FALSE(isValidPassword("1"));
    TEST_ASSERT_FALSE(isValidPassword("1234567"));
    TEST_ASSERT_TRUE(isValidPassword("12345678"));
    TEST_ASSERT_TRUE(isValidPassword(std::string(63, 'p')));
    TEST_ASSERT_FALSE(isValidPassword(std::string(64, 'p')));
    TEST_ASSERT_FALSE(isValidPassword("pass\x01word"));
    TEST_ASSERT_FALSE(isValidPassword("pass\nword"));
    TEST_ASSERT_FALSE(isValidPassword("pass\x7Fword"));
    TEST_ASSERT_FALSE(isValidPassword(std::string("pass\x00word", 9)));

    // BLE Name: 1..24 printable ASCII 0x20..0x7E, no leading/trailing/only whitespace
    TEST_ASSERT_FALSE(isValidBleName(""));
    TEST_ASSERT_TRUE(isValidBleName("A"));
    TEST_ASSERT_TRUE(isValidBleName("ESP32-HID"));
    TEST_ASSERT_TRUE(isValidBleName("ESP32 HID 123"));
    TEST_ASSERT_TRUE(isValidBleName(std::string(24, '~')));
    TEST_ASSERT_FALSE(isValidBleName(std::string(25, 'A')));
    TEST_ASSERT_FALSE(isValidBleName(" "));
    TEST_ASSERT_FALSE(isValidBleName("   "));
    TEST_ASSERT_FALSE(isValidBleName(" ESP32"));
    TEST_ASSERT_FALSE(isValidBleName("ESP32 "));
    TEST_ASSERT_FALSE(isValidBleName("ESP\t32"));
    TEST_ASSERT_FALSE(isValidBleName("ESP\n32"));
    TEST_ASSERT_FALSE(isValidBleName(std::string("ESP\x7F", 4)));
    TEST_ASSERT_FALSE(isValidBleName("ESP\x80"));
}

void test_wifi_scan_dedup_and_sort(void) {
    std::vector<WifiNetwork> raw = {
        {"", -30, false},           // hidden/empty -> skipped
        {"HomeNet", -75, true},
        {"Cafe", -55, false},
        {"HomeNet", -48, true},     // stronger duplicate -> replaces -75
        {"HomeNet", -82, true},     // weaker duplicate -> ignored
        {"Office", -60, true},
        {"Weak", -90, false},
    };

    auto out = deduplicateAndSortNetworks(raw, 20);
    TEST_ASSERT_EQUAL_UINT32(4, static_cast<uint32_t>(out.size()));
    TEST_ASSERT_EQUAL_STRING("HomeNet", out[0].ssid.c_str());
    TEST_ASSERT_EQUAL_INT32(-48, out[0].rssi);
    TEST_ASSERT_TRUE(out[0].secure);

    TEST_ASSERT_EQUAL_STRING("Cafe", out[1].ssid.c_str());
    TEST_ASSERT_EQUAL_INT32(-55, out[1].rssi);
    TEST_ASSERT_FALSE(out[1].secure);

    TEST_ASSERT_EQUAL_STRING("Office", out[2].ssid.c_str());
    TEST_ASSERT_EQUAL_INT32(-60, out[2].rssi);

    TEST_ASSERT_EQUAL_STRING("Weak", out[3].ssid.c_str());
    TEST_ASSERT_EQUAL_INT32(-90, out[3].rssi);

    // Truncation test
    auto trunc = deduplicateAndSortNetworks(raw, 2);
    TEST_ASSERT_EQUAL_UINT32(2, static_cast<uint32_t>(trunc.size()));
    TEST_ASSERT_EQUAL_STRING("HomeNet", trunc[0].ssid.c_str());
    TEST_ASSERT_EQUAL_STRING("Cafe", trunc[1].ssid.c_str());

    // Default maxCount = 20 truncation with 25 distinct networks
    std::vector<WifiNetwork> many;
    for (int i = 0; i < 25; ++i) {
        many.push_back({"Net_" + std::to_string(i), -90 + i, true});
    }
    auto top20 = deduplicateAndSortNetworks(many);
    TEST_ASSERT_EQUAL_UINT32(20, static_cast<uint32_t>(top20.size()));
    TEST_ASSERT_EQUAL_INT32(-66, top20[0].rssi);   // Net_24
    TEST_ASSERT_EQUAL_INT32(-85, top20[19].rssi);  // Net_5
}

// ============================================================================
// 6. OTA Header Validation Tests
// ============================================================================

static std::vector<uint8_t> makeValidS3AppHeader() {
    std::vector<uint8_t> buf(64, 0x00);
    buf[0] = 0xE9;
    // Little-endian chip_id = 0x0009 (ESP32-S3) at offset 12
    buf[12] = 0x09;
    buf[13] = 0x00;
    // Little-endian esp_app_desc_t.magic_word = 0xABCD5432 at offset 0x20 (32)
    buf[0x20] = 0x32;
    buf[0x21] = 0x54;
    buf[0x22] = 0xCD;
    buf[0x23] = 0xAB;
    return buf;
}

void test_ota_header_validation(void) {
    auto valid = makeValidS3AppHeader();

    TEST_ASSERT_EQUAL_UINT8(
        static_cast<uint8_t>(OtaHeaderResult::Ok),
        static_cast<uint8_t>(validateOtaHeader(valid.data(), valid.size(), 900000)));

    // Boundary slot size
    TEST_ASSERT_EQUAL_UINT8(
        static_cast<uint8_t>(OtaHeaderResult::Ok),
        static_cast<uint8_t>(validateOtaHeader(valid.data(), 36, 0x1F0000)));
    TEST_ASSERT_EQUAL_UINT8(
        static_cast<uint8_t>(OtaHeaderResult::TooLarge),
        static_cast<uint8_t>(validateOtaHeader(valid.data(), 36, 0x1F0001)));

    // TooSmall checks
    TEST_ASSERT_EQUAL_UINT8(
        static_cast<uint8_t>(OtaHeaderResult::TooSmall),
        static_cast<uint8_t>(validateOtaHeader(valid.data(), valid.size(), 0)));
    TEST_ASSERT_EQUAL_UINT8(
        static_cast<uint8_t>(OtaHeaderResult::TooSmall),
        static_cast<uint8_t>(validateOtaHeader(valid.data(), 36, 35)));
    TEST_ASSERT_EQUAL_UINT8(
        static_cast<uint8_t>(OtaHeaderResult::TooSmall),
        static_cast<uint8_t>(validateOtaHeader(valid.data(), 35, 900000)));
    TEST_ASSERT_EQUAL_UINT8(
        static_cast<uint8_t>(OtaHeaderResult::TooSmall),
        static_cast<uint8_t>(validateOtaHeader(nullptr, 36, 900000)));

    // Bad image magic
    auto badMagic = valid;
    badMagic[0] = 0xEA;
    TEST_ASSERT_EQUAL_UINT8(
        static_cast<uint8_t>(OtaHeaderResult::BadImageMagic),
        static_cast<uint8_t>(validateOtaHeader(badMagic.data(), badMagic.size(), 900000)));

    // Bad chip ID (e.g., 0x0000 classic ESP32 or 0x0005 ESP32-C3)
    auto badChip = valid;
    badChip[12] = 0x05;
    badChip[13] = 0x00;
    TEST_ASSERT_EQUAL_UINT8(
        static_cast<uint8_t>(OtaHeaderResult::BadChipId),
        static_cast<uint8_t>(validateOtaHeader(badChip.data(), badChip.size(), 900000)));

    // Merged factory.bin / bootloader header (0xE9 + chip_id 0x0009, but missing app_desc magic)
    auto factoryBin = valid;
    factoryBin[0x20] = 0x00;
    factoryBin[0x21] = 0x00;
    factoryBin[0x22] = 0x00;
    factoryBin[0x23] = 0x00;
    TEST_ASSERT_EQUAL_UINT8(
        static_cast<uint8_t>(OtaHeaderResult::BadAppDescMagic),
        static_cast<uint8_t>(validateOtaHeader(factoryBin.data(), factoryBin.size(), 900000)));
}

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;
    UNITY_BEGIN();
    RUN_TEST(test_decode_valid_frames);
    RUN_TEST(test_decode_rejects_malformed_frames);
    RUN_TEST(test_hid_state_keyboard_6kro_and_modifiers);
    RUN_TEST(test_hid_state_mouse_buttons_and_release);
    RUN_TEST(test_mouse_delta_accumulator_clamping_and_flicks);
    RUN_TEST(test_button_fsm_debounce_and_short_press);
    RUN_TEST(test_button_fsm_warning_cancel_and_factory_reset);
    RUN_TEST(test_button_fsm_boot_held_guard_and_wraparound);
    RUN_TEST(test_button_fsm_release_during_debounce_no_escalation);
    RUN_TEST(test_led_priority_all_levels);
    RUN_TEST(test_validation_ssid_password_ble_name);
    RUN_TEST(test_wifi_scan_dedup_and_sort);
    RUN_TEST(test_ota_header_validation);
    return UNITY_END();
}
