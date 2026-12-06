/*
 * CaDS Zero - rnlab L06b (DNS-Engineering-Experiment): pure logic.
 * See l06b_dns_experiment_logic.h.
 */

#include "l06b_dns_experiment_logic.h"

#include "cads/toolbox/str.h"

/* --- the workload ----------------------------------------------------------
 * One cycle of an IoT device's main loop: the weather API every other step,
 * the time server, a geocoding call, an update check (CNAME, short TTL) and
 * a telemetry host that does not exist (.invalid, RFC 6761: always
 * NXDOMAIN). Five distinct names - the working set students will find. */
static const char* const l06b_cycle[10] = {
    "api.open-meteo.com",         "pool.ntp.org",
    "api.open-meteo.com",         "geocoding-api.open-meteo.com",
    "api.open-meteo.com",         "www.github.com",
    "api.open-meteo.com",         "telemetry.cads-lab.invalid",
    "api.open-meteo.com",         "telemetry.cads-lab.invalid",
};

const char* rnlab_l06b_workload_name(size_t i) {
    return l06b_cycle[i % (sizeof(l06b_cycle) / sizeof(l06b_cycle[0]))];
}

/* --- cache ----------------------------------------------------------------- */

static bool l06b_valid(const rnlab_l06b_entry_t* e, uint32_t now_ms) {
    return e->used && (int32_t)(e->expires_ms - now_ms) > 0;
}

void rnlab_l06b_cache_init(rnlab_l06b_cache_t* c, uint8_t size, rnlab_l06b_policy_t policy,
                           uint32_t min_ttl_s, uint32_t neg_ttl_s) {
    for(uint8_t i = 0u; i < RNLAB_L06B_CACHE_MAX; i++) {
        c->slot[i].used = false;
        c->slot[i].name[0] = '\0';
    }
    c->size = size > RNLAB_L06B_CACHE_MAX ? (uint8_t)RNLAB_L06B_CACHE_MAX : size;
    c->policy = policy;
    c->min_ttl_s = min_ttl_s;
    c->neg_ttl_s = neg_ttl_s;
    c->evictions = 0u;
    c->lru_missing = false;
}

rnlab_l06b_result_t rnlab_l06b_cache_lookup(rnlab_l06b_cache_t* c, const char* name,
                                            uint32_t now_ms, uint32_t* addr) {
    for(uint8_t i = 0u; i < c->size; i++) {
        rnlab_l06b_entry_t* e = &c->slot[i];
        if(!e->used || !cads_str_equal(e->name, name)) continue;
        if(!l06b_valid(e, now_ms)) {
            e->used = false; /* expired: forget it, ask again */
            return RNLAB_L06B_MISS;
        }
        e->t_used_ms = now_ms;
        *addr = e->addr;
        return e->addr ? RNLAB_L06B_HIT : RNLAB_L06B_HIT_NEG;
    }
    return RNLAB_L06B_MISS;
}

uint8_t rnlab_l06b_victim_fifo(const rnlab_l06b_cache_t* c) {
    uint8_t v = 0u;
    for(uint8_t i = 1u; i < c->size; i++) {
        if((int32_t)(c->slot[i].t_put_ms - c->slot[v].t_put_ms) < 0) v = i;
    }
    return v;
}

int rnlab_l06b_victim_lru(const rnlab_l06b_cache_t* c) {
    /* TODO(L06b, Vertiefung): den Eintrag finden, dessen letzte Nutzung
     * (t_used_ms) am laengsten zurueckliegt, und seinen Index liefern.
     * Vorbild: rnlab_l06b_victim_fifo() direkt darueber. */
    (void)c;
    return -1;
}

void rnlab_l06b_cache_put(rnlab_l06b_cache_t* c, const char* name, uint32_t addr, uint32_t ttl_s,
                          uint32_t now_ms) {
    if(c->size == 0u) return;
    uint32_t life_s;
    if(addr == 0u) {
        life_s = c->neg_ttl_s;
    } else {
        life_s = ttl_s < c->min_ttl_s ? c->min_ttl_s : ttl_s;
    }
    if(life_s == 0u) return;
    if(life_s > 86400u) life_s = 86400u; /* keeps expires_ms well inside int32 */

    /* Same name: refresh. Else the first free or expired slot. */
    int slot = -1;
    for(uint8_t i = 0u; i < c->size; i++) {
        if(c->slot[i].used && cads_str_equal(c->slot[i].name, name)) {
            slot = i;
            break;
        }
    }
    for(uint8_t i = 0u; slot < 0 && i < c->size; i++) {
        if(!l06b_valid(&c->slot[i], now_ms)) slot = i;
    }
    if(slot < 0) {
        /* Full of valid entries: the policy decides who goes. */
        int v = -1;
        if(c->policy == RNLAB_L06B_LRU) {
            v = rnlab_l06b_victim_lru(c);
            c->lru_missing = v < 0;
        }
        if(v < 0 || v >= (int)c->size) v = rnlab_l06b_victim_fifo(c);
        slot = v;
        c->evictions++;
    }

    rnlab_l06b_entry_t* e = &c->slot[slot];
    e->used = true;
    cads_str_copy(e->name, sizeof(e->name), name);
    e->addr = addr;
    e->t_put_ms = now_ms;
    e->t_used_ms = now_ms;
    e->expires_ms = now_ms + life_s * 1000u;
}

uint8_t rnlab_l06b_cache_count(const rnlab_l06b_cache_t* c, uint32_t now_ms) {
    uint8_t n = 0u;
    for(uint8_t i = 0u; i < c->size; i++) {
        if(l06b_valid(&c->slot[i], now_ms)) n++;
    }
    return n;
}

/* --- statistics ------------------------------------------------------------ */

uint32_t rnlab_l06b_percentile(uint32_t* v, size_t n, uint32_t pct) {
    if(n == 0u) return 0u;
    if(pct < 1u) pct = 1u;
    if(pct > 100u) pct = 100u;
    for(size_t i = 1u; i < n; i++) { /* insertion sort: n <= 50 */
        uint32_t x = v[i];
        size_t j = i;
        while(j > 0u && v[j - 1u] > x) {
            v[j] = v[j - 1u];
            j--;
        }
        v[j] = x;
    }
    size_t rank = (pct * n + 99u) / 100u; /* ceil(pct/100 * n), 1-based */
    return v[rank - 1u];
}
