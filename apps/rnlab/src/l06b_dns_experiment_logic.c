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

/* --- reference DNS parser (provided) ---------------------------------------
 * The experiment reads the TTL with its OWN parser - the reference solution of
 * Versuch 06 (rnlab_l06_parse) under another name - so it works whether or not
 * your own parser from Versuch 06 is finished. Spoiler warning: this IS the
 * solution of Versuch 06. Your own rnlab_l06_parse() is not used here. */

#define L06B_DNS_FLAG_QR 0x8000u

static inline uint16_t l06b_be16(const uint8_t* p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static inline uint32_t l06b_be32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static rnlab_dns_status_t l06b_ref_read_name(const uint8_t* msg, size_t len, size_t offset, char* out,
                                       size_t out_size, size_t* next) {
    if(!msg || !out || out_size == 0u || !next) return RNLAB_DNS_ERR_FORMAT;

    size_t pos = offset;
    size_t written = 0u;
    bool jumped = false;
    /* Too long for `out`: stop copying but keep walking to the end, so that
     * `*next` is still right - the caller may skip the name and go on with
     * the record behind it (an answer's owner name, see rnlab_l06b_ref_parse). */
    bool too_long = false;
    /* A pointer must point before `floor`, the start of the label sequence
     * it continues. Each jump lowers the floor, so the walk strictly moves
     * backwards and cannot loop - no jump counter needed. */
    size_t floor = offset;

    for(;;) {
        if(pos >= len) return RNLAB_DNS_ERR_TRUNCATED;
        uint8_t b = msg[pos];

        if((b & 0xC0u) == 0xC0u) {
            if(pos + 1u >= len) return RNLAB_DNS_ERR_TRUNCATED;
            size_t target = ((size_t)(b & 0x3Fu) << 8) | msg[pos + 1u];
            if(target >= floor) return RNLAB_DNS_ERR_NAME;
            if(!jumped) *next = pos + 2u;
            jumped = true;
            pos = target;
            floor = target;
            continue;
        }
        if((b & 0xC0u) != 0u) return RNLAB_DNS_ERR_NAME; /* 01/10: reserved */

        if(b == 0u) {
            if(!jumped) *next = pos + 1u;
            out[written] = '\0';
            return too_long ? RNLAB_DNS_ERR_NAME_LONG : RNLAB_DNS_OK;
        }

        if(pos + 1u + b > len) return RNLAB_DNS_ERR_TRUNCATED;
        /* Room for an optional dot, the label and the final NUL. */
        size_t need = (written > 0u ? 1u : 0u) + b + 1u;
        if(written + need > out_size) too_long = true;
        if(!too_long) {
            if(written > 0u) out[written++] = '.';
            for(uint8_t i = 0u; i < b; i++) {
                out[written++] = (char)msg[pos + 1u + i];
            }
        }
        pos += 1u + b;
    }
}

rnlab_dns_status_t rnlab_l06b_ref_parse(const uint8_t* msg, size_t len, rnlab_dns_reply_t* out) {
    if(!msg || !out) return RNLAB_DNS_ERR_FORMAT;
    if(len < RNLAB_DNS_HEADER_LEN) return RNLAB_DNS_ERR_TRUNCATED;

    *out = (rnlab_dns_reply_t){0};
    out->id = l06b_be16(&msg[0]);
    out->flags = l06b_be16(&msg[2]);
    out->rcode = (uint8_t)(out->flags & 0x0Fu);
    out->ancount = l06b_be16(&msg[6]);
    if((out->flags & L06B_DNS_FLAG_QR) == 0u) return RNLAB_DNS_ERR_NOT_RESPONSE;
    /* Every resolver answers exactly one question; more is legal on paper
     * but never seen, and would make "which answer belongs to what" moot. */
    if(l06b_be16(&msg[4]) != 1u) return RNLAB_DNS_ERR_FORMAT;

    size_t pos = RNLAB_DNS_HEADER_LEN;
    rnlab_dns_status_t st =
        l06b_ref_read_name(msg, len, pos, out->qname, sizeof(out->qname), &pos);
    if(st != RNLAB_DNS_OK) return st;
    if(pos + 4u > len) return RNLAB_DNS_ERR_TRUNCATED;
    out->qtype = l06b_be16(&msg[pos]);
    pos += 4u; /* type + class */

    for(uint16_t i = 0u; i < out->ancount; i++) {
        /* The owner name is only walked for validity; the question already
         * says what was asked, and CNAME chains are reported by type. */
        char owner[RNLAB_DNS_NAME_MAX];
        st = l06b_ref_read_name(msg, len, pos, owner, sizeof(owner), &pos);
        if(st == RNLAB_DNS_ERR_NAME_LONG) {
            st = RNLAB_DNS_OK; /* a long owner name is no reason to drop the record */
        }
        if(st != RNLAB_DNS_OK) return st;
        if(pos + 10u > len) return RNLAB_DNS_ERR_TRUNCATED;

        uint16_t type = l06b_be16(&msg[pos]);
        uint16_t klass = l06b_be16(&msg[pos + 2u]);
        uint32_t ttl = l06b_be32(&msg[pos + 4u]);
        uint16_t rdlength = l06b_be16(&msg[pos + 8u]);
        pos += 10u;
        if(pos + rdlength > len) return RNLAB_DNS_ERR_TRUNCATED;

        uint32_t addr = 0u;
        if(type == RNLAB_DNS_TYPE_A && klass == RNLAB_DNS_CLASS_IN) {
            if(rdlength != 4u) return RNLAB_DNS_ERR_FORMAT;
            addr = l06b_be32(&msg[pos]);
        }
        if(out->n_answers < RNLAB_DNS_ANSWERS_MAX) {
            rnlab_dns_answer_t* a = &out->answers[out->n_answers++];
            a->type = type;
            /* RFC 2181 §8: a TTL with the top bit set is treated as 0. */
            a->ttl = (ttl & 0x80000000u) ? 0u : ttl;
            a->addr = addr;
        }
        pos += rdlength;
    }
    return RNLAB_DNS_OK;
}
