/*
 * CaDS Zero - rnlab L06b (DNS-Engineering-Experiment): pure logic.
 *
 * `lab 06 exp` lets a fixed, IoT-like workload resolve the same five names
 * again and again - first with what the firmware ships (lwIP's resolver
 * with DNS_TABLE_SIZE 1, i.e. one remembered name), then with a small
 * board-side cache in front of lwIP whose knobs the students turn from the
 * serial console: number of slots, eviction policy, a TTL floor and
 * negative caching (RFC 2308).
 *
 *   lookup(name) ── hit ──────────────────────────────> address, 0 ms, no packet
 *        │
 *        └─ miss ─> dns_gethostbyname() ─> answer ─> put(name, addr, TTL)
 *
 * Everything here is host-tested (tests/unit/test_rnlab_l06b.c). The only
 * part left to the students is the deep dive rnlab_l06b_victim_lru()
 * (TODO(L06b)); until it exists the cache falls back to FIFO and says so.
 */

#ifndef RNLAB_L06B_DNS_EXPERIMENT_LOGIC_H
#define RNLAB_L06B_DNS_EXPERIMENT_LOGIC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "l06_dns_nat_logic.h" /* RNLAB_DNS_NAME_MAX */

#ifdef __cplusplus
extern "C" {
#endif

/** Most slots the console accepts (`lab 06 exp set cache 0..8`). */
#define RNLAB_L06B_CACHE_MAX 8u
/** Lookups per run of the workload. */
#define RNLAB_L06B_WORKLOAD_LEN 50u
/** Distinct names in the workload. */
#define RNLAB_L06B_NAMES 5u

typedef enum {
    RNLAB_L06B_FIFO = 0, /**< evict the entry that came in first */
    RNLAB_L06B_LRU,      /**< evict the entry used longest ago (deep dive) */
} rnlab_l06b_policy_t;

typedef struct {
    bool used;
    char name[RNLAB_DNS_NAME_MAX];
    uint32_t addr;       /**< 0 = negative entry ("name does not exist") */
    uint32_t t_put_ms;   /**< when it was stored (FIFO order) */
    uint32_t t_used_ms;  /**< last hit or store (LRU order) */
    uint32_t expires_ms; /**< valid while (int32_t)(expires_ms - now) > 0 */
} rnlab_l06b_entry_t;

typedef struct {
    rnlab_l06b_entry_t slot[RNLAB_L06B_CACHE_MAX];
    uint8_t size; /**< slots in use by configuration, 0 = no board cache */
    rnlab_l06b_policy_t policy;
    uint32_t min_ttl_s; /**< TTL floor, 0 = take the TTL as it comes */
    uint32_t neg_ttl_s; /**< keep "does not exist" this long, 0 = never */
    uint32_t evictions; /**< valid entries thrown out to make room */
    bool lru_missing;   /**< LRU asked for, rnlab_l06b_victim_lru() not there */
} rnlab_l06b_cache_t;

typedef enum {
    RNLAB_L06B_MISS = 0, /**< not there (or expired): ask the network */
    RNLAB_L06B_HIT,      /**< valid address */
    RNLAB_L06B_HIT_NEG,  /**< valid negative entry: name does not exist */
} rnlab_l06b_result_t;

/** Empty cache with the given knobs; `size` is clamped to RNLAB_L06B_CACHE_MAX. */
void rnlab_l06b_cache_init(rnlab_l06b_cache_t* c, uint8_t size, rnlab_l06b_policy_t policy,
                           uint32_t min_ttl_s, uint32_t neg_ttl_s);

/**
 * Look `name` up at time `now_ms`. A hit sets `*addr` (0 for a negative
 * hit) and marks the entry as used now. An expired entry counts as a miss
 * and is freed. Provided.
 */
rnlab_l06b_result_t rnlab_l06b_cache_lookup(rnlab_l06b_cache_t* c, const char* name,
                                            uint32_t now_ms, uint32_t* addr);

/**
 * Store an answer. `addr` 0 stores a negative entry (only if neg_ttl_s > 0,
 * for neg_ttl_s seconds); otherwise the entry lives max(ttl_s, min_ttl_s)
 * seconds, and an effective TTL of 0 is not stored at all. The same name
 * is refreshed in place; else a free or expired slot, else the policy's
 * victim. Provided.
 */
void rnlab_l06b_cache_put(rnlab_l06b_cache_t* c, const char* name, uint32_t addr, uint32_t ttl_s,
                          uint32_t now_ms);

/** Valid entries at `now_ms`. Provided. */
uint8_t rnlab_l06b_cache_count(const rnlab_l06b_cache_t* c, uint32_t now_ms);

/** FIFO victim among the `size` slots, all of them valid: smallest t_put_ms. Provided. */
uint8_t rnlab_l06b_victim_fifo(const rnlab_l06b_cache_t* c);

/**
 * TODO(L06b, Vertiefung): LRU victim among the `size` slots, all of them
 * valid: the entry whose last use (t_used_ms) lies furthest back. Times
 * are uint32_t milliseconds that wrap after ~49 days - compare like the
 * rest of this file: (int32_t)(a - b) < 0 means "a before b".
 * Return the slot index, or -1 while not implemented (then the cache uses
 * FIFO and `lab 06 exp` says so).
 */
int rnlab_l06b_victim_lru(const rnlab_l06b_cache_t* c);

/** Name the workload resolves at step `i` (0 .. RNLAB_L06B_WORKLOAD_LEN-1). Provided. */
const char* rnlab_l06b_workload_name(size_t i);

/**
 * Nearest-rank percentile (1..100) of v[0..n-1]; sorts `v` in place.
 * Returns 0 for n == 0. Provided.
 */
uint32_t rnlab_l06b_percentile(uint32_t* v, size_t n, uint32_t pct);

/**
 * Reference DNS reply parser for the experiment: the solution of Versuch 06
 * (same contract as rnlab_l06_parse in l06_dns_nat_logic.h). Provided.
 */
rnlab_dns_status_t rnlab_l06b_ref_parse(const uint8_t* msg, size_t len, rnlab_dns_reply_t* out);

#ifdef __cplusplus
}
#endif

#endif /* RNLAB_L06B_DNS_EXPERIMENT_LOGIC_H */
