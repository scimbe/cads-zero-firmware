#include "cads_netinfo.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "cads/net/net.h"
#include "cads/toolbox/fmt.h"
#include "cads/toolbox/str.h"
#include "cads_hal.h"
#include "cads_softkeys.h"
#include "cads_view.h"
#include "canvas.h"

#define CADS_NETINFO_ROW_HEIGHT  20
#define CADS_NETINFO_LABEL_WIDTH 112

/* DHCP row: switch plus two lamps, a little taller than a text row. */
#define CADS_NETINFO_DHCP_ROW    8
#define CADS_NETINFO_DHCP_GAP    4
#define CADS_NETINFO_DHCP_HEIGHT 24
#define CADS_NETINFO_SWITCH_W    64
#define CADS_NETINFO_LAMP_SIZE   14

/* How often the open screen and the D8/D9 lamps follow the stack. A change
 * made elsewhere (`lab net dhcp` on the console, a lease arriving) used to
 * show only after leaving and re-entering the screen. */
#define CADS_NETINFO_POLL_MS 250u

/*
 * cads/net/net.h (modules/net) is the portable service this file's own
 * comment used to say did not exist yet - two implementations behind one
 * header, same as cads/storage/flash.h, so this app needs no targets/
 * header to read real link state (docs/reference/module-layout.md).
 * has_network still comes from cads_hal_board_info() - a hardware
 * capability question, independent of whether a cable is plugged in.
 */
typedef struct {
    bool has_network;    /**< board capability                              */
    bool link_up;
    uint16_t speed_mbit; /**< 0 = unknown or down                           */
    bool full_duplex;
    char ip_address[16]; /**< "255.255.255.255" + NUL; "" = not assigned    */
    char gateway[16];
    char dns_server[16];
    bool dhcp_bound;
    bool use_dhcp;       /**< configured mode (the switch)                  */
    char cfg_ip[16];     /**< configured static address                     */
} cads_netinfo_status_t;

typedef struct {
    cads_view_t view;
    cads_view_dispatcher_t* dispatcher;
    cads_netinfo_status_t status;
    cads_rect_t switch_rect; /**< touch target of the DHCP switch          */
    uint32_t next_poll_ms;
} cads_netinfo_t;

static cads_netinfo_t s_netinfo;

static const cads_softkey_t cads_netinfo_keys[] = {
    {CadsKeyOk, "DHCP"},
    {CadsKeyBack, "Back"},
};

static void cads_netinfo_format_ip(uint32_t ip_addr, char* out, size_t size) {
    if(ip_addr == 0u) {
        cads_str_copy(out, size, "");
        return;
    }
    cads_fmt_ipv4(out, size, ip_addr);
}

uint16_t cads_netinfo_led_bits(bool use_dhcp, bool dhcp_bound) {
    uint16_t bits = 0u;
    if(use_dhcp) bits |= CADS_NETINFO_LED_DHCP;
    if(use_dhcp && dhcp_bound) bits |= CADS_NETINFO_LED_BOUND;
    return bits;
}

/* Snapshot of stack and config. Returns true when anything on screen changed. */
static bool cads_netinfo_refresh(cads_netinfo_t* app) {
    cads_netinfo_status_t s;
    memset(&s, 0, sizeof(s));

    const cads_board_info_t* info = cads_hal_board_info();
    s.has_network = info->has_network;

    cads_net_status_t net;
    memset(&net, 0, sizeof(net));
    cads_net_status(&net);
    s.link_up = net.link_up;
    s.speed_mbit = net.speed_mbit;
    s.full_duplex = net.full_duplex;
    s.dhcp_bound = net.dhcp_bound;
    cads_netinfo_format_ip(net.ip_addr, s.ip_address, sizeof(s.ip_address));
    cads_netinfo_format_ip(net.gw_addr, s.gateway, sizeof(s.gateway));
    cads_netinfo_format_ip(net.dns_addr, s.dns_server, sizeof(s.dns_server));

    cads_net_config_t cfg;
    cads_net_get_config(&cfg);
    s.use_dhcp = cfg.use_dhcp;
    cads_netinfo_format_ip(cfg.ip, s.cfg_ip, sizeof(s.cfg_ip));

    bool changed = memcmp(&s, &app->status, sizeof(s)) != 0;
    app->status = s;
    return changed;
}

static void cads_netinfo_draw_field(
    cads_rect_t area, int16_t row, const char* label, const char* value, cads_color_t color) {
    int16_t y = (int16_t)(area.y + row * CADS_NETINFO_ROW_HEIGHT);
    cads_rect_t label_box = {area.x, y, CADS_NETINFO_LABEL_WIDTH, CADS_NETINFO_ROW_HEIGHT};
    cads_rect_t value_box = {
        (int16_t)(area.x + CADS_NETINFO_LABEL_WIDTH), y,
        (int16_t)(area.width - CADS_NETINFO_LABEL_WIDTH), CADS_NETINFO_ROW_HEIGHT};
    if(label != NULL) {
        cads_canvas_draw_text_aligned(label_box, CadsAlignLeft, &cads_font12, label, CadsColorGray);
    }
    cads_canvas_draw_text_aligned(value_box, CadsAlignLeft, &cads_font12, value, color);
}

static void cads_netinfo_draw_line(cads_rect_t area, int16_t y, const char* text, cads_color_t color) {
    cads_rect_t box = {area.x, y, area.width, CADS_NETINFO_ROW_HEIGHT};
    cads_canvas_draw_text_aligned(box, CadsAlignLeft, &cads_font12, text, color);
}

/* A square lamp with its caption to the right. Returns the x after it. */
static int16_t cads_netinfo_draw_lamp(int16_t x, int16_t row_y, bool on, cads_color_t on_color,
    const char* caption) {
    int16_t ly = (int16_t)(row_y + (CADS_NETINFO_DHCP_HEIGHT - CADS_NETINFO_LAMP_SIZE) / 2);
    cads_canvas_fill_rect(x, ly, CADS_NETINFO_LAMP_SIZE, CADS_NETINFO_LAMP_SIZE,
        on ? on_color : CadsColorBlack);
    cads_canvas_draw_rect(x, ly, CADS_NETINFO_LAMP_SIZE, CADS_NETINFO_LAMP_SIZE,
        on ? on_color : CadsColorGray);
    int16_t tx = (int16_t)(x + CADS_NETINFO_LAMP_SIZE + 6);
    int16_t tw = cads_canvas_text_width(&cads_font12, caption);
    cads_rect_t box = {tx, row_y, (int16_t)(tw + 2), CADS_NETINFO_DHCP_HEIGHT};
    cads_canvas_draw_text_aligned(box, CadsAlignLeft, &cads_font12, caption,
        on ? CadsColorWhite : CadsColorGray);
    return (int16_t)(tx + tw + 18);
}

static void cads_netinfo_draw_dhcp_row(cads_netinfo_t* app, cads_rect_t area) {
    const cads_netinfo_status_t* s = &app->status;
    int16_t y = (int16_t)(area.y + CADS_NETINFO_DHCP_ROW * CADS_NETINFO_ROW_HEIGHT + CADS_NETINFO_DHCP_GAP);

    cads_rect_t label_box = {area.x, y, CADS_NETINFO_LABEL_WIDTH, CADS_NETINFO_DHCP_HEIGHT};
    cads_canvas_draw_text_aligned(label_box, CadsAlignLeft, &cads_font12, "DHCP:", CadsColorGray);

    /* The switch: green "ON" / grey "OFF", the touch target for toggling. */
    cads_rect_t sw = {(int16_t)(area.x + CADS_NETINFO_LABEL_WIDTH), y, CADS_NETINFO_SWITCH_W,
        CADS_NETINFO_DHCP_HEIGHT};
    app->switch_rect = sw;
    cads_canvas_fill_rect(sw.x, sw.y, sw.width, sw.height, s->use_dhcp ? CadsColorAccent : CadsColorGrayDark);
    cads_canvas_draw_rect(sw.x, sw.y, sw.width, sw.height, CadsColorWhite);
    cads_canvas_draw_text_aligned(sw, CadsAlignCenter, &cads_font12, s->use_dhcp ? "ON" : "OFF",
        s->use_dhcp ? CadsColorBlack : CadsColorWhite);

    /* Lamp 1 = switch state (board LED D8); lamp 2 = a DHCP lease is bound
     * (D9). Lamp 2 only ever lights with the switch on: a static address is
     * not "DHCP got an address" - same rule as cads_netinfo_led_bits(). */
    int16_t x = (int16_t)(sw.x + sw.width + 16);
    x = cads_netinfo_draw_lamp(x, y, s->use_dhcp, CadsColorAccent, "DHCP on");
    bool bound = s->use_dhcp && s->link_up && s->dhcp_bound;
    (void)cads_netinfo_draw_lamp(x, y, bound, CadsColorAccent, "address");
}

static void cads_netinfo_draw(cads_rect_t area, void* context) {
    cads_netinfo_t* app = (cads_netinfo_t*)context;
    const cads_netinfo_status_t* s = &app->status;

    /* The compositor clears only on navigation. This screen redraws in place
     * (switch, 250 ms refresh), so it wipes its own area - without this the
     * new text was drawn over the old: "DHCP" on top of "Static ...",
     * "-" on top of the address that was gone. */
    cads_canvas_fill_rect(area.x, area.y, area.width, area.height, CadsColorBackground);

    /* "65535 Mbit, half duplex" is the longest possible expansion (speed_mbit
     * is a uint16_t), comfortably inside the 32 byte buffer. */
    char speed_text[32];
    if(s->link_up && s->speed_mbit > 0u) {
        size_t pos = cads_fmt_uint(speed_text, sizeof(speed_text), s->speed_mbit);
        cads_str_copy(speed_text + pos, sizeof(speed_text) - pos, " Mbit, ");
        cads_str_append(speed_text, sizeof(speed_text), s->full_duplex ? "full duplex" : "half duplex");
    } else {
        cads_str_copy(speed_text, sizeof(speed_text), "-");
    }

    int16_t row = 0;
    cads_netinfo_draw_field(
        area, row++, "Interface:", s->has_network ? "Ethernet (RMII), LAN8742A" : "not present on this board",
        CadsColorBrandLight);
    cads_netinfo_draw_field(
        area, row++, "Status:", s->link_up ? "Connected" : "Not connected",
        s->link_up ? CadsColorAccent : CadsColorRed);
    cads_netinfo_draw_field(area, row++, "Speed:", speed_text, CadsColorGray);
    cads_netinfo_draw_field(
        area, row++, "IP address:", s->ip_address[0] != '\0' ? s->ip_address : "-", CadsColorGray);
    cads_netinfo_draw_field(
        area, row++, "Lease:",
        !s->link_up ? "-" : (s->dhcp_bound ? "DHCP" : (s->ip_address[0] != '\0' ? "static" : "none")),
        CadsColorGray);
    cads_netinfo_draw_field(
        area, row++, "Gateway:", s->gateway[0] != '\0' ? s->gateway : "-", CadsColorGray);
    cads_netinfo_draw_field(
        area, row++, "DNS server:", s->dns_server[0] != '\0' ? s->dns_server : "-", CadsColorGray);

    char cfg_text[24];
    if(s->use_dhcp) {
        cads_str_copy(cfg_text, sizeof(cfg_text), "DHCP");
    } else {
        cads_str_copy(cfg_text, sizeof(cfg_text), "Static ");
        cads_str_append(cfg_text, sizeof(cfg_text), s->cfg_ip);
    }
    cads_netinfo_draw_field(area, row++, "Config:", cfg_text, CadsColorBrandLight);

    cads_netinfo_draw_dhcp_row(app, area);

    int16_t y = (int16_t)(area.y + CADS_NETINFO_DHCP_ROW * CADS_NETINFO_ROW_HEIGHT +
                          CADS_NETINFO_DHCP_GAP + CADS_NETINFO_DHCP_HEIGHT + 4);
    cads_netinfo_draw_line(area, y, s->use_dhcp ? "OK or tap the switch: DHCP off (static IP)"
                                                : "OK or tap the switch: DHCP on",
        CadsColorGray);
    y = (int16_t)(y + CADS_NETINFO_ROW_HEIGHT);
    cads_netinfo_draw_line(area, y, "Board LEDs: D8 = DHCP on, D9 = address received", CadsColorGray);
    y = (int16_t)(y + CADS_NETINFO_ROW_HEIGHT);
    cads_netinfo_draw_line(area, y, "PA7 is shared with the display: pa7-conflict.md", CadsColorGrayDark);
}

static void cads_netinfo_toggle(cads_netinfo_t* app) {
    cads_net_config_t cfg;
    cads_net_get_config(&cfg);
    cfg.use_dhcp = !cfg.use_dhcp;
    cads_net_set_config(&cfg);
    (void)cads_netinfo_refresh(app);
    cads_view_dirty_rect(&app->view, cads_view_area(&app->view));
}

static bool cads_netinfo_touch_in(cads_rect_t rect, const cads_input_event_t* event) {
    return event->x >= (uint16_t)rect.x && event->y >= (uint16_t)rect.y &&
           event->x < (uint16_t)(rect.x + rect.width) && event->y < (uint16_t)(rect.y + rect.height);
}

static bool cads_netinfo_input(const cads_input_event_t* event, void* context) {
    cads_netinfo_t* app = (cads_netinfo_t*)context;
    /* OK toggles between DHCP and the static address. A touch on the "OK"
     * soft-key label arrives here as the same CadsKeyOk press; a tap on the
     * switch itself does the same. */
    if(event->type == CadsInputPress && event->key == CadsKeyOk) {
        cads_netinfo_toggle(app);
        return true;
    }
    if(event->type == CadsInputTouchUp && app->switch_rect.width > 0 &&
       cads_netinfo_touch_in(app->switch_rect, event)) {
        cads_netinfo_toggle(app);
        return true;
    }
    return false;
}

static void cads_netinfo_enter(void* context) {
    cads_netinfo_t* app = (cads_netinfo_t*)context;
    (void)cads_netinfo_refresh(app);
}

void cads_netinfo_tick(uint32_t now_ms, bool leds_allowed) {
    cads_netinfo_t* app = &s_netinfo;
    if(app->dispatcher == NULL) return;
    if((int32_t)(now_ms - app->next_poll_ms) < 0) return;
    app->next_poll_ms = now_ms + CADS_NETINFO_POLL_MS;

    if(cads_view_dispatcher_current_id(app->dispatcher) == CADS_VIEW_ID_NETINFO) {
        if(cads_netinfo_refresh(app)) cads_view_dirty(&app->view);
    }

    if(!leds_allowed) return;
    cads_net_config_t cfg;
    cads_net_get_config(&cfg);
    cads_net_status_t net;
    memset(&net, 0, sizeof(net));
    cads_net_status(&net);
    uint16_t want = cads_netinfo_led_bits(cfg.use_dhcp, net.link_up && net.dhcp_bound);
    uint16_t now_out = cads_hal_adapter_outputs_state();
    uint16_t next = (uint16_t)((now_out & (uint16_t)~CADS_NETINFO_LED_MASK) | want);
    if(next != now_out) cads_hal_adapter_outputs(next);
}

void cads_netinfo_init(cads_view_dispatcher_t* dispatcher) {
    if(dispatcher == NULL) return;

    s_netinfo.dispatcher = dispatcher;
    cads_view_init(&s_netinfo.view, cads_netinfo_draw, cads_netinfo_input, &s_netinfo);
    cads_view_set_lifecycle(&s_netinfo.view, cads_netinfo_enter, NULL);
    cads_view_set_title(&s_netinfo.view, "Network Info");
    cads_view_set_softkeys(
        &s_netinfo.view, cads_netinfo_keys, sizeof(cads_netinfo_keys) / sizeof(cads_netinfo_keys[0]));

    (void)cads_view_dispatcher_add(dispatcher, CADS_VIEW_ID_NETINFO, &s_netinfo.view);
}
