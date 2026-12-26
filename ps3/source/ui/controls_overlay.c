/* renders side-by-side guide and player dualshock 3 bindings plus live server diagnostics */
#include "controls_overlay.h"
#include "../core/discovery.h"
#include "../core/net_client.h"
#include "gfx.h"
#include <stdio.h>
#include <string.h>

static void render_column(
    control_context_e ctx,
    const char *heading,
    int x,
    int y,
    int col_w,
    int scale
)
{
    int count = 0;
    const control_binding_t *tbl = controls_get_table(&count);
    int cur_y = y;
    int row_step = (11 * scale + 6) + (5 * scale);
    int i;

    gfx_draw_text(x, cur_y, heading, scale, 0xFF5EC4F8u);
    gfx_fill_rect(x, cur_y + 10 * scale, col_w - 16, 2, 0xFF2B4668u);
    cur_y += 16 * scale;

    for (i = 0; i < count; i++) {
        int bw;
        int ty;
        if (tbl[i].context != ctx) {
            continue;
        }
        bw = gfx_draw_button_badge(x, cur_y, scale, tbl[i].button);
        ty = cur_y + ((11 * scale + 6) - (8 * scale)) / 2;
        gfx_draw_text_trunc(x + bw + (8 * scale), ty, col_w - bw - (20 * scale), tbl[i].full_desc, scale, 0xFFE6EEF8u);
        cur_y += row_step;
    }
}

void controls_overlay_render(const app_state_t *st)
{
    int sx, sy, sw, sh;
    int scale = (gfx_height() >= 900) ? 2 : 1;
    int box_x, box_y, box_w, box_h;
    int col_w;
    int diag_y;
    char line1[180];
    char line2[180];

    gfx_safe_area(&sx, &sy, &sw, &sh);
    gfx_blend_rect(0, 0, gfx_width(), gfx_height(), 0x05080Eu, 215);

    box_x = sx + 12;
    box_y = sy + 8;
    box_w = sw - 24;
    box_h = sh - 16;

    gfx_fill_rect(box_x, box_y, box_w, box_h, 0xFF101826u);
    gfx_stroke_rect(box_x, box_y, box_w, box_h, 2, 0xFF4C8FD6u);
    gfx_fill_rect(box_x, box_y, box_w, 28 * scale, 0xFF18263Cu);

    gfx_draw_text(box_x + 16, box_y + 7 * scale, "DUALSHOCK 3 CONTROLS + DIAGNOSTICS  (v" SPELUNKR_APP_VERSION ")", scale, 0xFFF2F6FFu);

    col_w = (box_w - 48) / 2;
    render_column(ctx_guide, "CHANNEL GUIDE", box_x + 18, box_y + 36 * scale, col_w, scale);
    render_column(ctx_player, "LIVE PLAYER", box_x + 30 + col_w, box_y + 36 * scale, col_w, scale);

    diag_y = box_y + box_h - (58 * scale);
    gfx_fill_rect(box_x + 12, diag_y, box_w - 24, 48 * scale, 0xFF0B111Cu);
    gfx_stroke_rect(box_x + 12, diag_y, box_w - 24, 48 * scale, 1, 0xFF2B4464u);

    snprintf(
        line1,
        sizeof(line1),
        "Server: %s:%d [%s]  |  OS: %s  |  Status: %s  |  Feed: %s  |  Ping: %d ms",
        st->cfg.active_server_host[0] ? st->cfg.active_server_host : "(not connected)",
        st->cfg.server_port,
        st->health.discovery_mode[0] ? st->health.discovery_mode : (st->cfg.auto_discover ? "AUTO" : "MANUAL"),
        st->health.os_name[0] ? st->health.os_name : "-",
        st->health.ok ? "ONLINE" : "OFFLINE",
        st->health.using_backup ? "BACKUP" : "LIVE",
        st->health.latency_ms
    );
    snprintf(
        line2,
        sizeof(line2),
        "Shortcuts: [^] Auto-Discover Server (UDP)   [[]] Edit IP/Port   [O / SELECT] Close"
    );

    gfx_draw_text_trunc(box_x + 22, diag_y + 8 * scale, box_w - 44, line1, scale, 0xFF8CD6FFu);
    gfx_draw_text_trunc(box_x + 22, diag_y + 26 * scale, box_w - 44, line2, scale, 0xFFEBB92Du);
}

int controls_overlay_handle_input(app_state_t *st, const pad_input_t *pad)
{
    if (!st->controls_overlay_open) {
        return 0;
    }
    if (pad->pressed_mask & (BTN_MASK_SELECT | BTN_MASK_CIRCLE)) {
        st->controls_overlay_open = 0;
        return 1;
    }
    if (pad->pressed_mask & BTN_MASK_TRIANGLE) {
        st->controls_overlay_open = 0;
        if (discovery_connect_best_server(st, 1)) {
            net_fetch_catalog(st, 1);
            snprintf(st->status_banner, sizeof(st->status_banner), "Servidor descoberto: %s:%d", st->cfg.active_server_host, st->cfg.server_port);
        }
        return 1;
    }
    if (pad->pressed_mask & BTN_MASK_SQUARE) {
        st->controls_overlay_open = 0;
        st->modal = modal_server_input;
        if (st->cfg.active_server_host[0]) {
            snprintf(st->kb_buffer, sizeof(st->kb_buffer), "%s:%d", st->cfg.active_server_host, st->cfg.server_port);
        } else {
            snprintf(st->kb_buffer, sizeof(st->kb_buffer), "auto");
        }
        st->kb_row = 0;
        st->kb_col = 0;
        return 1;
    }
    return 1;
}
