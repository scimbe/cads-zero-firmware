/*
 * CaDS Zero - rnlab L06b (DNS-Engineering-Experiment): board entry points.
 *
 * Reached through L06: `lab 06 exp ...` and L06's DNS frame hooks, so the
 * lab's dispatcher, the hook table and the lesson list stay untouched.
 */

#ifndef RNLAB_L06B_DNS_EXPERIMENT_H
#define RNLAB_L06B_DNS_EXPERIMENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cads/cli/cli.h"
#include "l06_dns_nat_logic.h"

#ifdef __cplusplus
extern "C" {
#endif

/** `lab 06 exp <cmd> [args]`; argv[0] is the word after "exp". */
void rnlab_l06b_command(cads_cli_session_t* session, int argc, char* argv[]);

/** True once `lab 06 exp on` ran (until reset): `lab 06 help` lists it then. */
bool rnlab_l06b_enabled(void);

/** L06's TX hook saw a DNS query leave the board. */
void rnlab_l06b_note_tx(uint32_t now_ms);

/** L06's RX hook saw a DNS response (raw message); L06b parses it with its reference parser. */
void rnlab_l06b_note_rx(uint32_t now_ms, const uint8_t* msg, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* RNLAB_L06B_DNS_EXPERIMENT_H */
