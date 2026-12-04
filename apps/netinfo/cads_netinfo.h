/*
 * CaDS Zero - network info: link state and PHY information, plus the DHCP
 * switch with its two lamps (on screen and on the board's blue LED bank).
 */

#ifndef CADS_NETINFO_H
#define CADS_NETINFO_H

#include <stdbool.h>
#include <stdint.h>

#include "cads_view_dispatcher.h"

#define CADS_VIEW_ID_NETINFO 0x0600u

/* Board lamps on the ITS adapter's OUT bank (blue LEDs D8..D15 = OUT0..7):
 * D8 lights while DHCP is switched on, D9 once a DHCP lease is bound. */
#define CADS_NETINFO_LED_DHCP  ((uint16_t)(1u << 0)) /* OUT0 = D8 */
#define CADS_NETINFO_LED_BOUND ((uint16_t)(1u << 1)) /* OUT1 = D9 */
#define CADS_NETINFO_LED_MASK  ((uint16_t)(CADS_NETINFO_LED_DHCP | CADS_NETINFO_LED_BOUND))

void cads_netinfo_init(cads_view_dispatcher_t* dispatcher);

/**
 * Call from the app tree's main loop. Every 250 ms it re-reads the stack:
 * the open Network Info screen redraws when anything changed (a `lab net
 * dhcp` on the console, a lease arriving), and - when `leds_allowed` - OUT0
 * and OUT1 are set to cads_netinfo_led_bits(), leaving OUT2..15 untouched.
 * Pass false while another owner drives the whole OUT bank (the GPIO
 * screen, the light organ).
 */
void cads_netinfo_tick(uint32_t now_ms, bool leds_allowed);

/** OUT bits for the two lamps: DHCP switched on; lease bound (only with the
 *  switch on - a static address never lights D9). */
uint16_t cads_netinfo_led_bits(bool use_dhcp, bool dhcp_bound);

#endif /* CADS_NETINFO_H */
