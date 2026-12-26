/* renders full-screen video, auto-hiding player hud, details card, and connection retry screen */
#include "player_hud.h"
#include "../core/discovery.h"
#include "../core/favorites.h"
#include "../core/net_client.h"
#include "../playback/audio_out.h"
#include "../playback/player.h"
#include "gfx.h"
#include <stdio.h>
#include <string.h>

void player_hud_show_loading(const char *status_line, float progress)
{
    int sx, sy, sw, sh;
    int scale = (gfx_height() >= 900) ? 2 : 1;
    int cx, cy;
    int bw, bh, bx, by;

    gfx_begin_frame(0xFF080D16u);
    gfx_safe_area(&sx, &sy, &sw, &sh);
    cx = sx + sw / 2;
    cy = sy + sh / 2;
    bw = 440 * scale;
    bh = 136 * scale;
    bx = cx - bw / 2;
    by = cy - bh / 2;

    gfx_fill_rect(bx, by, bw, bh, 0xFF101B2Eu);
    gfx_stroke_rect(bx, by, bw, bh, 2, 0xFF56B4F5u);
    gfx_fill_rect(bx, by, bw, 5 * scale, 0xFFEBB92Du);

    gfx_draw_text(
        cx - gfx_text_width("SPELUNKR TV v" SPELUNKR_APP_VERSION, scale + 1) / 2,
        by + 20 * scale,
        "SPELUNKR TV v" SPELUNKR_APP_VERSION,
        scale + 1,
        0xFFF4F8FFu
    );
    gfx_draw_text_trunc(
        bx + 24 * scale,
        by + 58 * scale,
        bw - 48 * scale,
        status_line ? status_line : "Loading...",
        scale,
        0xFF8CD6FFu
    );
    gfx_draw_progress_bar(bx + 24 * scale, by + 92 * scale, bw - 48 * scale, 10 * scale, progress, 0xFF1A2942u, 0xFF4FB8FFu);
    gfx_end_frame();
}

void player_hud_render_splash(const char *status_line)
{
    int sx, sy, sw, sh;
    int scale = (gfx_height() >= 900) ? 2 : 1;
    int cx, cy;
    int bw, bh, bx, by;
    float pulse = (float)((app_now_ms() / 120ULL) % 10ULL) / 10.0f;

    gfx_safe_area(&sx, &sy, &sw, &sh);
    cx = sx + sw / 2;
    cy = sy + sh / 2;
    bw = 440 * scale;
    bh = 136 * scale;
    bx = cx - bw / 2;
    by = cy - bh / 2;

    gfx_fill_rect(bx, by, bw, bh, 0xFF101B2Eu);
    gfx_stroke_rect(bx, by, bw, bh, 2, 0xFF56B4F5u);
    gfx_fill_rect(bx, by, bw, 5 * scale, 0xFFEBB92Du);

    gfx_draw_text(
        cx - gfx_text_width("SPELUNKR TV v" SPELUNKR_APP_VERSION, scale + 1) / 2,
        by + 20 * scale,
        "SPELUNKR TV v" SPELUNKR_APP_VERSION,
        scale + 1,
        0xFFF4F8FFu
    );
    gfx_draw_text_trunc(
        bx + 24 * scale,
        by + 58 * scale,
        bw - 48 * scale,
        status_line ? status_line : "Connecting to local server...",
        scale,
        0xFF8CD6FFu
    );
    gfx_draw_progress_bar(bx + 24 * scale, by + 92 * scale, bw - 48 * scale, 10 * scale, pulse, 0xFF1A2942u, 0xFFEBB92Du);
}

static const char *kind_label_hud(const char *kind)
{
    if (!kind) return "LIVE";
    if (strcmp(kind, "slideshow") == 0) return "SLIDESHOW + AUDIO";
    if (strcmp(kind, "break") == 0)     return "STATION BREAK";
    if (strcmp(kind, "ad") == 0)        return "PERIOD AD";
    if (strcmp(kind, "up_next") == 0)   return "UP NEXT";
    return "LIVE";
}

static void render_no_signal_static(int scr_w, int scr_h, int scale)
{
    enum { NOISE_W = 320, NOISE_H = 180 };
    static u32 noise_buf[NOISE_W * NOISE_H];
    static u32 rng = 0x51A7F00Du;
    static int box_x = 80;
    static int box_y = 60;
    static int vel_x = 5;
    static int vel_y = 3;
    static int color_idx = 0;
    static u64 last_step_ms = 0;
    static const u32 palette[5] = {
        0xFFFF5E6Cu,
        0xFF4FB8FFu,
        0xFFEBB92Du,
        0xFF47D18Cu,
        0xFFF26CB8u
    };
    int i;
    int bw = 190 * scale;
    int bh = 58 * scale;
    u64 now = app_now_ms();
    int txt_scale = scale + 1;
    const char *label = "NO SIGNAL";
    int tw = gfx_text_width(label, txt_scale);
    int th = 8 * txt_scale;
    u32 accent;

    /* fill coarse analog tv snow buffer using fast xorshift32 */
    for (i = 0; i < NOISE_W * NOISE_H; i++) {
        u32 v;
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        v = rng & 0xFFu;
        noise_buf[i] = 0xFF000000u | (v << 16) | (v << 8) | v;
    }
    gfx_blit_xrgb_scaled(noise_buf, NOISE_W, NOISE_H, 0, 0, scr_w, scr_h);

    /* advance dvd-style bouncing box at smooth step rate */
    if (now - last_step_ms >= 16ULL) {
        int step = scale >= 2 ? 2 : 1;
        last_step_ms = now;
        box_x += vel_x * step;
        box_y += vel_y * step;
        if (box_x <= 0) {
            box_x = 0;
            vel_x = -vel_x;
            color_idx = (color_idx + 1) % 5;
        } else if (box_x + bw >= scr_w) {
            box_x = scr_w - bw;
            vel_x = -vel_x;
            color_idx = (color_idx + 1) % 5;
        }
        if (box_y <= 0) {
            box_y = 0;
            vel_y = -vel_y;
            color_idx = (color_idx + 1) % 5;
        } else if (box_y + bh >= scr_h) {
            box_y = scr_h - bh;
            vel_y = -vel_y;
            color_idx = (color_idx + 1) % 5;
        }
    }

    accent = palette[color_idx];
    gfx_blend_rect(box_x, box_y, bw, bh, 0x0A0E14u, 224);
    gfx_stroke_rect(box_x, box_y, bw, bh, 3 * scale, accent);
    gfx_draw_text(
        box_x + (bw - tw) / 2,
        box_y + (bh - th) / 2,
        label,
        txt_scale,
        accent
    );
}

void player_hud_render_player(const app_state_t *st)
{
    int fw = 0, fh = 0;
    const u32 *frame_px = player_lock_current_frame(&fw, &fh);
    int scr_w = gfx_width();
    int scr_h = gfx_height();
    int sx, sy, sw, sh;
    int scale = (scr_h >= 900) ? 2 : 1;
    u64 now = app_now_ms();
    int paused = audio_out_is_paused();
    int muted = audio_out_is_muted();
    const channel_info_t *ch = (st->playing_channel_idx >= 0 && st->playing_channel_idx < st->channel_count)
                               ? &st->channels[st->playing_channel_idx]
                               : NULL;

    if (st->player_no_signal) {
        if (frame_px) player_unlock_current_frame();
        render_no_signal_static(scr_w, scr_h, scale);
    } else if (frame_px && fw > 0 && fh > 0) {
        int dst_w = scr_w;
        int dst_h = (scr_w * fh) / fw;
        int dx = 0;
        int dy = (scr_h - dst_h) / 2;
        if (dst_h > scr_h) {
            dst_h = scr_h;
            dst_w = (scr_h * fw) / fh;
            dx = (scr_w - dst_w) / 2;
            dy = 0;
        }
        gfx_blit_xrgb_scaled(frame_px, fw, fh, dx, dy, dst_w, dst_h);
        player_unlock_current_frame();
    } else {
        char tune_msg[128];
        if (frame_px) player_unlock_current_frame();
        if (ch) {
            snprintf(tune_msg, sizeof(tune_msg), "Tuning CH %02d - %s ...", ch->number, ch->name);
        } else {
            snprintf(tune_msg, sizeof(tune_msg), "Tuning live broadcast...");
        }
        player_hud_render_splash(tune_msg);
    }

    gfx_safe_area(&sx, &sy, &sw, &sh);

    /* top-right persistent status pills when muted or paused */
    if (muted || paused) {
        char badge_txt[64];
        int bw;
        snprintf(
            badge_txt,
            sizeof(badge_txt),
            "%s%s%s",
            paused ? "PAUSED ([R1] Live)" : "",
            (paused && muted) ? " | " : "",
            muted ? "MUTED" : ""
        );
        bw = gfx_text_width(badge_txt, scale) + 16 * scale;
        gfx_blend_rect(sx + sw - bw, sy, bw, 20 * scale, 0x101828u, 220);
        gfx_stroke_rect(sx + sw - bw, sy, bw, 20 * scale, 1, 0xFFEBB92Du);
        gfx_draw_text(sx + sw - bw + 8 * scale, sy + 6 * scale, badge_txt, scale, 0xFFFFD86Bu);
    }

    /* details modal card toggled by square */
    if (st->player_details_open && ch) {
        int dw = (sw * 68) / 100;
        int dh = (sh * 52) / 100;
        int dx = sx + (sw - dw) / 2;
        int dy = sy + (sh - dh) / 3;
        char hdr[112];

        gfx_blend_rect(dx, dy, dw, dh, 0x0C1422u, 232);
        gfx_stroke_rect(dx, dy, dw, dh, 2, ch->color_rgb);

        snprintf(hdr, sizeof(hdr), "CH %02d %s  -  %s", ch->number, ch->name, kind_label_hud(ch->now_kind));
        gfx_draw_text_trunc(dx + 16, dy + 12 * scale, dw - 32, hdr, scale, 0xFFFFD86Bu);
        gfx_draw_text_trunc(dx + 16, dy + 28 * scale, dw - 32, ch->now_title, scale, 0xFFFFFFFFu);
        gfx_draw_text_wrapped(dx + 16, dy + 46 * scale, dw - 32, 5, ch->now_desc, scale, 0xFFCAD8ECu);

        if (ch->next_title[0]) {
            char nxt[140];
            snprintf(nxt, sizeof(nxt), "Up next: %s", ch->next_title);
            gfx_draw_text_trunc(dx + 16, dy + dh - 24 * scale, dw - 32, nxt, scale, 0xFF72CAFAu);
        }
    }

    /* auto-hide bottom osd + dualshock 3 controls bar */
    if (ch && (now < st->hud_visible_until_ms || paused || st->player_details_open)) {
        int ftr_h = 24 * scale;
        int osd_h = 56 * scale;
        int osd_y = sy + sh - ftr_h - osd_h;
        char title_line[128];
        char sub_line[140];

        gfx_blend_rect(sx, osd_y, sw, osd_h, 0x0B121Eu, 222);
        gfx_fill_rect(sx, osd_y, 6 * scale, osd_h, ch->color_rgb);
        gfx_stroke_rect(sx, osd_y, sw, osd_h, 1, 0xFF2D486Cu);

        snprintf(
            title_line,
            sizeof(title_line),
            "CH %02d  %s%s   [%s]   [%s %dp/%dfps]",
            ch->number,
            ch->is_favorite ? "* " : "",
            ch->name,
            kind_label_hud(ch->now_kind),
            player_quality_label(st),
            st->cfg.video_h,
            st->cfg.video_fps
        );
        gfx_draw_text_trunc(sx + 16 * scale, osd_y + 7 * scale, sw - 32 * scale, title_line, scale, 0xFFFFD86Bu);

        snprintf(
            sub_line,
            sizeof(sub_line),
            "%s   (%d:%02d / %d:%02d)%s%s",
            ch->now_title,
            ch->now_elapsed / 60,
            ch->now_elapsed % 60,
            ch->now_duration / 60,
            ch->now_duration % 60,
            ch->next_title[0] ? "   |   Next: " : "",
            ch->next_title[0] ? ch->next_title : ""
        );
        gfx_draw_text_trunc(sx + 16 * scale, osd_y + 23 * scale, sw - 32 * scale, sub_line, scale, 0xFFF2F6FFu);

        gfx_draw_progress_bar(
            sx + 16 * scale,
            osd_y + osd_h - 11 * scale,
            sw - 32 * scale,
            5 * scale,
            ch->now_progress,
            0xFF1D2C44u,
            ch->color_rgb
        );

        gfx_draw_context_footer(ctx_player, sx, sy + sh - ftr_h, sw, ftr_h);
    }
}

void player_hud_handle_player_input(app_state_t *st, const pad_input_t *pad)
{
    u64 now = app_now_ms();

    if (pad->dir_up) {
        player_zap_relative(st, -1);
        return;
    }
    if (pad->dir_down) {
        player_zap_relative(st, 1);
        return;
    }
    if (pad->dir_left || pad->dir_right) {
        st->hud_visible_until_ms = now + 5000ULL;
    }

    if (controls_action_pressed(ctx_player, act_mute_toggle, pad)) {
        player_toggle_mute();
        st->hud_visible_until_ms = now + 3500ULL;
    }
    if (controls_action_pressed(ctx_player, act_return_live, pad)) {
        player_return_to_live(st);
        return;
    }
    if (controls_action_pressed(ctx_player, act_cycle_quality, pad)) {
        player_hud_show_loading("Switching stream quality...", 0.50f);
        player_cycle_quality(st);
        return;
    }
    if (controls_action_pressed(ctx_player, act_primary_confirm, pad)) {
        if (now < st->hud_visible_until_ms) {
            st->hud_visible_until_ms = 0;
        } else {
            st->hud_visible_until_ms = now + 4500ULL;
        }
    }
    if (controls_action_pressed(ctx_player, act_back_or_clear, pad)) {
        if (st->player_details_open) {
            st->player_details_open = 0;
        } else {
            player_stop_stream(st);
            st->player_no_signal = 0;
            st->screen = screen_guide;
        }
        return;
    }
    if (controls_action_pressed(ctx_player, act_favorite_toggle, pad)) {
        if (st->playing_channel_idx >= 0 && st->playing_channel_idx < st->channel_count) {
            favorites_toggle_channel(st, st->playing_channel_idx);
            net_rebuild_filtered_channels(st);
            st->hud_visible_until_ms = now + 3500ULL;
        }
    }
    if (controls_action_pressed(ctx_player, act_search_or_details, pad)) {
        st->player_details_open = !st->player_details_open;
        if (st->player_details_open) {
            st->hud_visible_until_ms = now + 6000ULL;
        }
    }
    if (controls_action_pressed(ctx_player, act_refresh_or_pause, pad)) {
        player_toggle_pause();
        st->hud_visible_until_ms = now + 4500ULL;
    }
}

void player_hud_render_error(const app_state_t *st)
{
    int sx, sy, sw, sh;
    int scale = (gfx_height() >= 900) ? 2 : 1;
    int ftr_h = 24 * scale;
    int bx, by, bw, bh;
    char srv_line[128];

    gfx_safe_area(&sx, &sy, &sw, &sh);
    bw = (sw * 74) / 100;
    bh = (sh * 54) / 100;
    bx = sx + (sw - bw) / 2;
    by = sy + (sh - ftr_h - bh) / 2;

    gfx_fill_rect(bx, by, bw, bh, 0xFF161A28u);
    gfx_stroke_rect(bx, by, bw, bh, 2, 0xFFD94A52u);
    gfx_fill_rect(bx, by, bw, 6 * scale, 0xFFD94A52u);

    gfx_draw_text(bx + 20, by + 16 * scale, "CONNECTION OR STREAM ERROR", scale + 1, 0xFFFF828Au);

    snprintf(
        srv_line,
        sizeof(srv_line),
        "Server: %s:%d  |  Mode: %s  |  v%s",
        st->cfg.active_server_host[0] ? st->cfg.active_server_host : st->cfg.server_host,
        st->cfg.server_port,
        st->cfg.auto_discover ? "AUTO" : "MANUAL",
        SPELUNKR_APP_VERSION
    );
    gfx_draw_text_trunc(bx + 20, by + 42 * scale, bw - 40, srv_line, scale, 0xFF8CD6FFu);

    gfx_draw_text_wrapped(
        bx + 20,
        by + 62 * scale,
        bw - 40,
        4,
        st->error_message[0] ? st->error_message : "Check if the Python server is running on the same local network.",
        scale,
        0xFFE4ECF8u
    );

    gfx_draw_text(
        bx + 20,
        by + bh - 24 * scale,
        "[X] Retry   [^] Auto-Discover (UDP)   [[]] Edit IP:Port",
        scale,
        0xFFFFD86Bu
    );

    gfx_draw_context_footer(ctx_error, sx, sy + sh - ftr_h, sw, ftr_h);
}

void player_hud_handle_error_input(app_state_t *st, const pad_input_t *pad)
{
    if (pad->dir_up && st->channel_count > 0 && st->prev_screen == screen_player) {
        player_zap_relative(st, -1);
        return;
    }
    if (pad->dir_down && st->channel_count > 0 && st->prev_screen == screen_player) {
        player_zap_relative(st, 1);
        return;
    }

    if (controls_action_pressed(ctx_error, act_primary_confirm, pad)) {
        if (st->prev_screen == screen_player && st->channel_count > 0) {
            player_hud_show_loading("Reconnecting to channel...", 0.45f);
            if (net_check_health(st, st->cfg.active_server_host, st->cfg.server_port, 3000)) {
                player_tune_channel(st, st->playing_channel_idx);
                return;
            }
        }
        player_hud_show_loading("Searching for Spelunkr server on LAN...", 0.35f);
        if (discovery_connect_best_server(st, 0)) {
            player_hud_show_loading("Server found! Loading channels...", 0.78f);
            if (net_fetch_catalog(st, 1)) {
                st->screen = screen_guide;
            }
        }
        return;
    }

    if (controls_action_pressed(ctx_error, act_auto_discover, pad)) {
        player_hud_show_loading("Auto-discovering server on LAN (UDP)...", 0.35f);
        if (discovery_connect_best_server(st, 1)) {
            player_hud_show_loading("Server found! Loading channels...", 0.78f);
            if (net_fetch_catalog(st, 1)) {
                st->screen = screen_guide;
            }
        }
        return;
    }

    if (controls_action_pressed(ctx_error, act_edit_server, pad)) {
        st->modal = modal_server_input;
        if (st->cfg.active_server_host[0]) {
            snprintf(st->kb_buffer, sizeof(st->kb_buffer), "%s:%d", st->cfg.active_server_host, st->cfg.server_port);
        } else {
            snprintf(st->kb_buffer, sizeof(st->kb_buffer), "auto");
        }
        st->kb_row = 0;
        st->kb_col = 0;
        return;
    }

    if (controls_action_pressed(ctx_error, act_back_or_clear, pad)) {
        if (st->channel_count > 0) {
            st->screen = screen_guide;
        }
        return;
    }

    if (controls_action_pressed(ctx_error, act_refresh_or_pause, pad)) {
        if (st->cfg.active_server_host[0]) {
            net_check_health(st, st->cfg.active_server_host, st->cfg.server_port, 2000);
        }
    }
}
