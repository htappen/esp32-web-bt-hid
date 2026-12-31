#include <unity.h>

#include <cstdint>
#include <limits>
#include <vector>

#include "button_fsm.h"
#include "led_priority.h"
#include "led_render.h"

using namespace hidcore;

void setUp(void) {}
void tearDown(void) {}

void test_brightness_never_exceeds_max_for_all_states(void) {
    const LedState states[] = {
        LedState::FactoryResetHold,
        LedState::OtaInProgress,
        LedState::Error,
        LedState::StaConnecting,
        LedState::BleConnected,
        LedState::StaAdvertising,
        LedState::ApAdvertising,
    };
    const uint8_t caps[] = {0, 1, 15, 40, 128, 255};
    const uint32_t times[] = {
        0, 1, 50, 99, 100, 150, 199, 200, 249, 250, 499, 500, 999, 1000,
        1500, 1999, 2000, 123456, 0xFFFFFF00u, 0xFFFFFFFFu};

    for (uint8_t maxB : caps) {
        for (LedState st : states) {
            for (uint32_t t : times) {
                const RgbColor c = renderLedPattern(st, t, maxB);
                TEST_ASSERT_LESS_OR_EQUAL_UINT8(maxB, c.r);
                TEST_ASSERT_LESS_OR_EQUAL_UINT8(maxB, c.g);
                TEST_ASSERT_LESS_OR_EQUAL_UINT8(maxB, c.b);
            }
        }
    }
}

void test_factory_reset_hold_fast_blink_red_100ms(void) {
    const uint8_t maxB = 40;
    // Half-period 100 ms: [0, 100) ON, [100, 200) OFF, [200, 300) ON, ...
    TEST_ASSERT_EQUAL_UINT8(maxB, renderLedPattern(LedState::FactoryResetHold, 0, maxB).r);
    TEST_ASSERT_EQUAL_UINT8(0, renderLedPattern(LedState::FactoryResetHold, 0, maxB).g);
    TEST_ASSERT_EQUAL_UINT8(0, renderLedPattern(LedState::FactoryResetHold, 0, maxB).b);

    TEST_ASSERT_EQUAL_UINT8(maxB, renderLedPattern(LedState::FactoryResetHold, 99, maxB).r);

    const RgbColor off1 = renderLedPattern(LedState::FactoryResetHold, 100, maxB);
    TEST_ASSERT_EQUAL_UINT8(0, off1.r);
    TEST_ASSERT_EQUAL_UINT8(0, off1.g);
    TEST_ASSERT_EQUAL_UINT8(0, off1.b);

    const RgbColor off2 = renderLedPattern(LedState::FactoryResetHold, 199, maxB);
    TEST_ASSERT_EQUAL_UINT8(0, off2.r);

    const RgbColor on2 = renderLedPattern(LedState::FactoryResetHold, 200, maxB);
    TEST_ASSERT_EQUAL_UINT8(maxB, on2.r);
    TEST_ASSERT_EQUAL_UINT8(0, on2.g);
    TEST_ASSERT_EQUAL_UINT8(0, on2.b);
}

void test_ota_in_progress_blink_purple_200ms(void) {
    const uint8_t maxB = 40;
    // Half-period 200 ms: R + B on vs off
    const RgbColor on1 = renderLedPattern(LedState::OtaInProgress, 0, maxB);
    TEST_ASSERT_EQUAL_UINT8(maxB, on1.r);
    TEST_ASSERT_EQUAL_UINT8(0, on1.g);
    TEST_ASSERT_EQUAL_UINT8(maxB, on1.b);

    const RgbColor onMid = renderLedPattern(LedState::OtaInProgress, 199, maxB);
    TEST_ASSERT_EQUAL_UINT8(maxB, onMid.r);
    TEST_ASSERT_EQUAL_UINT8(0, onMid.g);
    TEST_ASSERT_EQUAL_UINT8(maxB, onMid.b);

    const RgbColor off1 = renderLedPattern(LedState::OtaInProgress, 200, maxB);
    TEST_ASSERT_EQUAL_UINT8(0, off1.r);
    TEST_ASSERT_EQUAL_UINT8(0, off1.g);
    TEST_ASSERT_EQUAL_UINT8(0, off1.b);

    const RgbColor offEnd = renderLedPattern(LedState::OtaInProgress, 399, maxB);
    TEST_ASSERT_EQUAL_UINT8(0, offEnd.r);
    TEST_ASSERT_EQUAL_UINT8(0, offEnd.b);

    const RgbColor on2 = renderLedPattern(LedState::OtaInProgress, 400, maxB);
    TEST_ASSERT_EQUAL_UINT8(maxB, on2.r);
    TEST_ASSERT_EQUAL_UINT8(maxB, on2.b);
}

void test_error_fast_blink_red_250ms(void) {
    const uint8_t maxB = 40;
    const RgbColor on1 = renderLedPattern(LedState::Error, 0, maxB);
    TEST_ASSERT_EQUAL_UINT8(maxB, on1.r);
    TEST_ASSERT_EQUAL_UINT8(0, on1.g);
    TEST_ASSERT_EQUAL_UINT8(0, on1.b);

    const RgbColor onMid = renderLedPattern(LedState::Error, 249, maxB);
    TEST_ASSERT_EQUAL_UINT8(maxB, onMid.r);

    const RgbColor off1 = renderLedPattern(LedState::Error, 250, maxB);
    TEST_ASSERT_EQUAL_UINT8(0, off1.r);
    TEST_ASSERT_EQUAL_UINT8(0, off1.g);
    TEST_ASSERT_EQUAL_UINT8(0, off1.b);

    const RgbColor on2 = renderLedPattern(LedState::Error, 500, maxB);
    TEST_ASSERT_EQUAL_UINT8(maxB, on2.r);
}

void test_sta_connecting_blink_amber_500ms(void) {
    const uint8_t maxB = 40;
    const RgbColor on1 = renderLedPattern(LedState::StaConnecting, 0, maxB);
    TEST_ASSERT_EQUAL_UINT8(maxB, on1.r);
    TEST_ASSERT_GREATER_THAN_UINT8(0, on1.g);
    TEST_ASSERT_LESS_OR_EQUAL_UINT8(maxB / 2 + 2, on1.g);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT8(maxB / 2 - 2, on1.g);
    TEST_ASSERT_EQUAL_UINT8(0, on1.b);

    const RgbColor onMid = renderLedPattern(LedState::StaConnecting, 499, maxB);
    TEST_ASSERT_EQUAL_UINT8(maxB, onMid.r);
    TEST_ASSERT_EQUAL_UINT8(on1.g, onMid.g);

    const RgbColor off1 = renderLedPattern(LedState::StaConnecting, 500, maxB);
    TEST_ASSERT_EQUAL_UINT8(0, off1.r);
    TEST_ASSERT_EQUAL_UINT8(0, off1.g);
    TEST_ASSERT_EQUAL_UINT8(0, off1.b);

    const RgbColor on2 = renderLedPattern(LedState::StaConnecting, 1000, maxB);
    TEST_ASSERT_EQUAL_UINT8(maxB, on2.r);
    TEST_ASSERT_EQUAL_UINT8(on1.g, on2.g);
}

void test_ble_connected_solid_green(void) {
    const uint8_t maxB = 40;
    const uint32_t times[] = {0, 123, 500, 1000, 99999};
    for (uint32_t t : times) {
        const RgbColor c = renderLedPattern(LedState::BleConnected, t, maxB);
        TEST_ASSERT_EQUAL_UINT8(0, c.r);
        TEST_ASSERT_EQUAL_UINT8(maxB, c.g);
        TEST_ASSERT_EQUAL_UINT8(0, c.b);
    }
}

void test_sta_advertising_pulsing_cyan(void) {
    const uint8_t maxB = 40;
    uint8_t minSeen = 255;
    uint8_t maxSeen = 0;
    uint8_t prevG = 0;
    bool first = true;

    for (uint32_t t = 0; t <= 4000; t += 20) {
        const RgbColor c = renderLedPattern(LedState::StaAdvertising, t, maxB);
        TEST_ASSERT_EQUAL_UINT8(0, c.r);
        TEST_ASSERT_EQUAL_UINT8(c.g, c.b);
        TEST_ASSERT_GREATER_THAN_UINT8(0, c.g);
        TEST_ASSERT_LESS_OR_EQUAL_UINT8(maxB, c.g);

        if (c.g < minSeen) minSeen = c.g;
        if (c.g > maxSeen) maxSeen = c.g;

        if (!first) {
            const int diff = static_cast<int>(c.g) - static_cast<int>(prevG);
            const int absDiff = diff < 0 ? -diff : diff;
            // Smooth transitions: small step per 20 ms
            TEST_ASSERT_LESS_OR_EQUAL_INT(4, absDiff);
        }
        prevG = c.g;
        first = false;
    }

    TEST_ASSERT_GREATER_THAN_UINT8(0, minSeen);
    TEST_ASSERT_LESS_THAN_UINT8(maxB, minSeen);
    TEST_ASSERT_EQUAL_UINT8(maxB, maxSeen);
}

void test_ap_advertising_solid_blue(void) {
    const uint8_t maxB = 40;
    const uint32_t times[] = {0, 100, 500, 12345};
    for (uint32_t t : times) {
        const RgbColor c = renderLedPattern(LedState::ApAdvertising, t, maxB);
        TEST_ASSERT_EQUAL_UINT8(0, c.r);
        TEST_ASSERT_EQUAL_UINT8(0, c.g);
        TEST_ASSERT_EQUAL_UINT8(maxB, c.b);
    }
}

void test_priority_and_render_integration(void) {
    const uint8_t maxB = 40;
    LedInputs in{};
    in.staConnected = true;
    in.bleConnected = true;
    in.factoryResetHold = true;
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(LedState::FactoryResetHold),
                            static_cast<uint8_t>(resolveLedState(in)));
    const RgbColor c = renderLedPattern(resolveLedState(in), 50, maxB);
    TEST_ASSERT_EQUAL_UINT8(maxB, c.r);
    TEST_ASSERT_EQUAL_UINT8(0, c.g);
    TEST_ASSERT_EQUAL_UINT8(0, c.b);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_brightness_never_exceeds_max_for_all_states);
    RUN_TEST(test_factory_reset_hold_fast_blink_red_100ms);
    RUN_TEST(test_ota_in_progress_blink_purple_200ms);
    RUN_TEST(test_error_fast_blink_red_250ms);
    RUN_TEST(test_sta_connecting_blink_amber_500ms);
    RUN_TEST(test_ble_connected_solid_green);
    RUN_TEST(test_sta_advertising_pulsing_cyan);
    RUN_TEST(test_ap_advertising_solid_blue);
    RUN_TEST(test_priority_and_render_integration);
    return UNITY_END();
}
