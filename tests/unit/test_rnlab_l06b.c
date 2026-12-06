/* rnlab L06b (DNS-Engineering-Experiment): host tests for
 * l06b_dns_experiment_logic.c.
 *
 * Built twice (tests/unit/CMakeLists.txt): test_rnlab_l06b (label rnlab)
 * covers what is provided - cache, TTL floor, negative caching, FIFO,
 * workload, percentiles - and is green on praktikum/start. test_rnlab_l06b_lru
 * (RNLAB_L06B_VERTIEFUNG, label rnlab-L06-vertiefung) adds the deep dive
 * rnlab_l06b_victim_lru(), red until the students write it. */

#include <string.h>

#include "unity.h"

#include "l06b_dns_experiment_logic.h"

#ifndef RNLAB_L06B_VERTIEFUNG
#define RNLAB_L06B_VERTIEFUNG 0
#endif

static rnlab_l06b_cache_t c;

void setUp(void) {
    memset(&c, 0xA5, sizeof(c)); /* CCM on the board is not zeroed either */
}

void tearDown(void) {
}

static rnlab_l06b_result_t look(const char* name, uint32_t now, uint32_t* addr) {
    *addr = 0xDEADBEEFu;
    return rnlab_l06b_cache_lookup(&c, name, now, addr);
}

/* --- provided: cache ------------------------------------------------------- */

void test_init_clamps_size_and_is_empty(void) {
    rnlab_l06b_cache_init(&c, 200u, RNLAB_L06B_FIFO, 0u, 0u);
    TEST_ASSERT_EQUAL_UINT8(RNLAB_L06B_CACHE_MAX, c.size);
    TEST_ASSERT_EQUAL_UINT8(0u, rnlab_l06b_cache_count(&c, 0u));
    uint32_t a;
    TEST_ASSERT_EQUAL(RNLAB_L06B_MISS, look("a.example", 0u, &a));
}

void test_size_zero_stores_nothing(void) {
    rnlab_l06b_cache_init(&c, 0u, RNLAB_L06B_FIFO, 300u, 300u);
    rnlab_l06b_cache_put(&c, "a.example", 0x01020304u, 300u, 0u);
    uint32_t a;
    TEST_ASSERT_EQUAL(RNLAB_L06B_MISS, look("a.example", 1u, &a));
}

void test_hit_until_ttl_then_miss(void) {
    rnlab_l06b_cache_init(&c, 4u, RNLAB_L06B_FIFO, 0u, 0u);
    rnlab_l06b_cache_put(&c, "a.example", 0x01020304u, 10u, 1000u);
    uint32_t a;
    TEST_ASSERT_EQUAL(RNLAB_L06B_HIT, look("a.example", 10999u, &a));
    TEST_ASSERT_EQUAL_HEX32(0x01020304u, a);
    TEST_ASSERT_EQUAL(RNLAB_L06B_MISS, look("a.example", 11000u, &a));
    TEST_ASSERT_EQUAL_UINT8(0u, rnlab_l06b_cache_count(&c, 11000u));
}

void test_names_are_exact(void) {
    rnlab_l06b_cache_init(&c, 4u, RNLAB_L06B_FIFO, 0u, 0u);
    rnlab_l06b_cache_put(&c, "a.example", 0x01020304u, 10u, 0u);
    uint32_t a;
    TEST_ASSERT_EQUAL(RNLAB_L06B_MISS, look("b.example", 1u, &a));
    TEST_ASSERT_EQUAL(RNLAB_L06B_MISS, look("a.exampl", 1u, &a));
}

void test_ttl_zero_is_not_stored(void) {
    rnlab_l06b_cache_init(&c, 4u, RNLAB_L06B_FIFO, 0u, 0u);
    rnlab_l06b_cache_put(&c, "a.example", 0x01020304u, 0u, 0u);
    TEST_ASSERT_EQUAL_UINT8(0u, rnlab_l06b_cache_count(&c, 0u));
}

void test_min_ttl_raises_short_ttls_only(void) {
    rnlab_l06b_cache_init(&c, 4u, RNLAB_L06B_FIFO, 60u, 0u);
    rnlab_l06b_cache_put(&c, "short.example", 0x01010101u, 5u, 0u);
    rnlab_l06b_cache_put(&c, "long.example", 0x02020202u, 600u, 0u);
    uint32_t a;
    TEST_ASSERT_EQUAL(RNLAB_L06B_HIT, look("short.example", 59999u, &a));
    TEST_ASSERT_EQUAL(RNLAB_L06B_MISS, look("short.example", 60000u, &a));
    TEST_ASSERT_EQUAL(RNLAB_L06B_HIT, look("long.example", 599999u, &a));
    /* the floor also rescues a TTL of 0 */
    rnlab_l06b_cache_put(&c, "zero.example", 0x03030303u, 0u, 0u);
    TEST_ASSERT_EQUAL(RNLAB_L06B_HIT, look("zero.example", 1u, &a));
}

void test_negative_entries_only_when_enabled(void) {
    uint32_t a;
    rnlab_l06b_cache_init(&c, 4u, RNLAB_L06B_FIFO, 0u, 0u);
    rnlab_l06b_cache_put(&c, "nx.invalid", 0u, 0u, 0u);
    TEST_ASSERT_EQUAL(RNLAB_L06B_MISS, look("nx.invalid", 1u, &a));

    rnlab_l06b_cache_init(&c, 4u, RNLAB_L06B_FIFO, 3600u, 30u);
    rnlab_l06b_cache_put(&c, "nx.invalid", 0u, 0u, 0u);
    TEST_ASSERT_EQUAL(RNLAB_L06B_HIT_NEG, look("nx.invalid", 29999u, &a));
    TEST_ASSERT_EQUAL_HEX32(0u, a);
    /* neg_ttl, not min_ttl, decides */
    TEST_ASSERT_EQUAL(RNLAB_L06B_MISS, look("nx.invalid", 30000u, &a));
}

void test_same_name_is_refreshed_in_place(void) {
    rnlab_l06b_cache_init(&c, 2u, RNLAB_L06B_FIFO, 0u, 0u);
    rnlab_l06b_cache_put(&c, "a.example", 0x01010101u, 10u, 0u);
    rnlab_l06b_cache_put(&c, "a.example", 0x02020202u, 10u, 5000u);
    TEST_ASSERT_EQUAL_UINT8(1u, rnlab_l06b_cache_count(&c, 5000u));
    uint32_t a;
    TEST_ASSERT_EQUAL(RNLAB_L06B_HIT, look("a.example", 14999u, &a));
    TEST_ASSERT_EQUAL_HEX32(0x02020202u, a);
    TEST_ASSERT_EQUAL_UINT32(0u, c.evictions);
}

void test_fifo_evicts_first_stored_even_if_hot(void) {
    rnlab_l06b_cache_init(&c, 2u, RNLAB_L06B_FIFO, 0u, 0u);
    uint32_t a;
    rnlab_l06b_cache_put(&c, "hot.example", 1u, 100u, 0u);
    rnlab_l06b_cache_put(&c, "cold.example", 2u, 100u, 10u);
    TEST_ASSERT_EQUAL(RNLAB_L06B_HIT, look("hot.example", 20u, &a)); /* used, still first in */
    rnlab_l06b_cache_put(&c, "new.example", 3u, 100u, 30u);
    TEST_ASSERT_EQUAL(RNLAB_L06B_MISS, look("hot.example", 40u, &a));
    TEST_ASSERT_EQUAL(RNLAB_L06B_HIT, look("cold.example", 40u, &a));
    TEST_ASSERT_EQUAL_UINT32(1u, c.evictions);
}

void test_expired_slot_is_reused_before_evicting(void) {
    rnlab_l06b_cache_init(&c, 2u, RNLAB_L06B_FIFO, 0u, 0u);
    rnlab_l06b_cache_put(&c, "old.example", 1u, 100u, 0u);  /* valid long */
    rnlab_l06b_cache_put(&c, "brief.example", 2u, 1u, 10u); /* gone at 1010 */
    rnlab_l06b_cache_put(&c, "new.example", 3u, 100u, 2000u);
    uint32_t a;
    TEST_ASSERT_EQUAL(RNLAB_L06B_HIT, look("old.example", 2000u, &a));
    TEST_ASSERT_EQUAL(RNLAB_L06B_HIT, look("new.example", 2000u, &a));
    TEST_ASSERT_EQUAL_UINT32(0u, c.evictions);
}

void test_times_wrap_around(void) {
    rnlab_l06b_cache_init(&c, 2u, RNLAB_L06B_FIFO, 0u, 0u);
    uint32_t t0 = 0xFFFFF000u; /* ~4 s before the 49-day wrap */
    rnlab_l06b_cache_put(&c, "a.example", 1u, 10u, t0);
    rnlab_l06b_cache_put(&c, "b.example", 2u, 10u, t0 + 5000u); /* after the wrap */
    uint32_t a;
    TEST_ASSERT_EQUAL(RNLAB_L06B_HIT, look("a.example", t0 + 9999u, &a));
    rnlab_l06b_cache_put(&c, "c.example", 3u, 10u, t0 + 6000u); /* FIFO: a goes */
    TEST_ASSERT_EQUAL(RNLAB_L06B_MISS, look("a.example", t0 + 6001u, &a));
    TEST_ASSERT_EQUAL(RNLAB_L06B_HIT, look("b.example", t0 + 6001u, &a));
}

void test_lru_without_implementation_falls_back_to_fifo(void) {
    rnlab_l06b_cache_init(&c, 2u, RNLAB_L06B_LRU, 0u, 0u);
    if(rnlab_l06b_victim_lru(&c) >= 0) {
        TEST_IGNORE_MESSAGE("LRU implementiert - Rueckfall nicht pruefbar");
    }
    rnlab_l06b_cache_put(&c, "a.example", 1u, 100u, 0u);
    rnlab_l06b_cache_put(&c, "b.example", 2u, 100u, 10u);
    rnlab_l06b_cache_put(&c, "c.example", 3u, 100u, 20u);
    TEST_ASSERT_TRUE(c.lru_missing);
    uint32_t a;
    TEST_ASSERT_EQUAL(RNLAB_L06B_MISS, look("a.example", 30u, &a));
}

/* --- provided: workload and statistics ------------------------------------- */

void test_workload_has_five_names_one_of_them_invalid(void) {
    const char* seen[10];
    size_t n = 0u;
    bool invalid = false;
    for(size_t i = 0u; i < RNLAB_L06B_WORKLOAD_LEN; i++) {
        const char* name = rnlab_l06b_workload_name(i);
        TEST_ASSERT_NOT_NULL(name);
        TEST_ASSERT_TRUE(strlen(name) < RNLAB_DNS_NAME_MAX);
        size_t len = strlen(name);
        if(len > 8u && strcmp(name + len - 8u, ".invalid") == 0) invalid = true;
        bool known = false;
        for(size_t k = 0u; k < n; k++) known = known || strcmp(seen[k], name) == 0;
        if(!known) seen[n++] = name;
    }
    TEST_ASSERT_EQUAL_size_t(RNLAB_L06B_NAMES, n);
    TEST_ASSERT_TRUE(invalid);
    /* never the same name twice in a row: lwIP's one slot never helps */
    for(size_t i = 1u; i < RNLAB_L06B_WORKLOAD_LEN; i++) {
        TEST_ASSERT_TRUE(strcmp(rnlab_l06b_workload_name(i), rnlab_l06b_workload_name(i - 1u)) != 0);
    }
}

void test_percentile_nearest_rank(void) {
    uint32_t v[10] = {50, 10, 40, 20, 30, 100, 90, 60, 80, 70};
    TEST_ASSERT_EQUAL_UINT32(50u, rnlab_l06b_percentile(v, 10u, 50u));
    TEST_ASSERT_EQUAL_UINT32(100u, rnlab_l06b_percentile(v, 10u, 95u));
    TEST_ASSERT_EQUAL_UINT32(90u, rnlab_l06b_percentile(v, 10u, 90u));
    TEST_ASSERT_EQUAL_UINT32(10u, rnlab_l06b_percentile(v, 10u, 1u));
    TEST_ASSERT_EQUAL_UINT32(10u, v[0]); /* sorted in place */
    uint32_t one[1] = {7};
    TEST_ASSERT_EQUAL_UINT32(7u, rnlab_l06b_percentile(one, 1u, 50u));
    TEST_ASSERT_EQUAL_UINT32(0u, rnlab_l06b_percentile(one, 0u, 50u));
}

/* The experiment in miniature: every miss is one query on the wire (the
 * network answers instantly with TTL 300, NXDOMAIN for .invalid). */
static uint32_t queries_for(uint8_t size, rnlab_l06b_policy_t policy, uint32_t neg) {
    rnlab_l06b_cache_init(&c, size, policy, 0u, neg);
    uint32_t q = 0u;
    for(size_t i = 0u; i < RNLAB_L06B_WORKLOAD_LEN; i++) {
        const char* name = rnlab_l06b_workload_name(i);
        uint32_t now = (uint32_t)i * 200u, a;
        if(rnlab_l06b_cache_lookup(&c, name, now, &a) != RNLAB_L06B_MISS) continue;
        q++;
        size_t len = strlen(name);
        bool nx = len > 8u && strcmp(name + len - 8u, ".invalid") == 0;
        rnlab_l06b_cache_put(&c, name, nx ? 0u : 0x0A000001u, 300u, now);
    }
    return q;
}

void test_working_set_knee(void) {
    TEST_ASSERT_EQUAL_UINT32(50u, queries_for(0u, RNLAB_L06B_FIFO, 0u));
    /* without negative caching the .invalid name is asked every time */
    TEST_ASSERT_EQUAL_UINT32(4u + 10u, queries_for(8u, RNLAB_L06B_FIFO, 0u));
    /* the whole working set fits: only the cold misses remain */
    TEST_ASSERT_EQUAL_UINT32(5u, queries_for(5u, RNLAB_L06B_FIFO, 60u));
    TEST_ASSERT_EQUAL_UINT32(5u, queries_for(8u, RNLAB_L06B_FIFO, 60u));
    /* one slot short of the working set: FIFO keeps throwing out the hot name */
    uint32_t fifo4 = queries_for(4u, RNLAB_L06B_FIFO, 60u);
    TEST_ASSERT_TRUE(fifo4 > 5u);
}

/* --- deep dive: LRU (TODO(L06b)) ------------------------------------------- */

#if RNLAB_L06B_VERTIEFUNG
void test_lru_victim_is_least_recently_used(void) {
    rnlab_l06b_cache_init(&c, 3u, RNLAB_L06B_LRU, 0u, 0u);
    uint32_t a;
    rnlab_l06b_cache_put(&c, "a.example", 1u, 100u, 0u);
    rnlab_l06b_cache_put(&c, "b.example", 2u, 100u, 10u);
    rnlab_l06b_cache_put(&c, "c.example", 3u, 100u, 20u);
    look("a.example", 30u, &a); /* a is hot now, b is the coldest */
    int v = rnlab_l06b_victim_lru(&c);
    TEST_ASSERT_TRUE(v >= 0 && v < 3);
    TEST_ASSERT_EQUAL_STRING("b.example", c.slot[v].name);
}

void test_lru_keeps_the_hot_name(void) {
    rnlab_l06b_cache_init(&c, 2u, RNLAB_L06B_LRU, 0u, 0u);
    uint32_t a;
    rnlab_l06b_cache_put(&c, "hot.example", 1u, 100u, 0u);
    rnlab_l06b_cache_put(&c, "cold.example", 2u, 100u, 10u);
    look("hot.example", 20u, &a);
    rnlab_l06b_cache_put(&c, "new.example", 3u, 100u, 30u);
    TEST_ASSERT_FALSE(c.lru_missing);
    TEST_ASSERT_EQUAL(RNLAB_L06B_HIT, look("hot.example", 40u, &a));
    TEST_ASSERT_EQUAL(RNLAB_L06B_MISS, look("cold.example", 40u, &a));
}

void test_lru_across_the_wrap(void) {
    rnlab_l06b_cache_init(&c, 2u, RNLAB_L06B_LRU, 0u, 0u);
    uint32_t t0 = 0xFFFFFF00u, a;
    rnlab_l06b_cache_put(&c, "a.example", 1u, 100u, t0);
    rnlab_l06b_cache_put(&c, "b.example", 2u, 100u, t0 + 0x80u);
    look("a.example", t0 + 0x200u, &a); /* a used after the wrap: b is older */
    int v = rnlab_l06b_victim_lru(&c);
    TEST_ASSERT_TRUE(v >= 0 && v < 2);
    TEST_ASSERT_EQUAL_STRING("b.example", c.slot[v].name);
}

void test_lru_beats_fifo_one_slot_short(void) {
    uint32_t fifo4 = queries_for(4u, RNLAB_L06B_FIFO, 60u);
    uint32_t lru4 = queries_for(4u, RNLAB_L06B_LRU, 60u);
    TEST_ASSERT_TRUE(lru4 < fifo4);
}
#endif

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_init_clamps_size_and_is_empty);
    RUN_TEST(test_size_zero_stores_nothing);
    RUN_TEST(test_hit_until_ttl_then_miss);
    RUN_TEST(test_names_are_exact);
    RUN_TEST(test_ttl_zero_is_not_stored);
    RUN_TEST(test_min_ttl_raises_short_ttls_only);
    RUN_TEST(test_negative_entries_only_when_enabled);
    RUN_TEST(test_same_name_is_refreshed_in_place);
    RUN_TEST(test_fifo_evicts_first_stored_even_if_hot);
    RUN_TEST(test_expired_slot_is_reused_before_evicting);
    RUN_TEST(test_times_wrap_around);
    RUN_TEST(test_lru_without_implementation_falls_back_to_fifo);
    RUN_TEST(test_workload_has_five_names_one_of_them_invalid);
    RUN_TEST(test_percentile_nearest_rank);
    RUN_TEST(test_working_set_knee);
#if RNLAB_L06B_VERTIEFUNG
    RUN_TEST(test_lru_victim_is_least_recently_used);
    RUN_TEST(test_lru_keeps_the_hot_name);
    RUN_TEST(test_lru_across_the_wrap);
    RUN_TEST(test_lru_beats_fifo_one_slot_short);
#endif
    return UNITY_END();
}
