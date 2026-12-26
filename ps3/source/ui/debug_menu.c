/* hidden debug menu with over-the-air eboot.bin and pkg network updater */
#include "debug_menu.h"
#include "../core/config.h"
#include "../core/discovery.h"
#include "../core/json_min.h"
#include "../core/net_client.h"
#include "../playback/player.h"
#include "gfx.h"
#include "player_hud.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define DEBUG_ITEM_COUNT 4

static const char *g_debug_items[DEBUG_ITEM_COUNT] = {
    "Update App Over Network (OTA EBOOT.BIN)",
    "Download Latest PKG to /dev_hdd0/packages/",
    "Reset Quality Preset to BALANCED (360p/45fps)",
    "Clear Cached Server IP & Re-Discover (UDP)"
};

static int write_file_atomic(const char *tmp_path, const char *final_path, const unsigned char *data, size_t len)
{
    FILE *fp = fopen(tmp_path, "wb");
    size_t wrote;
    if (!fp) {
        return 0;
    }
    wrote = fwrite(data, 1, len, fp);
    fflush(fp);
    fclose(fp);
    if (wrote != len) {
        remove(tmp_path);
        return 0;
    }
    remove(final_path);
    if (rename(tmp_path, final_path) != 0) {
        return 0;
    }
    return 1;
}

static void perform_ota_eboot_update(app_state_t *st)
{
    unsigned char *meta_body = NULL;
    size_t meta_len = 0;
    int status = 0;
    json_val_t *root = NULL;
    char remote_ver[32];
    size_t expected_size = 0;
    unsigned char *bin_data = NULL;
    size_t bin_len = 0;

    if (!st->cfg.active_server_host[0]) {
        snprintf(st->debug_status, sizeof(st->debug_status), "No active server connected.");
        return;
    }

    player_stop_stream(st);
    player_hud_show_loading("Checking server for latest version...", 0.20f);
    if (!net_http_get_bytes(st->cfg.active_server_host, st->cfg.server_port, "/api/app/version", 6000, &meta_body, &meta_len, &status, NULL)) {
        free(meta_body);
        snprintf(st->debug_status, sizeof(st->debug_status), "Version check failed (HTTP %d).", status);
        return;
    }

    root = json_parse_text((const char *)meta_body, meta_len);
    free(meta_body);
    if (!root) {
        snprintf(st->debug_status, sizeof(st->debug_status), "Invalid version response from server.");
        return;
    }

    sanitize_to_ascii(json_as_str(json_obj_get(root, "version"), "?"), remote_ver, sizeof(remote_ver));
    expected_size = (size_t)json_as_i64(json_obj_get(root, "eboot_size"), 0);
    json_free_val(root);

    if (expected_size == 0) {
        snprintf(st->debug_status, sizeof(st->debug_status), "Server has no dist/EBOOT.BIN available.");
        return;
    }

    {
        char dl_msg[96];
        snprintf(dl_msg, sizeof(dl_msg), "Downloading v%s (%u bytes)...", remote_ver, (unsigned)expected_size);
        player_hud_show_loading(dl_msg, 0.50f);
    }

    if (!net_http_get_bytes(st->cfg.active_server_host, st->cfg.server_port, "/api/app/eboot", 20000, &bin_data, &bin_len, &status, NULL)) {
        free(bin_data);
        snprintf(st->debug_status, sizeof(st->debug_status), "EBOOT download failed (HTTP %d, %u bytes).", status, (unsigned)bin_len);
        return;
    }

    if (bin_len != expected_size) {
        free(bin_data);
        snprintf(st->debug_status, sizeof(st->debug_status), "Size mismatch: got %u, expected %u.", (unsigned)bin_len, (unsigned)expected_size);
        return;
    }

    player_hud_show_loading("Installing update to HDD...", 0.85f);
    if (!write_file_atomic(
            "/dev_hdd0/game/SPELK0001/USRDIR/EBOOT.BIN.tmp",
            "/dev_hdd0/game/SPELK0001/USRDIR/EBOOT.BIN",
            bin_data,
            bin_len)) {
        free(bin_data);
        snprintf(st->debug_status, sizeof(st->debug_status), "Failed writing EBOOT.BIN to HDD.");
        return;
    }
    free(bin_data);

    app_log_line("ota update installed v%s (%u bytes); exiting to reload", remote_ver, (unsigned)bin_len);
    player_hud_show_loading("Update installed! Exiting to XMB - relaunch app.", 1.0f);
    st->exit_requested = 1;
}

static void perform_ota_pkg_download(app_state_t *st)
{
    unsigned char *pkg_data = NULL;
    size_t pkg_len = 0;
    int status = 0;

    if (!st->cfg.active_server_host[0]) {
        snprintf(st->debug_status, sizeof(st->debug_status), "No active server connected.");
        return;
    }

    player_hud_show_loading("Downloading latest PKG to /dev_hdd0/packages/...", 0.50f);
    if (!net_http_get_bytes(st->cfg.active_server_host, st->cfg.server_port, "/api/app/pkg", 25000, &pkg_data, &pkg_len, &status, NULL) || pkg_len < 10000) {
        free(pkg_data);
        snprintf(st->debug_status, sizeof(st->debug_status), "PKG download failed (HTTP %d, %u bytes).", status, (unsigned)pkg_len);
        return;
    }

    mkdir("/dev_hdd0/packages", 0777);
    if (!write_file_atomic(
            "/dev_hdd0/packages/spelunkr_ps3.pkg.tmp",
            "/dev_hdd0/packages/spelunkr_ps3.pkg",
            pkg_data,
            pkg_len)) {
        free(pkg_data);
        snprintf(st->debug_status, sizeof(st->debug_status), "Failed saving PKG to /dev_hdd0/packages/.");
        return;
    }
    free(pkg_data);
    snprintf(st->debug_status, sizeof(st->debug_status), "Saved PKG (%u bytes). Install via Package Manager.", (unsigned)pkg_len);
    app_log_line("downloaded latest pkg (%u bytes) to /dev_hdd0/packages/", (unsigned)pkg_len);
}

void debug_menu_render(const app_state_t *st)
{
    int sx, sy, sw, sh;
    int scale = (gfx_height() >= 900) ? 2 : 1;
    int bw, bh, bx, by;
    int i;
    char hdr[96];

    gfx_safe_area(&sx, &sy, &sw, &sh);
    gfx_blend_rect(0, 0, gfx_width(), gfx_height(), 0x04060Cu, 225);

    bw = (sw * 68) / 100;
    bh = (sh * 58) / 100;
    bx = sx + (sw - bw) / 2;
    by = sy + (sh - bh) / 2;

    gfx_fill_rect(bx, by, bw, bh, 0xFF101520u);
    gfx_stroke_rect(bx, by, bw, bh, 2, 0xFFEBB92Du);
    gfx_fill_rect(bx, by, bw, 24 * scale, 0xFF282012u);

    snprintf(hdr, sizeof(hdr), "DEBUG MENU  [HIDDEN]   v%s", SPELUNKR_APP_VERSION);
    gfx_draw_text(bx + 16 * scale, by + 7 * scale, hdr, scale, 0xFFFFD86Bu);

    for (i = 0; i < DEBUG_ITEM_COUNT; i++) {
        int ry = by + (38 + i * 26) * scale;
        int is_sel = (st->debug_menu_sel == i);
        gfx_fill_rect(bx + 14 * scale, ry, bw - 28 * scale, 22 * scale, is_sel ? 0xFF334966u : 0xFF182030u);
        if (is_sel) {
            gfx_stroke_rect(bx + 14 * scale, ry, bw - 28 * scale, 22 * scale, 2, 0xFFFFD86Bu);
        }
        gfx_draw_text_trunc(
            bx + 24 * scale,
            ry + 7 * scale,
            bw - 48 * scale,
            g_debug_items[i],
            scale,
            is_sel ? 0xFFFFFFFFu : 0xFFD0DCEEu
        );
    }

    if (st->debug_status[0]) {
        gfx_draw_text_trunc(
            bx + 16 * scale,
            by + bh - 40 * scale,
            bw - 32 * scale,
            st->debug_status,
            scale,
            0xFF7CE09Bu
        );
    }

    gfx_draw_text(
        bx + 16 * scale,
        by + bh - 20 * scale,
        "[UP/DOWN] Move   [X] Run   [O] Close",
        scale,
        0xFF8CD6FFu
    );
}

int debug_menu_handle_input(app_state_t *st, const pad_input_t *pad)
{
    if (!st->debug_menu_open) {
        return 0;
    }
    if (pad->pressed_mask & BTN_MASK_CIRCLE) {
        st->debug_menu_open = 0;
        return 1;
    }
    if (pad->dir_up) {
        st->debug_menu_sel = (st->debug_menu_sel + DEBUG_ITEM_COUNT - 1) % DEBUG_ITEM_COUNT;
        return 1;
    }
    if (pad->dir_down) {
        st->debug_menu_sel = (st->debug_menu_sel + 1) % DEBUG_ITEM_COUNT;
        return 1;
    }
    if (pad->pressed_mask & BTN_MASK_CROSS) {
        if (st->debug_menu_sel == 0) {
            perform_ota_eboot_update(st);
        } else if (st->debug_menu_sel == 1) {
            perform_ota_pkg_download(st);
        } else if (st->debug_menu_sel == 2) {
            st->cfg.video_w = 640;
            st->cfg.video_h = 360;
            st->cfg.video_fps = 45;
            st->cfg.video_q = 7;
            config_save(&st->cfg);
            snprintf(st->debug_status, sizeof(st->debug_status), "Quality reset to BALANCED (640x360 @ 45fps q=7).");
        } else if (st->debug_menu_sel == 3) {
            st->cfg.last_server_host[0] = '\0';
            strncpy(st->cfg.server_host, "auto", sizeof(st->cfg.server_host) - 1);
            st->cfg.auto_discover = 1;
            config_save(&st->cfg);
            if (discovery_connect_best_server(st, 1) && net_fetch_catalog(st, 1)) {
                snprintf(st->debug_status, sizeof(st->debug_status), "Discovered %s:%d (%d ch).", st->cfg.active_server_host, st->cfg.server_port, st->channel_count);
                st->screen = screen_guide;
            } else {
                snprintf(st->debug_status, sizeof(st->debug_status), "Auto-discovery failed.");
            }
        }
        return 1;
    }
    return 1;
}
