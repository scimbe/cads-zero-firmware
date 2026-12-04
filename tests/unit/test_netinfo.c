/*
 * apps/netinfo: the DHCP switch and its lamps (D8 = DHCP on, D9 = lease
 * bound) on the ITS adapter's OUT bank, and that driving them never
 * disturbs OUT2..15, which other apps own.
 *
 * Host side the net service is cads_net_sim.c: config round-trips, the link
 * is always down - so "lease bound" is covered through the pure
 * cads_netinfo_led_bits(), the OUT-bank sharing through cads_netinfo_tick().
 */

#include <stdbool.h>
#include <stdint.h>

#include "unity.h"

#include "cads/net/net.h"
#include "cads_hal.h"
#include "cads_netinfo.h"
#include "cads_view_dispatcher.h"
#include "fake_hal.h"
#include "input/cads_input.h"

static cads_view_entry_t s_entries[4];
static uint32_t s_stack[2];
static cads_view_dispatcher_t s_dispatcher;
static uint32_t s_now;

static void set_dhcp(bool on) {
    cads_net_config_t cfg;
    cads_net_get_config(&cfg);
    cfg.use_dhcp = on;
    cads_net_set_config(&cfg);
}

static bool get_dhcp(void) {
    cads_net_config_t cfg;
    cads_net_get_config(&cfg);
    return cfg.use_dhcp;
}

/* One poll period later, so every call really polls. */
static void tick(bool leds_allowed) {
    s_now += 300u;
    cads_netinfo_tick(s_now, leds_allowed);
}

void setUp(void) {
    cads_fake_reset();
    set_dhcp(false);
    cads_view_dispatcher_init(&s_dispatcher, s_entries, 4u, s_stack, 2u);
    cads_rect_t full = {0, 0, CADS_DISPLAY_WIDTH, CADS_DISPLAY_HEIGHT};
    cads_view_dispatcher_set_area(&s_dispatcher, full);
    cads_netinfo_init(&s_dispatcher);
}

void tearDown(void) {
}

void test_led_bits_truth_table(void) {
    TEST_ASSERT_EQUAL_HEX16(0x0000u, cads_netinfo_led_bits(false, false));
    /* a static address is not "DHCP got an address" */
    TEST_ASSERT_EQUAL_HEX16(0x0000u, cads_netinfo_led_bits(false, true));
    TEST_ASSERT_EQUAL_HEX16(CADS_NETINFO_LED_DHCP, cads_netinfo_led_bits(true, false));
    TEST_ASSERT_EQUAL_HEX16(CADS_NETINFO_LED_DHCP | CADS_NETINFO_LED_BOUND, cads_netinfo_led_bits(true, true));
}

void test_lamps_are_d8_and_d9(void) {
    TEST_ASSERT_EQUAL_HEX16(0x0001u, CADS_NETINFO_LED_DHCP);
    TEST_ASSERT_EQUAL_HEX16(0x0002u, CADS_NETINFO_LED_BOUND);
}

void test_tick_lights_d8_when_dhcp_on_and_keeps_other_outputs(void) {
    cads_hal_adapter_outputs(0xA5A4u); /* someone else's OUT2..15 pattern */
    set_dhcp(true);
    tick(true);
    TEST_ASSERT_EQUAL_HEX16(0xA5A5u, cads_fake_outputs()); /* D8 on, D9 off (no lease), rest kept */

    set_dhcp(false);
    tick(true);
    TEST_ASSERT_EQUAL_HEX16(0xA5A4u, cads_fake_outputs());
}

void test_tick_clears_stale_lamp_bits(void) {
    cads_hal_adapter_outputs(0x0003u);
    tick(true); /* static: both lamps must go dark */
    TEST_ASSERT_EQUAL_HEX16(0x0000u, cads_fake_outputs());
}

void test_tick_leaves_outputs_alone_when_not_allowed(void) {
    cads_hal_adapter_outputs(0x0002u);
    set_dhcp(true);
    tick(false);
    TEST_ASSERT_EQUAL_HEX16(0x0002u, cads_fake_outputs());
    tick(true);
    TEST_ASSERT_EQUAL_HEX16(0x0001u, cads_fake_outputs());
}

void test_ok_toggles_dhcp_both_ways(void) {
    TEST_ASSERT_TRUE(cads_view_dispatcher_switch_to(&s_dispatcher, CADS_VIEW_ID_NETINFO));
    cads_input_event_t ok = {.type = CadsInputPress, .key = CadsKeyOk};

    TEST_ASSERT_FALSE(get_dhcp());
    TEST_ASSERT_TRUE(cads_view_dispatcher_input(&s_dispatcher, &ok));
    TEST_ASSERT_TRUE(get_dhcp());
    TEST_ASSERT_TRUE(cads_view_dispatcher_input(&s_dispatcher, &ok));
    TEST_ASSERT_FALSE(get_dhcp());
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_led_bits_truth_table);
    RUN_TEST(test_lamps_are_d8_and_d9);
    RUN_TEST(test_tick_lights_d8_when_dhcp_on_and_keeps_other_outputs);
    RUN_TEST(test_tick_clears_stale_lamp_bits);
    RUN_TEST(test_tick_leaves_outputs_alone_when_not_allowed);
    RUN_TEST(test_ok_toggles_dhcp_both_ways);
    return UNITY_END();
}
