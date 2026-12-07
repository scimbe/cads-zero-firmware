/*
 * CaDS Zero - rnlab L06b (DNS-Engineering-Experiment): board integration.
 *
 * `lab 06 exp on` unlocks it (RAM only, off again after a reset). `run`
 * plays the IoT workload (l06b_dns_experiment_logic.c) RNLAB_L06B_WORKLOAD_LEN
 * times through the board cache and lwIP, cold every run, and prints one
 * CSV line per run plus the medians. Packets are counted where they leave:
 * L06's TX hook calls rnlab_l06b_note_tx() for every DNS query, retries
 * included. While a query is in flight OUT15 (green LED D23) is lit, so a
 * run that keeps asking the network visibly flickers.
 */

#include "l06b_dns_experiment.h"

#include "cads/net/net.h"
#include "cads/toolbox/fmt.h"
#include "cads/toolbox/str.h"
#include "cads_hal.h"
#include "l06b_dns_experiment_logic.h"
#include "lwip/dns.h"
#include "lwip/ip_addr.h"
#include "rnlab/rnlab_lesson.h"
#include "rnlab_args_logic.h"

#define L06B_TIMEOUT_MS 15000u   /* lwIP gives up after ~6.5 s */
#define L06B_TTL_ASSUMED_S 60u   /* only if an answer carries no A record TTL */
#define L06B_GAP_MAX_MS 400u     /* rnlab.py ends a command after 0.5 s of silence */
#define L06B_RUNS_MAX 10u
#define L06B_LED 0x8000u         /* OUT15 = PE7 = green LED D23 */
/* Reference resolver while the experiment is on: the same TTLs and the same
 * path (board -> NAT of the laptop -> resolver) on macOS, Linux and Windows.
 * The laptop's own DNS forwarder differs per OS (macOS does not answer the
 * board, Windows ICS answers with TTL 0), so it is no control variable. */
#define L06B_REF_SERVER 0x01010101u /* 1.1.1.1 */

static bool l06b_on;
static uint32_t l06b_saved_server; /* restored by `off`; also `set server dhcp` */
/* The experiment's resolver; `set server <ip>` if the network blocks 1.1.1.1.
 * Survives `reset` (it is a property of the network, not a knob). */
static uint32_t l06b_ref_server = L06B_REF_SERVER;

static struct {
    uint8_t size;
    rnlab_l06b_policy_t policy;
    uint32_t min_ttl_s;
    uint32_t neg_ttl_s;
    uint32_t gap_ms;
} l06b_cfg;

/* 8 x ~84 B: CPU-only, re-initialised before every run. */
RNLAB_CCM static rnlab_l06b_cache_t l06b_cache;

static struct {
    bool running;
    uint32_t tx;           /* DNS queries sent during this run */
    uint32_t t_rx_ms;      /* last response */
    bool rx_seen;
    rnlab_dns_status_t status;
    uint8_t rcode;
    bool ttl_ok;           /* last answer with a TTL, kept across NXDOMAIN */
    uint32_t ttl_s;
    uint32_t t_ttl_ms;
    char qname[RNLAB_DNS_NAME_MAX];
} l06b_net;

static struct {
    uint32_t gen;
    bool done;
    uint32_t addr;
} l06b_query;

static void l06b_defaults(void) {
    l06b_cfg.size = 0u;
    l06b_cfg.policy = RNLAB_L06B_FIFO;
    l06b_cfg.min_ttl_s = 0u;
    l06b_cfg.neg_ttl_s = 0u;
    l06b_cfg.gap_ms = 200u;
}

bool rnlab_l06b_enabled(void) {
    return l06b_on;
}

static void l06b_led(bool on) {
    uint16_t out = cads_hal_adapter_outputs_state();
    cads_hal_adapter_outputs(on ? (uint16_t)(out | L06B_LED) : (uint16_t)(out & ~L06B_LED));
}

void rnlab_l06b_note_tx(uint32_t now_ms) {
    (void)now_ms;
    if(!l06b_net.running) return;
    l06b_net.tx++;
    l06b_led(true);
}

void rnlab_l06b_note_rx(uint32_t now_ms, const uint8_t* msg, size_t len) {
    if(!l06b_net.running) return;
    /* The experiment parses with its own reference parser (the solution of
     * Versuch 06), so it measures real TTLs even if rnlab_l06_parse() is open. */
    static rnlab_dns_reply_t ref;
    rnlab_dns_status_t status = rnlab_l06b_ref_parse(msg, len, &ref);
    const rnlab_dns_reply_t* reply = &ref;
    l06b_net.rx_seen = true;
    l06b_net.t_rx_ms = now_ms;
    l06b_net.status = status;
    uint32_t ttl;
    if(status == RNLAB_DNS_OK && rnlab_l06_min_ttl(reply, &ttl)) {
        /* lwIP keeps exactly this answer in its table, so a later '~' for
         * the same name may use it too. NXDOMAIN does not overwrite it. */
        l06b_net.rcode = reply->rcode;
        cads_str_copy(l06b_net.qname, sizeof(l06b_net.qname), reply->qname);
        l06b_net.ttl_ok = true;
        l06b_net.ttl_s = ttl;
        l06b_net.t_ttl_ms = now_ms;
    }
    l06b_led(false);
}

/* --- output helpers ------------------------------------------------------- */

static void w(cads_cli_session_t* s, const char* text) {
    cads_cli_write(s, text);
}

static void wu(cads_cli_session_t* s, uint32_t v) {
    cads_cli_write_uint(s, v);
}

static void w_ip(cads_cli_session_t* s, uint32_t ip) {
    char buf[16];
    if(ip == 0u) {
        w(s, "-");
        return;
    }
    cads_fmt_ipv4(buf, sizeof(buf), ip);
    w(s, buf);
}

static uint32_t l06b_server(void) {
    const ip_addr_t* server = dns_getserver(0u);
    if(!server || ip_addr_isany(server)) return 0u;
    return lwip_ntohl(ip4_addr_get_u32(ip_2_ip4(server)));
}

static void l06b_set_server(uint32_t ip) {
    ip_addr_t a;
    ip_addr_set_ip4_u32(&a, lwip_htonl(ip));
    dns_setserver(0u, ip ? &a : NULL);
}

/* --- commands ------------------------------------------------------------- */

static void l06b_cmd_help(cads_cli_session_t* s) {
    w(s, "lab 06 exp                 Einstellungen anzeigen\r\n"
         "lab 06 exp run [n]         Lastprofil n-mal (1..10, Standard 3), CSV\r\n"
         "lab 06 exp set cache <n>   Board-Cache: 0..8 Eintraege (0 = nur lwIP)\r\n"
         "lab 06 exp set policy <p>  fifo | lru (lru: Vertiefung)\r\n"
         "lab 06 exp set minttl <s>  TTL-Untergrenze in s (0 = TTL wie geliefert)\r\n"
         "lab 06 exp set neg <s>     NXDOMAIN merken, s (0 = aus)\r\n"
         "lab 06 exp set gap <ms>    Pause zwischen Anfragen, 0..400\r\n"
         "lab 06 exp names           die Namen des Lastprofils\r\n"
         "lab 06 exp cache           Inhalt des Board-Caches\r\n"
         "lab 06 exp set server <ip> DNS-Server des Experiments (Standard 1.1.1.1, dhcp)\r\n"
         "lab 06 exp reset           Ausgangszustand (Server bleibt)\r\n"
         "lab 06 exp off             Experiment ausschalten\r\n");
}

static void l06b_cmd_show(cads_cli_session_t* s) {
    w(s, "cache ");
    wu(s, l06b_cfg.size);
    w(s, l06b_cfg.size == 0u ? " (nur lwIP, DNS_TABLE_SIZE " : " (+ lwIP ");
    wu(s, DNS_TABLE_SIZE);
    w(s, "), policy ");
    w(s, l06b_cfg.policy == RNLAB_L06B_LRU ? "lru" : "fifo");
    w(s, "\r\nminttl ");
    wu(s, l06b_cfg.min_ttl_s);
    w(s, " s, neg ");
    wu(s, l06b_cfg.neg_ttl_s);
    w(s, " s, gap ");
    wu(s, l06b_cfg.gap_ms);
    w(s, " ms\r\nDNS-Server: ");
    w_ip(s, l06b_server());
    w(s, "\r\n");
}

static void l06b_cmd_set(cads_cli_session_t* s, int argc, char* argv[]) {
    if(argc != 3) {
        w(s, "? Aufruf: lab 06 exp set <cache|policy|minttl|neg|gap> <wert>\r\n");
        return;
    }
    const char* key = argv[1];
    const char* val = argv[2];
    if(cads_str_equal(key, "policy")) {
        if(cads_str_equal(val, "fifo")) {
            l06b_cfg.policy = RNLAB_L06B_FIFO;
        } else if(cads_str_equal(val, "lru")) {
            l06b_cfg.policy = RNLAB_L06B_LRU;
        } else {
            w(s, "? policy: fifo oder lru\r\n");
            return;
        }
        l06b_cmd_show(s);
        return;
    }
    if(cads_str_equal(key, "server")) {
        uint32_t ip;
        if(cads_str_equal(val, "dhcp")) {
            ip = l06b_saved_server; /* what the board had before `on` */
        } else if(!rnlab_parse_ipv4(val, &ip) || ip == 0u) {
            w(s, "? server: IPv4-Adresse oder dhcp, z.B. 9.9.9.9\r\n");
            return;
        }
        l06b_ref_server = ip;
        l06b_set_server(ip);
        l06b_cmd_show(s);
        return;
    }

    uint32_t v;
    const char* end = NULL;
    if(!cads_str_to_uint(val, &v, &end) || (end && *end != '\0')) {
        w(s, "? Wert muss eine Zahl sein\r\n");
        return;
    }
    if(cads_str_equal(key, "cache")) {
        if(v > RNLAB_L06B_CACHE_MAX) {
            w(s, "? cache: 0..8\r\n");
            return;
        }
        l06b_cfg.size = (uint8_t)v;
    } else if(cads_str_equal(key, "minttl")) {
        if(v > 86400u) {
            w(s, "? minttl: 0..86400\r\n");
            return;
        }
        l06b_cfg.min_ttl_s = v;
    } else if(cads_str_equal(key, "neg")) {
        if(v > 3600u) {
            w(s, "? neg: 0..3600\r\n");
            return;
        }
        l06b_cfg.neg_ttl_s = v;
    } else if(cads_str_equal(key, "gap")) {
        if(v > L06B_GAP_MAX_MS) {
            w(s, "? gap: 0..400\r\n");
            return;
        }
        l06b_cfg.gap_ms = v;
    } else {
        w(s, "? unbekannt: cache, policy, minttl, neg, gap\r\n");
        return;
    }
    l06b_cmd_show(s);
}

static void l06b_cmd_names(cads_cli_session_t* s) {
    w(s, "Zyklus aus 10 Anfragen, ");
    wu(s, RNLAB_L06B_WORKLOAD_LEN / 10u);
    w(s, "x pro Lauf:\r\n");
    for(size_t i = 0u; i < 10u; i++) {
        w(s, "  ");
        wu(s, (uint32_t)i);
        w(s, "  ");
        w(s, rnlab_l06b_workload_name(i));
        w(s, "\r\n");
    }
}

static void l06b_cmd_cache(cads_cli_session_t* s) {
    uint32_t now = cads_hal_ticks_ms();
    if(rnlab_l06b_cache_count(&l06b_cache, now) == 0u) {
        w(s, "Board-Cache leer (cache 0, oder noch kein Lauf)\r\n");
        return;
    }
    for(uint8_t i = 0u; i < l06b_cache.size; i++) {
        const rnlab_l06b_entry_t* e = &l06b_cache.slot[i];
        if(!e->used || (int32_t)(e->expires_ms - now) <= 0) continue;
        w(s, "  ");
        w(s, e->name);
        w(s, "  ");
        if(e->addr) {
            w_ip(s, e->addr);
        } else {
            w(s, "NXDOMAIN");
        }
        w(s, "  noch ");
        wu(s, (e->expires_ms - now) / 1000u);
        w(s, " s\r\n");
    }
}

static void l06b_found(const char* name, const ip_addr_t* ipaddr, void* arg) {
    (void)name;
    if((uint32_t)(uintptr_t)arg != l06b_query.gen) return;
    l06b_query.addr = ipaddr ? lwip_ntohl(ip4_addr_get_u32(ip_2_ip4(ipaddr))) : 0u;
    l06b_query.done = true;
}

typedef struct {
    uint32_t hits, lwip, nx, fail, wait_ms;
    uint32_t lat[RNLAB_L06B_WORKLOAD_LEN];
    bool ttl_assumed;
} l06b_run_t;

/* Remaining TTL for `name` from the last answer the L06 parser read (the
 * one that just came in, or the one lwIP still holds for a '~'); otherwise
 * an assumption the summary owns up to. */
static uint32_t l06b_ttl_for(const char* name, l06b_run_t* r) {
    if(l06b_net.ttl_ok && cads_str_equal(l06b_net.qname, name)) {
        uint32_t age_s = (cads_hal_ticks_ms() - l06b_net.t_ttl_ms) / 1000u;
        return age_s < l06b_net.ttl_s ? l06b_net.ttl_s - age_s : 0u;
    }
    r->ttl_assumed = true;
    return L06B_TTL_ASSUMED_S;
}

static void l06b_poll_for(uint32_t ms) {
    uint32_t t0 = cads_hal_ticks_ms();
    while(cads_hal_ticks_ms() - t0 < ms) {
        cads_net_poll();
        cads_hal_delay_ms(1u);
    }
}

/* One lookup through board cache and lwIP; returns the progress symbol. */
static char l06b_lookup(const char* name, l06b_run_t* r, uint32_t* lat_ms) {
    uint32_t t0 = cads_hal_ticks_ms();
    uint32_t addr = 0u;
    rnlab_l06b_result_t hit = rnlab_l06b_cache_lookup(&l06b_cache, name, t0, &addr);
    if(hit != RNLAB_L06B_MISS) {
        r->hits++;
        *lat_ms = cads_hal_ticks_ms() - t0;
        return hit == RNLAB_L06B_HIT ? '+' : 'o';
    }

    l06b_query.gen++;
    l06b_query.done = false;
    l06b_net.rx_seen = false;
    ip_addr_t a;
    err_t err = dns_gethostbyname(name, &a, l06b_found, (void*)(uintptr_t)l06b_query.gen);
    char sym;
    if(err == ERR_OK) {
        /* lwIP's single table entry still had it: no packet either. */
        r->lwip++;
        addr = lwip_ntohl(ip4_addr_get_u32(ip_2_ip4(&a)));
        rnlab_l06b_cache_put(&l06b_cache, name, addr, l06b_ttl_for(name, r), cads_hal_ticks_ms());
        sym = '~';
    } else if(err == ERR_INPROGRESS) {
        while(!l06b_query.done && cads_hal_ticks_ms() - t0 < L06B_TIMEOUT_MS) {
            cads_net_poll();
            cads_hal_delay_ms(1u);
        }
        if(l06b_query.done && l06b_query.addr) {
            rnlab_l06b_cache_put(&l06b_cache, name, l06b_query.addr, l06b_ttl_for(name, r),
                                 cads_hal_ticks_ms());
            sym = '.';
        } else if(l06b_query.done && l06b_net.rx_seen) {
            /* lwIP reports NXDOMAIN and a timeout alike; a response came. */
            r->nx++;
            rnlab_l06b_cache_put(&l06b_cache, name, 0u, 0u, cads_hal_ticks_ms());
            sym = 'n';
        } else {
            r->fail++;
            sym = 'x';
        }
    } else {
        r->fail++; /* ERR_MEM: lwIP's one entry still busy, or name too long */
        sym = 'x';
    }
    l06b_led(false);
    *lat_ms = cads_hal_ticks_ms() - t0;
    return sym;
}

static void l06b_cmd_run(cads_cli_session_t* s, int argc, char* argv[]) {
    uint32_t runs = 3u;
    if(argc >= 2) {
        const char* end = NULL;
        if(!cads_str_to_uint(argv[1], &runs, &end) || (end && *end) || runs < 1u ||
           runs > L06B_RUNS_MAX) {
            w(s, "? Aufruf: lab 06 exp run [1..10]\r\n");
            return;
        }
    }
    /* A DHCP lease (`lab net dhcp` after `on`, or a renewal) overwrites the
     * server; the experiment's control variable must not drift with it. */
    if(l06b_ref_server != 0u) l06b_set_server(l06b_ref_server);
    if(l06b_server() == 0u) {
        w(s, "kein DNS-Server - 'lab 06 exp set server <ip>'\r\n");
        return;
    }
    l06b_cmd_show(s);
    w(s, "+ Board-Cache  o NXDOMAIN gemerkt  ~ lwIP-Tabelle  . Netz  n NXDOMAIN  x Fehler\r\n");

    static uint32_t sum_wait[L06B_RUNS_MAX], sum_tx[L06B_RUNS_MAX];
    static l06b_run_t r;
    bool ttl_assumed = false, lru_missing = false;
    char line[RNLAB_L06B_WORKLOAD_LEN + 1u];

    for(uint32_t k = 0u; k < runs; k++) {
        rnlab_l06b_cache_init(&l06b_cache, l06b_cfg.size, l06b_cfg.policy, l06b_cfg.min_ttl_s,
                              l06b_cfg.neg_ttl_s);
        r = (l06b_run_t){0};
        l06b_net.tx = 0u;
        l06b_net.running = true;
        w(s, "Lauf ");
        wu(s, k + 1u);
        w(s, ": ");
        for(size_t i = 0u; i < RNLAB_L06B_WORKLOAD_LEN; i++) {
            char sym = l06b_lookup(rnlab_l06b_workload_name(i), &r, &r.lat[i]);
            r.wait_ms += r.lat[i];
            line[0] = sym;
            line[1] = '\0';
            w(s, line); /* one symbol per lookup also keeps rnlab.py listening */
            l06b_poll_for(l06b_cfg.gap_ms);
        }
        l06b_net.running = false;
        l06b_led(false);
        w(s, "\r\n");
        sum_wait[k] = r.wait_ms;
        sum_tx[k] = l06b_net.tx;
        ttl_assumed = ttl_assumed || r.ttl_assumed;
        lru_missing = lru_missing || l06b_cache.lru_missing;

        if(k == 0u) w(s, "lauf,treffer,lwip,pakete,nx,fehler,warte_ms,p50_ms,p95_ms,max_ms\r\n");
        uint32_t p50 = rnlab_l06b_percentile(r.lat, RNLAB_L06B_WORKLOAD_LEN, 50u);
        uint32_t p95 = rnlab_l06b_percentile(r.lat, RNLAB_L06B_WORKLOAD_LEN, 95u);
        uint32_t max = r.lat[RNLAB_L06B_WORKLOAD_LEN - 1u]; /* sorted now */
        uint32_t cols[10] = {k + 1u, r.hits, r.lwip, l06b_net.tx, r.nx, r.fail, r.wait_ms,
                             p50,    p95,    max};
        for(size_t c = 0u; c < 10u; c++) {
            if(c) w(s, ",");
            wu(s, cols[c]);
        }
        w(s, "\r\n");
    }

    w(s, "Median ueber ");
    wu(s, runs);
    w(s, " Laeufe: warte_ms ");
    wu(s, rnlab_l06b_percentile(sum_wait, runs, 50u));
    w(s, ", pakete ");
    wu(s, rnlab_l06b_percentile(sum_tx, runs, 50u));
    w(s, ", Anfragen je Lauf ");
    wu(s, RNLAB_L06B_WORKLOAD_LEN);
    w(s, "\r\n");
    if(ttl_assumed) {
        w(s, "Hinweis: TTL nicht gelesen (Parser L06 offen?), 60 s angenommen\r\n");
    }
    if(lru_missing) {
        w(s, "Hinweis: rnlab_l06b_victim_lru() fehlt noch - es lief FIFO\r\n");
    }
}

void rnlab_l06b_command(cads_cli_session_t* s, int argc, char* argv[]) {
    if(argc >= 1 && cads_str_equal(argv[0], "on")) {
        if(!l06b_on) {
            l06b_defaults();
            rnlab_l06b_cache_init(&l06b_cache, 0u, RNLAB_L06B_FIFO, 0u, 0u);
            l06b_saved_server = l06b_server();
            l06b_set_server(l06b_ref_server);
        }
        l06b_on = true;
        w(s, "DNS-Experiment an (bis zum Reset). 'lab 06 exp help'\r\n");
        w(s, "DNS-Server im Experiment fest, gesperrt? 'lab 06 exp set server <ip>'\r\n");
        l06b_cmd_show(s);
        return;
    }
    if(!l06b_on) {
        w(s, "DNS-Experiment ist aus. Einschalten: lab 06 exp on\r\n");
        return;
    }
    if(argc == 0) {
        l06b_cmd_show(s);
    } else if(cads_str_equal(argv[0], "help")) {
        l06b_cmd_help(s);
    } else if(cads_str_equal(argv[0], "off")) {
        l06b_on = false;
        l06b_set_server(l06b_saved_server);
        w(s, "DNS-Experiment aus, DNS-Server wieder ");
        w_ip(s, l06b_saved_server);
        w(s, "\r\n");
    } else if(cads_str_equal(argv[0], "run")) {
        l06b_cmd_run(s, argc, argv);
    } else if(cads_str_equal(argv[0], "set")) {
        l06b_cmd_set(s, argc, argv);
    } else if(cads_str_equal(argv[0], "names")) {
        l06b_cmd_names(s);
    } else if(cads_str_equal(argv[0], "cache")) {
        l06b_cmd_cache(s);
    } else if(cads_str_equal(argv[0], "reset")) {
        l06b_defaults();
        rnlab_l06b_cache_init(&l06b_cache, 0u, RNLAB_L06B_FIFO, 0u, 0u);
        l06b_set_server(l06b_ref_server); /* if `lab 06 server` changed it */
        l06b_cmd_show(s);
    } else {
        w(s, "? unbekannt - 'lab 06 exp help'\r\n");
    }
}
