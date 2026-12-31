#include <unity.h>

#include <cstdint>
#include <string>

#include "wifi_fsm.h"

using namespace hidcore;

void setUp(void) {}
void tearDown(void) {}

void test_format_ap_ssid(void) {
    TEST_ASSERT_EQUAL_STRING("ESP32-HID-A1B2",
                             formatApSsid("ESP32-HID-", 0xA1, 0xB2).c_str());
    TEST_ASSERT_EQUAL_STRING("ESP32-HID-000F",
                             formatApSsid("ESP32-HID-", 0x00, 0x0F).c_str());
    TEST_ASSERT_EQUAL_STRING("ESP32-HID-FF09",
                             formatApSsid("ESP32-HID-", 0xFF, 0x09).c_str());
    TEST_ASSERT_EQUAL_STRING("12AB",
                             formatApSsid(nullptr, 0x12, 0xAB).c_str());
}

void test_wifi_fsm_no_saved_ssid_starts_ap(void) {
    WifiFsm fsm;
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(WifiMode::Boot),
                            static_cast<uint8_t>(fsm.mode()));

    fsm.start(false, 100);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(WifiMode::ApActive),
                            static_cast<uint8_t>(fsm.mode()));

    TEST_ASSERT_FALSE(fsm.tick(20000, 15000));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(WifiMode::ApActive),
                            static_cast<uint8_t>(fsm.mode()));

    fsm.onStaConnected();
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(WifiMode::ApActive),
                            static_cast<uint8_t>(fsm.mode()));

    fsm.onStaDisconnected();
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(WifiMode::ApActive),
                            static_cast<uint8_t>(fsm.mode()));
}

void test_wifi_fsm_sta_connect_and_reconnect_resilience(void) {
    WifiFsm fsm;
    fsm.start(true, 1000);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(WifiMode::StaConnecting),
                            static_cast<uint8_t>(fsm.mode()));

    // Before timeout: stays StaConnecting, even on transient disconnect
    TEST_ASSERT_FALSE(fsm.tick(15999, 15000));
    fsm.onStaDisconnected();
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(WifiMode::StaConnecting),
                            static_cast<uint8_t>(fsm.mode()));

    // Connect succeeds
    fsm.onStaConnected();
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(WifiMode::StaConnected),
                            static_cast<uint8_t>(fsm.mode()));

    // Ticking later while connected never triggers AP fallback
    TEST_ASSERT_FALSE(fsm.tick(100000, 15000));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(WifiMode::StaConnected),
                            static_cast<uint8_t>(fsm.mode()));

    // Router drop -> StaReconnecting (never falls back to AP after initial connect)
    fsm.onStaDisconnected();
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(WifiMode::StaReconnecting),
                            static_cast<uint8_t>(fsm.mode()));

    TEST_ASSERT_FALSE(fsm.tick(200000, 15000));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(WifiMode::StaReconnecting),
                            static_cast<uint8_t>(fsm.mode()));

    // Reconnect succeeds -> StaConnected
    fsm.onStaConnected();
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(WifiMode::StaConnected),
                            static_cast<uint8_t>(fsm.mode()));
}

void test_wifi_fsm_sta_timeout_falls_back_to_ap(void) {
    WifiFsm fsm;
    fsm.start(true, 1000);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(WifiMode::StaConnecting),
                            static_cast<uint8_t>(fsm.mode()));

    TEST_ASSERT_FALSE(fsm.tick(15999, 15000));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(WifiMode::StaConnecting),
                            static_cast<uint8_t>(fsm.mode()));

    // Exact boundary triggers fallback and returns true once
    TEST_ASSERT_TRUE(fsm.tick(16000, 15000));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(WifiMode::ApActive),
                            static_cast<uint8_t>(fsm.mode()));

    // Subsequent ticks return false and remain ApActive
    TEST_ASSERT_FALSE(fsm.tick(17000, 15000));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(WifiMode::ApActive),
                            static_cast<uint8_t>(fsm.mode()));
}

void test_wifi_fsm_uint32_wraparound(void) {
    WifiFsm fsm;
    const uint32_t startMs = 0xFFFFF000u;  // 4096 ms before 32-bit wrap
    fsm.start(true, startMs);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(WifiMode::StaConnecting),
                            static_cast<uint8_t>(fsm.mode()));

    // 4095 ms elapsed
    TEST_ASSERT_FALSE(fsm.tick(0xFFFFFFFFu, 15000));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(WifiMode::StaConnecting),
                            static_cast<uint8_t>(fsm.mode()));

    // Wrapped: 4096 + 10903 = 14999 ms elapsed
    TEST_ASSERT_FALSE(fsm.tick(10903u, 15000));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(WifiMode::StaConnecting),
                            static_cast<uint8_t>(fsm.mode()));

    // Wrapped: 4096 + 10904 = 15000 ms elapsed -> fallback
    TEST_ASSERT_TRUE(fsm.tick(10904u, 15000));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(WifiMode::ApActive),
                            static_cast<uint8_t>(fsm.mode()));
}

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;
    UNITY_BEGIN();
    RUN_TEST(test_format_ap_ssid);
    RUN_TEST(test_wifi_fsm_no_saved_ssid_starts_ap);
    RUN_TEST(test_wifi_fsm_sta_connect_and_reconnect_resilience);
    RUN_TEST(test_wifi_fsm_sta_timeout_falls_back_to_ap);
    RUN_TEST(test_wifi_fsm_uint32_wraparound);
    return UNITY_END();
}
