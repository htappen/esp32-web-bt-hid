#include <unity.h>

#include <cstdint>
#include <string>

#include "ws_session.h"

using namespace hidcore;

void setUp(void) {}
void tearDown(void) {}

void test_ws_session_connect_and_takeover(void) {
    WsSessionTracker tracker;
    TEST_ASSERT_FALSE(tracker.hasActiveClient());
    TEST_ASSERT_EQUAL_UINT32(0, tracker.activeClientId());
    TEST_ASSERT_EQUAL_UINT32(0, tracker.checkTimeout(10000, 4000));

    // First client connects
    ConnectResult r1 = tracker.onConnect(10, 1000);
    TEST_ASSERT_FALSE(r1.displaced);
    TEST_ASSERT_EQUAL_UINT32(0, r1.displacedClientId);
    TEST_ASSERT_TRUE(tracker.hasActiveClient());
    TEST_ASSERT_EQUAL_UINT32(10, tracker.activeClientId());

    // Second client connects and displaces client 10
    ConnectResult r2 = tracker.onConnect(20, 1500);
    TEST_ASSERT_TRUE(r2.displaced);
    TEST_ASSERT_EQUAL_UINT32(10, r2.displacedClientId);
    TEST_ASSERT_TRUE(tracker.hasActiveClient());
    TEST_ASSERT_EQUAL_UINT32(20, tracker.activeClientId());

    // Displaced client 10 disconnecting must return false and keep client 20 active
    TEST_ASSERT_FALSE(tracker.onDisconnect(10));
    TEST_ASSERT_TRUE(tracker.hasActiveClient());
    TEST_ASSERT_EQUAL_UINT32(20, tracker.activeClientId());

    // Displaced client 10 sending activity must return false and not extend client 20's idle timer
    TEST_ASSERT_FALSE(tracker.onActivity(10, 5000));
    TEST_ASSERT_EQUAL_UINT32(20, tracker.checkTimeout(5500, 4000));
    TEST_ASSERT_FALSE(tracker.hasActiveClient());
    TEST_ASSERT_EQUAL_UINT32(0, tracker.activeClientId());
}

void test_ws_session_activity_and_disconnect(void) {
    WsSessionTracker tracker;

    // Activity/disconnect with no active client returns false
    TEST_ASSERT_FALSE(tracker.onActivity(1, 100));
    TEST_ASSERT_FALSE(tracker.onDisconnect(1));

    ConnectResult r = tracker.onConnect(42, 1000);
    TEST_ASSERT_FALSE(r.displaced);

    // Non-active client activity ignored
    TEST_ASSERT_FALSE(tracker.onActivity(99, 2000));

    // Active client activity updates timestamp
    TEST_ASSERT_TRUE(tracker.onActivity(42, 3500));
    TEST_ASSERT_EQUAL_UINT32(0, tracker.checkTimeout(7499, 4000));  // 3999 ms idle
    TEST_ASSERT_TRUE(tracker.hasActiveClient());

    // Active client disconnect returns true and clears session
    TEST_ASSERT_TRUE(tracker.onDisconnect(42));
    TEST_ASSERT_FALSE(tracker.hasActiveClient());
    TEST_ASSERT_EQUAL_UINT32(0, tracker.activeClientId());

    // Second disconnect returns false
    TEST_ASSERT_FALSE(tracker.onDisconnect(42));
    TEST_ASSERT_EQUAL_UINT32(0, tracker.checkTimeout(10000, 4000));
}

void test_ws_session_timeout_boundary_and_wraparound(void) {
    WsSessionTracker tracker;

    // Exact boundary check: timeoutMs = 4000
    tracker.onConnect(7, 1000);
    TEST_ASSERT_EQUAL_UINT32(0, tracker.checkTimeout(4999, 4000));
    TEST_ASSERT_TRUE(tracker.hasActiveClient());
    TEST_ASSERT_EQUAL_UINT32(7, tracker.checkTimeout(5000, 4000));
    TEST_ASSERT_FALSE(tracker.hasActiveClient());
    TEST_ASSERT_EQUAL_UINT32(0, tracker.checkTimeout(6000, 4000));

    // uint32_t wraparound check
    const uint32_t t0 = 0xFFFFF800u;  // 2048 ms before wrap
    tracker.onConnect(8, t0);
    TEST_ASSERT_EQUAL_UINT32(0, tracker.checkTimeout(0xFFFFFFFFu, 4000));  // 2047 ms
    TEST_ASSERT_EQUAL_UINT32(0, tracker.checkTimeout(1951u, 4000));        // 2048 + 1951 = 3999 ms

    // Activity right across wraparound resets timer
    TEST_ASSERT_TRUE(tracker.onActivity(8, 1951u));
    TEST_ASSERT_EQUAL_UINT32(0, tracker.checkTimeout(5950u, 4000));  // 3999 ms since 1951
    TEST_ASSERT_EQUAL_UINT32(8, tracker.checkTimeout(5951u, 4000));  // 4000 ms since 1951
    TEST_ASSERT_FALSE(tracker.hasActiveClient());
}

void test_ws_session_clock_skew_and_wraparound(void) {
    WsSessionTracker tracker;

    // Cross-thread skew: nowMs < lastActivityMs_ by 1 ms and 50 ms must NOT trigger timeout
    tracker.onConnect(9, 10000);
    TEST_ASSERT_EQUAL_UINT32(0, tracker.checkTimeout(9999, 4000));
    TEST_ASSERT_EQUAL_UINT32(0, tracker.checkTimeout(9950, 4000));
    TEST_ASSERT_TRUE(tracker.hasActiveClient());
    TEST_ASSERT_EQUAL_UINT32(9, tracker.activeClientId());

    // Skew across 32-bit wraparound: lastActivityMs_ = 10, nowMs = 0xFFFFFFDE (-50 ms)
    tracker.onActivity(9, 10);
    TEST_ASSERT_EQUAL_UINT32(0, tracker.checkTimeout(0xFFFFFFDEu, 4000));
    TEST_ASSERT_TRUE(tracker.hasActiveClient());

    // Normal 49.7-day wraparound still times out at boundary
    tracker.onActivity(9, 0xFFFFF800u);  // 2048 ms before wrap
    TEST_ASSERT_EQUAL_UINT32(0, tracker.checkTimeout(1951u, 4000));  // 3999 ms elapsed
    TEST_ASSERT_EQUAL_UINT32(9, tracker.checkTimeout(1952u, 4000));  // 4000 ms elapsed
    TEST_ASSERT_FALSE(tracker.hasActiveClient());
}

void test_captive_redirect_allowed_paths_and_hosts(void) {
    // Allowed paths regardless of host
    TEST_ASSERT_FALSE(shouldCaptiveRedirect("192.168.4.1", "/favicon.ico"));
    TEST_ASSERT_FALSE(shouldCaptiveRedirect("captive.apple.com", "/favicon.ico"));
    TEST_ASSERT_FALSE(shouldCaptiveRedirect("192.168.4.1", "/ws"));
    TEST_ASSERT_FALSE(shouldCaptiveRedirect("example.com", "/ws"));
    TEST_ASSERT_FALSE(shouldCaptiveRedirect("192.168.4.1", "/api/status"));
    TEST_ASSERT_FALSE(shouldCaptiveRedirect("192.168.4.1:80", "/api/wifi/scan?live=1"));
    TEST_ASSERT_FALSE(shouldCaptiveRedirect("example.com", "/api/ota"));

    // Allowed UI paths on AP host (with or without :80)
    TEST_ASSERT_FALSE(shouldCaptiveRedirect("192.168.4.1", "/"));
    TEST_ASSERT_FALSE(shouldCaptiveRedirect("192.168.4.1:80", "/"));
    TEST_ASSERT_FALSE(shouldCaptiveRedirect("192.168.4.1", "/settings"));
    TEST_ASSERT_FALSE(shouldCaptiveRedirect("192.168.4.1:80", "/settings"));
    TEST_ASSERT_FALSE(shouldCaptiveRedirect("192.168.4.1", "/settings?tab=wifi"));
    TEST_ASSERT_FALSE(shouldCaptiveRedirect("192.168.4.1", "/unknown-page"));
}

void test_captive_redirect_probes_and_foreign_hosts(void) {
    // All 7 OS captive portal probes must redirect
    TEST_ASSERT_TRUE(shouldCaptiveRedirect("connectivitycheck.gstatic.com", "/generate_204"));
    TEST_ASSERT_TRUE(shouldCaptiveRedirect("192.168.4.1", "/generate_204"));
    TEST_ASSERT_TRUE(shouldCaptiveRedirect("192.168.4.1", "/generate_204?client=android"));
    TEST_ASSERT_TRUE(shouldCaptiveRedirect("captive.apple.com", "/hotspot-detect.html"));
    TEST_ASSERT_TRUE(shouldCaptiveRedirect("www.msftncsi.com", "/ncsi.txt"));
    TEST_ASSERT_TRUE(shouldCaptiveRedirect("www.msftconnecttest.com", "/connecttest.txt"));
    TEST_ASSERT_TRUE(shouldCaptiveRedirect("detectportal.firefox.com", "/canonical.html"));
    TEST_ASSERT_TRUE(shouldCaptiveRedirect("detectportal.firefox.com", "/success.txt"));
    TEST_ASSERT_TRUE(shouldCaptiveRedirect("go.microsoft.com", "/fwlink"));

    // Foreign hosts must redirect even on / or /settings or arbitrary paths
    TEST_ASSERT_TRUE(shouldCaptiveRedirect("example.com", "/"));
    TEST_ASSERT_TRUE(shouldCaptiveRedirect("example.com", "/settings"));
    TEST_ASSERT_TRUE(shouldCaptiveRedirect("neverssl.com", "/index.html"));
    TEST_ASSERT_TRUE(shouldCaptiveRedirect("captive.apple.com", "/library/test/success.html"));
    TEST_ASSERT_TRUE(shouldCaptiveRedirect("192.168.4.1:8080", "/"));
    TEST_ASSERT_TRUE(shouldCaptiveRedirect("", "/"));
}

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;
    UNITY_BEGIN();
    RUN_TEST(test_ws_session_connect_and_takeover);
    RUN_TEST(test_ws_session_activity_and_disconnect);
    RUN_TEST(test_ws_session_timeout_boundary_and_wraparound);
    RUN_TEST(test_ws_session_clock_skew_and_wraparound);
    RUN_TEST(test_captive_redirect_allowed_paths_and_hosts);
    RUN_TEST(test_captive_redirect_probes_and_foreign_hosts);
    return UNITY_END();
}
