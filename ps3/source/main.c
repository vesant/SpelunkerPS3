/* main entry point, state loop, sysutil clean exit callback, and rotating local/udp logger */
#include "core/config.h"
#include "core/controls_map.h"
#include "core/discovery.h"
#include "core/net_client.h"
#include "core/state.h"
#include "playback/player.h"
#include "ui/controls_overlay.h"
#include "ui/debug_menu.h"
#include "ui/gfx.h"
#include "ui/guide.h"
#include "ui/player_hud.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <io/pad.h>
#include <net/net.h>
#include <net/socket.h>
#include <netinet/in.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/systime.h>
#include <sysmodule/sysmodule.h>
#include <sysutil/sysutil.h>

static app_state_t g_app;
static char g_udp_log_host[64] = "";

u64 app_now_ms(void)
{
    u64 sec = 0;
    u64 nsec = 0;
    sysGetCurrentTime(&sec, &nsec);
    return (sec * 1000ULL) + (nsec / 1000000ULL);
}

void app_log_init(const app_config_t *cfg)
{
    struct stat st_buf;
    mkdir("/dev_hdd0/tmp", 0777);
    if (stat(SPELUNKR_LOG_PATH, &st_buf) == 0 && st_buf.st_size > 262144) {
        remove("/dev_hdd0/tmp/spelunkr_ps3.log.1");
        rename(SPELUNKR_LOG_PATH, "/dev_hdd0/tmp/spelunkr_ps3.log.1");
    }
    if (cfg && cfg->log_udp_host[0]) {
        strncpy(g_udp_log_host, cfg->log_udp_host, sizeof(g_udp_log_host) - 1);
        g_udp_log_host[sizeof(g_udp_log_host) - 1] = '\0';
    }
}

void app_log_line(const char *fmt, ...)
{
    char msg[384];
    va_list ap;
    FILE *fp;

    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg) - 2, fmt, ap);
    va_end(ap);

    fp = fopen(SPELUNKR_LOG_PATH, "a");
    if (fp) {
        fprintf(fp, "[%llu] %s\n", (unsigned long long)app_now_ms(), msg);
        fclose(fp);
    }

    if (g_udp_log_host[0] != '\0') {
        int usock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (usock >= 0) {
            struct sockaddr_in dst;
            memset(&dst, 0, sizeof(dst));
            dst.sin_family = AF_INET;
            dst.sin_port = htons(18194);
            dst.sin_addr.s_addr = inet_addr(g_udp_log_host);
            if (dst.sin_addr.s_addr != INADDR_NONE) {
                sendto(usock, msg, strlen(msg), 0, (struct sockaddr *)&dst, sizeof(dst));
            }
            netClose(usock);
        }
    }
}

void sanitize_to_ascii(const char *src, char *dst, size_t dst_size)
{
    size_t w = 0;
    const unsigned char *p = (const unsigned char *)(src ? src : "");
    if (!dst || dst_size == 0) return;

    while (*p && w + 1 < dst_size) {
        unsigned char c = *p++;
        if (c >= 32 && c <= 126) {
            dst[w++] = (char)c;
        } else if (c == '\n' || c == '\r' || c == '\t') {
            dst[w++] = ' ';
        } else if (c == 0xC3 && *p) {
            /* transliterate common utf-8 latin-1 accented letters cleanly */
            unsigned char c2 = *p++;
            char rep = '?';
            switch (c2) {
                case 0xA0: case 0xA1: case 0xA2: case 0xA3: case 0xA4: rep = 'a'; break;
                case 0x80: case 0x81: case 0x82: case 0x83: case 0x84: rep = 'A'; break;
                case 0xA7: rep = 'c'; break;
                case 0x87: rep = 'C'; break;
                case 0xA8: case 0xA9: case 0xAA: case 0xAB: rep = 'e'; break;
                case 0x88: case 0x89: case 0x8A: case 0x8B: rep = 'E'; break;
                case 0xAC: case 0xAD: case 0xAE: case 0xAF: rep = 'i'; break;
                case 0x8C: case 0x8D: case 0x8E: case 0x8F: rep = 'I'; break;
                case 0xB2: case 0xB3: case 0xB4: case 0xB5: case 0xB6: rep = 'o'; break;
                case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: rep = 'O'; break;
                case 0xB9: case 0xBA: case 0xBB: case 0xBC: rep = 'u'; break;
                case 0x99: case 0x9A: case 0x9B: case 0x9C: rep = 'U'; break;
                case 0xB1: rep = 'n'; break;
                case 0x91: rep = 'N'; break;
                default: rep = ' '; break;
            }
            dst[w++] = rep;
        } else if (c == 0xE2 && p[0] == 0x80 && p[1] != 0) {
            unsigned char c3 = p[1];
            p += 2;
            if (c3 == 0x93 || c3 == 0x94) dst[w++] = '-';
            else if (c3 == 0x98 || c3 == 0x99) dst[w++] = '\'';
            else if (c3 == 0x9C || c3 == 0x9D) dst[w++] = '"';
            else dst[w++] = ' ';
        }
    }
    dst[w] = '\0';
}

u32 parse_hex_rgb(const char *hex_str, u32 fallback)
{
    const char *s = hex_str ? hex_str : "";
    unsigned long v;
    char *endp = NULL;
    if (*s == '#') s++;
    if (strlen(s) != 6) return fallback;
    v = strtoul(s, &endp, 16);
    if (!endp || *endp != '\0') return fallback;
    return 0xFF000000u | (u32)(v & 0xFFFFFFUL);
}

static void sysutil_event_cb(u64 status, u64 param, void *usrdata)
{
    app_state_t *st = (app_state_t *)usrdata;
    (void)param;
    if (status == SYSUTIL_EXIT_GAME && st) {
        st->exit_requested = 1;
    }
}

int main(int argc, char *argv[])
{
    pad_input_t pad;
    (void)argc;
    (void)argv;

    memset(&g_app, 0, sizeof(g_app));
    memset(&pad, 0, sizeof(pad));
    g_app.boot_time_ms = app_now_ms();
    g_app.screen = screen_splash;
    g_app.playing_channel_idx = -1;

    sysModuleLoad(SYSMODULE_SYSUTIL);
    sysModuleLoad(SYSMODULE_IO);
    sysModuleLoad(SYSMODULE_NET);
    sysModuleLoad(SYSMODULE_NETCTL);

    sysUtilRegisterCallback(SYSUTIL_EVENT_SLOT0, sysutil_event_cb, &g_app);
    ioPadInit(7);

    config_load(&g_app.cfg);
    app_log_init(&g_app.cfg);
    app_log_line("starting spelunkr tv v%s ps3 client (appid SPELK0001)", SPELUNKR_APP_VERSION);

    if (!gfx_init()) {
        app_log_line("fatal: failed to initialize rsx display");
        ioPadEnd();
        sysUtilUnregisterCallback(SYSUTIL_EVENT_SLOT0);
        return 1;
    }
    app_log_line("rsx display initialized (%dx%d)", gfx_width(), gfx_height());
    net_client_init();
    app_log_line("network initialized");

    player_hud_show_loading("Step 1/3: Initializing audio and network...", 0.25f);
    player_init();
    app_log_line("player initialized");

    player_hud_show_loading("Step 2/3: Searching for Spelunkr server on LAN...", 0.50f);
    app_log_line("starting server discovery");
    if (discovery_connect_best_server(&g_app, 0)) {
        char msg_buf[96];
        app_log_line("connected to server %s:%d, fetching catalog", g_app.cfg.active_server_host, g_app.cfg.server_port);
        snprintf(msg_buf, sizeof(msg_buf), "Step 3/3: Loading channels from %s...", g_app.cfg.active_server_host);
        player_hud_show_loading(msg_buf, 0.80f);
        if (net_fetch_catalog(&g_app, 0)) {
            g_app.screen = screen_guide;
            app_log_line("entering guide screen (%d channels)", g_app.channel_count);
        } else {
            g_app.prev_screen = screen_guide;
            g_app.screen = screen_error;
            app_log_line("catalog fetch failed, entering error screen");
        }
    } else {
        g_app.prev_screen = screen_guide;
        g_app.screen = screen_error;
        app_log_line("server discovery failed, entering error screen");
    }

    while (!g_app.exit_requested) {
        u64 now_ms = app_now_ms();
        sysUtilCheckCallback();
        controls_poll_pad(&pad, now_ms);

        /* secret debug menu combo: hold L1 + R1 and press START (not listed in controls) */
        if ((pad.held_mask & (BTN_MASK_L1 | BTN_MASK_R1)) == (BTN_MASK_L1 | BTN_MASK_R1) &&
            (pad.pressed_mask & BTN_MASK_START)) {
            g_app.debug_menu_open = !g_app.debug_menu_open;
            g_app.controls_overlay_open = 0;
            g_app.modal = modal_none;
            g_app.debug_status[0] = '\0';
        } else if (g_app.debug_menu_open) {
            debug_menu_handle_input(&g_app, &pad);
        } else if (g_app.modal != modal_none) {
            guide_handle_modal_input(&g_app, &pad);
        } else if (g_app.controls_overlay_open) {
            controls_overlay_handle_input(&g_app, &pad);
        } else {
            if (pad.pressed_mask & BTN_MASK_SELECT) {
                g_app.controls_overlay_open = 1;
            } else if (g_app.screen == screen_guide) {
                guide_handle_input(&g_app, &pad);
                if (g_app.screen == screen_guide) {
                    guide_step_background(&g_app, &pad);
                }
            } else if (g_app.screen == screen_player) {
                player_poll_health_and_meta(&g_app, NULL);
                if (g_app.screen == screen_player) {
                    player_hud_handle_player_input(&g_app, &pad);
                }
            } else if (g_app.screen == screen_error) {
                player_hud_handle_error_input(&g_app, &pad);
            }
        }

        gfx_begin_frame(0xFF080D16u);
        if (g_app.screen == screen_guide) {
            guide_render(&g_app);
        } else if (g_app.screen == screen_player) {
            player_hud_render_player(&g_app);
        } else if (g_app.screen == screen_error) {
            player_hud_render_error(&g_app);
        } else {
            player_hud_render_splash("Loading Spelunkr TV...");
        }

        if (g_app.controls_overlay_open) {
            controls_overlay_render(&g_app);
        }
        if (g_app.modal != modal_none) {
            guide_render_modal(&g_app);
        }
        if (g_app.debug_menu_open) {
            debug_menu_render(&g_app);
        }
        gfx_end_frame();
    }

    app_log_line("clean exit requested; shutting down threads, audio, network, and rsx");
    player_shutdown();
    net_client_shutdown();
    gfx_shutdown();
    ioPadEnd();
    sysUtilUnregisterCallback(SYSUTIL_EVENT_SLOT0);
    return 0;
}
