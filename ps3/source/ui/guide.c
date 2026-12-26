/* channel guide renderer, category/search filtering, lazy thumbnails, and d-pad text modal */
#include "guide.h"
#include "../core/config.h"
#include "../core/discovery.h"
#include "../core/favorites.h"
#include "../core/net_client.h"
#include "../playback/player.h"
#include "../playback/video_decode.h"
#include "gfx.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/thread.h>
#include <time.h>

static volatile int g_thumb_busy = 0;
static app_state_t *g_thumb_state = NULL;
static int g_thumb_target_idx = -1;
static u64 g_last_nav_ms = 0;
static int g_last_sel_idx = -1;

static void thumb_worker_entry(void *arg)
{
    int cidx = g_thumb_target_idx;
    app_state_t *st = g_thumb_state;
    (void)arg;
    if (st && cidx >= 0 && cidx < st->channel_count) {
        channel_info_t *ch = &st->channels[cidx];
        char path[140];
        unsigned char *jpg = NULL;
        size_t jpg_len = 0;
        int status = 0;
        snprintf(path, sizeof(path), "%s?w=160&h=90", ch->thumb_url);
        if (net_http_get_bytes(st->cfg.active_server_host, st->cfg.server_port, path, 5000, &jpg, &jpg_len, &status, NULL)) {
            u32 *px = NULL;
            int w = 0, h = 0;
            if (video_decode_jpeg_alloc(jpg, jpg_len, &px, &w, &h)) {
                ch->thumb.pixels = px;
                ch->thumb.width = w;
                ch->thumb.height = h;
                ch->thumb.loaded = 1;
            }
        }
        free(jpg);
    }
    g_thumb_busy = 0;
}

#define KB_ROWS 5
#define KB_COLS 10

static const char *g_kb_grid[KB_ROWS][KB_COLS] = {
    { "1", "2", "3", "4", "5", "6", "7", "8", "9", "0" },
    { "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P" },
    { "A", "S", "D", "F", "G", "H", "J", "K", "L", ":" },
    { "Z", "X", "C", "V", "B", "N", "M", ".", "-", "_" },
    { "SPACE", "SPACE", "DEL", "DEL", "CLEAR", "CLEAR", "AUTO", "AUTO", "OK", "OK" }
};

static void format_utc_clock(const app_state_t *st, char *out, size_t out_sz)
{
    time_t ep = (time_t)((s64)(app_now_ms() / 1000ULL) + st->clock_offset_sec);
    struct tm *gtm = gmtime(&ep);
    if (gtm) {
        snprintf(out, out_sz, "%02d:%02d UTC", gtm->tm_hour, gtm->tm_min);
    } else {
        snprintf(out, out_sz, "--:-- UTC");
    }
}

static const char *kind_badge_pt(const char *kind)
{
    if (!kind) return "LIVE";
    if (strcmp(kind, "slideshow") == 0) return "SLIDESHOW";
    if (strcmp(kind, "break") == 0)     return "BREAK";
    if (strcmp(kind, "ad") == 0)        return "ARCHIVE";
    if (strcmp(kind, "up_next") == 0)   return "UP NEXT";
    return "LIVE";
}

void guide_render(const app_state_t *st)
{
    int sx, sy, sw, sh;
    int scale = (gfx_height() >= 900) ? 2 : 1;
    int hdr_h = 34 * scale;
    int ftr_h = 24 * scale;
    int body_y, body_h;
    int list_w, detail_x, detail_w;
    int row_h = 26 * scale;
    int visible_rows;
    char clk_buf[32];
    char cat_buf[80];
    int i;

    gfx_safe_area(&sx, &sy, &sw, &sh);

    /* top broadcast header bar */
    gfx_fill_rect(sx, sy, sw, hdr_h, 0xFF131E30u);
    gfx_stroke_rect(sx, sy, sw, hdr_h, 2, 0xFF2D4C74u);

    gfx_draw_text(sx + 14, sy + 6 * scale, "SPELUNKR TV v" SPELUNKR_APP_VERSION, scale + 1, 0xFFF4F8FFu);

    {
        const char *cat_name = (st->active_category_idx >= 0 && st->active_category_idx < st->category_count)
                               ? st->categories[st->active_category_idx]
                               : "All";
        snprintf(cat_buf, sizeof(cat_buf), "< L1  [%s]  R1 >", cat_name);
        gfx_draw_text(sx + (195 * scale), sy + 10 * scale, cat_buf, scale, 0xFF72CAFAu);
    }

    {
        u32 badge_col = st->health.using_backup ? 0xFFD68C24u : 0xFF22A45Du;
        const char *mode_txt = st->health.using_backup ? "BACKUP" : "LIVE";
        int bx = sx + sw - (210 * scale);
        gfx_fill_rect(bx, sy + 7 * scale, 54 * scale, 18 * scale, badge_col);
        gfx_draw_text(bx + 6 * scale, sy + 11 * scale, mode_txt, scale, 0xFFFFFFFFu);

        format_utc_clock(st, clk_buf, sizeof(clk_buf));
        gfx_draw_text(bx + 62 * scale, sy + 6 * scale, clk_buf, scale, 0xFFDCE6F5u);
        gfx_draw_text(bx + 62 * scale, sy + 19 * scale, "[SELECT] Controls", scale, 0xFFEBB92Du);
    }

    body_y = sy + hdr_h + (6 * scale);
    body_h = sh - hdr_h - ftr_h - (12 * scale);
    list_w = (sw * 58) / 100;
    detail_x = sx + list_w + (8 * scale);
    detail_w = sw - list_w - (8 * scale);

    /* search filter indicator if active */
    if (st->search_query[0] != '\0') {
        char sline[128];
        snprintf(sline, sizeof(sline), "Filter: \"%s\"  ([O] Clear)", st->search_query);
        gfx_fill_rect(sx, body_y, list_w, 18 * scale, 0xFF263854u);
        gfx_draw_text_trunc(sx + 10, body_y + 4 * scale, list_w - 20, sline, scale, 0xFFFFD86Bu);
        body_y += 20 * scale;
        body_h -= 20 * scale;
    }

    visible_rows = body_h / row_h;
    if (visible_rows < 1) visible_rows = 1;

    gfx_fill_rect(sx, body_y, list_w, body_h, 0xFF0E1624u);
    gfx_stroke_rect(sx, body_y, list_w, body_h, 1, 0xFF253A58u);

    if (st->filtered_count == 0) {
        gfx_draw_text(sx + 18, body_y + 24 * scale, "No channels match the current filter.", scale, 0xFFAABBD2u);
        gfx_draw_text(sx + 18, body_y + 42 * scale, "Press [O] to clear search or L1/R1 to change category.", scale, 0xFF72CAFAu);
    } else {
        for (i = 0; i < visible_rows; i++) {
            int fpos = st->guide_scroll_top + i;
            int ry = body_y + i * row_h;
            int is_sel;
            const channel_info_t *ch;
            char ch_label[96];
            const char *prog_line;

            if (fpos >= st->filtered_count) break;
            ch = &st->channels[st->filtered_indices[fpos]];
            is_sel = (fpos == st->selected_filtered_pos);

            gfx_fill_rect(sx + 2, ry + 1, list_w - 4, row_h - 2, is_sel ? 0xFF1F3554u : 0xFF121C2Eu);
            if (is_sel) {
                gfx_stroke_rect(sx + 2, ry + 1, list_w - 4, row_h - 2, 2, 0xFF66C2FFu);
            }
            gfx_fill_rect(sx + 4, ry + 3, 5 * scale, row_h - 6, ch->color_rgb);

            snprintf(
                ch_label,
                sizeof(ch_label),
                "%02d %s%s",
                ch->number,
                ch->is_favorite ? "* " : "",
                ch->name
            );
            gfx_draw_text_trunc(
                sx + 12 * scale,
                ry + 4 * scale,
                (list_w * 42) / 100,
                ch_label,
                scale,
                ch->is_favorite ? 0xFFFFD65Au : 0xFFF2F6FCu
            );

            prog_line = (st->guide_preview_next && ch->next_title[0]) ? ch->next_title : ch->now_title;
            gfx_draw_text_trunc(
                sx + (list_w * 45) / 100,
                ry + 4 * scale,
                (list_w * 52) / 100,
                prog_line[0] ? prog_line : ch->name,
                scale,
                st->guide_preview_next ? 0xFFA4D8FFu : 0xFFD2DFEEu
            );

            gfx_draw_progress_bar(
                sx + 12 * scale,
                ry + row_h - (6 * scale),
                list_w - (20 * scale),
                3 * scale,
                ch->now_progress,
                0xFF1B2940u,
                ch->color_rgb
            );
        }
    }

    /* right-side preview card for highlighted channel */
    gfx_fill_rect(detail_x, sy + hdr_h + 6 * scale, detail_w, sh - hdr_h - ftr_h - 12 * scale, 0xFF101928u);
    gfx_stroke_rect(detail_x, sy + hdr_h + 6 * scale, detail_w, sh - hdr_h - ftr_h - 12 * scale, 1, 0xFF2B4568u);

    if (st->filtered_count > 0 && st->selected_filtered_pos >= 0 && st->selected_filtered_pos < st->filtered_count) {
        const channel_info_t *sel = &st->channels[st->filtered_indices[st->selected_filtered_pos]];
        int dy = sy + hdr_h + 14 * scale;
        int dx = detail_x + 12 * scale;
        int dw = detail_w - 24 * scale;
        int thumb_w = 160 * scale;
        int thumb_h = 90 * scale;
        char head_txt[96];
        char time_txt[80];

        if (thumb_w > dw) {
            thumb_w = dw;
            thumb_h = (thumb_w * 9) / 16;
        }

        snprintf(head_txt, sizeof(head_txt), "CH %02d - %s", sel->number, sel->name);
        gfx_draw_text_trunc(dx, dy, dw, head_txt, scale, 0xFFFFD86Bu);
        dy += 14 * scale;

        if (sel->thumb.loaded && sel->thumb.pixels) {
            gfx_blit_xrgb_scaled(sel->thumb.pixels, sel->thumb.width, sel->thumb.height, dx, dy, thumb_w, thumb_h);
        } else {
            gfx_fill_rect(dx, dy, thumb_w, thumb_h, 0xFF182438u);
            gfx_fill_rect(dx, dy, thumb_w, 5 * scale, sel->color_rgb);
            gfx_draw_text_trunc(dx + 10, dy + thumb_h / 2 - 4 * scale, thumb_w - 20, sel->name, scale, 0xFF9BB4D4u);
        }
        gfx_stroke_rect(dx, dy, thumb_w, thumb_h, 1, sel->color_rgb);
        dy += thumb_h + 10 * scale;

        snprintf(
            time_txt,
            sizeof(time_txt),
            "%s [%s]  (%d / %d min)",
            st->guide_preview_next ? "UP NEXT" : "ON AIR",
            kind_badge_pt(sel->now_kind),
            sel->now_elapsed / 60,
            sel->now_duration / 60
        );
        gfx_draw_text_trunc(dx, dy, dw, time_txt, scale, 0xFF68C8FAu);
        dy += 13 * scale;

        gfx_draw_text_trunc(
            dx,
            dy,
            dw,
            st->guide_preview_next ? sel->next_title : sel->now_title,
            scale,
            0xFFF4F8FFu
        );
        dy += 14 * scale;

        dy += gfx_draw_text_wrapped(
            dx,
            dy,
            dw,
            4,
            st->guide_preview_next ? sel->next_desc : sel->now_desc,
            scale,
            0xFFBCCCE2u
        );
        dy += 8 * scale;

        if (!st->guide_preview_next && sel->next_title[0]) {
            char nxt_line[128];
            snprintf(nxt_line, sizeof(nxt_line), "Up next: %s", sel->next_title);
            gfx_draw_text_trunc(dx, dy, dw, nxt_line, scale, 0xFFEBB92Du);
        }
    }

    gfx_draw_context_footer(ctx_guide, sx, sy + sh - ftr_h, sw, ftr_h);
}

void guide_handle_input(app_state_t *st, const pad_input_t *pad)
{
    int visible_rows = (gfx_height() >= 900) ? 14 : 11;

    if (pad->dir_up && st->filtered_count > 0) {
        st->selected_filtered_pos--;
        if (st->selected_filtered_pos < 0) {
            st->selected_filtered_pos = st->filtered_count - 1;
        }
    } else if (pad->dir_down && st->filtered_count > 0) {
        st->selected_filtered_pos++;
        if (st->selected_filtered_pos >= st->filtered_count) {
            st->selected_filtered_pos = 0;
        }
    }

    if (st->selected_filtered_pos < st->guide_scroll_top) {
        st->guide_scroll_top = st->selected_filtered_pos;
    } else if (st->selected_filtered_pos >= st->guide_scroll_top + visible_rows) {
        st->guide_scroll_top = st->selected_filtered_pos - visible_rows + 1;
    }

    if (pad->dir_left || pad->dir_right) {
        st->guide_preview_next = !st->guide_preview_next;
    }

    if (controls_action_pressed(ctx_guide, act_cat_prev, pad) && st->category_count > 0) {
        st->active_category_idx--;
        if (st->active_category_idx < 0) st->active_category_idx = st->category_count - 1;
        st->guide_scroll_top = 0;
        net_rebuild_filtered_channels(st);
    } else if (controls_action_pressed(ctx_guide, act_cat_next, pad) && st->category_count > 0) {
        st->active_category_idx = (st->active_category_idx + 1) % st->category_count;
        st->guide_scroll_top = 0;
        net_rebuild_filtered_channels(st);
    }

    if (controls_action_pressed(ctx_guide, act_primary_confirm, pad)) {
        if (st->filtered_count > 0 && st->selected_filtered_pos >= 0 && st->selected_filtered_pos < st->filtered_count) {
            int ch_idx = st->filtered_indices[st->selected_filtered_pos];
            player_tune_channel(st, ch_idx);
        }
        return;
    }

    if (controls_action_pressed(ctx_guide, act_favorite_toggle, pad)) {
        if (st->filtered_count > 0 && st->selected_filtered_pos >= 0 && st->selected_filtered_pos < st->filtered_count) {
            int ch_idx = st->filtered_indices[st->selected_filtered_pos];
            favorites_toggle_channel(st, ch_idx);
            net_rebuild_filtered_channels(st);
        }
    }

    if (controls_action_pressed(ctx_guide, act_back_or_clear, pad)) {
        if (st->search_query[0] != '\0' || st->active_category_idx != 0) {
            st->search_query[0] = '\0';
            st->active_category_idx = 0;
            st->guide_scroll_top = 0;
            net_rebuild_filtered_channels(st);
        }
    }

    if (controls_action_pressed(ctx_guide, act_search_or_details, pad)) {
        st->modal = modal_search_input;
        strncpy(st->kb_buffer, st->search_query, sizeof(st->kb_buffer) - 1);
        st->kb_buffer[sizeof(st->kb_buffer) - 1] = '\0';
        st->kb_row = 1;
        st->kb_col = 0;
    }

    if (controls_action_pressed(ctx_guide, act_refresh_or_pause, pad)) {
        net_fetch_catalog(st, 1);
    }
}

void guide_step_background(app_state_t *st, const pad_input_t *pad)
{
    u64 now = app_now_ms();

    /* automatic catalog refresh every 15 minutes */
    if (now - st->last_catalog_refresh_ms >= 900000ULL) {
        net_fetch_catalog(st, 0);
        return;
    }

    /* async debounced thumbnail loader so channel scrolling stays instant at 60 fps */
    if (!g_thumb_busy && st->filtered_count > 0 &&
        st->selected_filtered_pos >= 0 && st->selected_filtered_pos < st->filtered_count) {
        int cidx = st->filtered_indices[st->selected_filtered_pos];
        if (cidx != g_last_sel_idx) {
            g_last_sel_idx = cidx;
            g_last_nav_ms = now;
        } else if ((now - g_last_nav_ms) >= 220ULL) {
            channel_info_t *ch = &st->channels[cidx];
            if (!ch->thumb.attempted && !ch->thumb.loaded && ch->thumb_url[0] != '\0') {
                sys_ppu_thread_t tid;
                ch->thumb.attempted = 1;
                g_thumb_state = st;
                g_thumb_target_idx = cidx;
                g_thumb_busy = 1;
                if (sysThreadCreate(&tid, thumb_worker_entry, NULL, 700, 65536, 0, "spkr_thumb") != 0) {
                    g_thumb_busy = 0;
                }
            }
        }
    }
}

void guide_render_modal(const app_state_t *st)
{
    int sx, sy, sw, sh;
    int scale = (gfx_height() >= 900) ? 2 : 1;
    int mw, mh, mx, my;
    int r, c;
    const char *title;

    if (st->modal == modal_none) return;
    gfx_safe_area(&sx, &sy, &sw, &sh);
    gfx_blend_rect(0, 0, gfx_width(), gfx_height(), 0x05080Eu, 210);

    mw = (sw * 76) / 100;
    mh = (sh * 68) / 100;
    mx = sx + (sw - mw) / 2;
    my = sy + (sh - mh) / 2;

    gfx_fill_rect(mx, my, mw, mh, 0xFF121C2Eu);
    gfx_stroke_rect(mx, my, mw, mh, 2, 0xFF5AB8F5u);

    title = (st->modal == modal_search_input)
            ? "SEARCH CHANNEL OR PROGRAM"
            : "SERVER SETTINGS (IP:PORT OR AUTO)";
    gfx_draw_text(mx + 18, my + 12 * scale, title, scale, 0xFFFFD86Bu);

    gfx_fill_rect(mx + 18, my + 30 * scale, mw - 36, 22 * scale, 0xFF0A101Au);
    gfx_stroke_rect(mx + 18, my + 30 * scale, mw - 36, 22 * scale, 1, 0xFF4A78B0u);
    gfx_draw_text_trunc(mx + 26, my + 37 * scale, mw - 52, st->kb_buffer[0] ? st->kb_buffer : "_", scale, 0xFFFFFFFFu);

    {
        int grid_y = my + 62 * scale;
        int cell_w = (mw - 36) / KB_COLS;
        int cell_h = 24 * scale;

        for (r = 0; r < KB_ROWS; r++) {
            for (c = 0; c < KB_COLS; c++) {
                const char *lbl = g_kb_grid[r][c];
                int span = 1;
                int is_sel;
                int kx, ky, kw;
                if (r == 4 && (c % 2 == 1)) {
                    continue;
                }
                if (r == 4) span = 2;
                is_sel = (st->kb_row == r && (st->kb_col == c || (r == 4 && st->kb_col == c + 1)));
                kx = mx + 18 + c * cell_w;
                ky = grid_y + r * cell_h;
                kw = cell_w * span - 4;

                gfx_fill_rect(kx, ky, kw, cell_h - 4, is_sel ? 0xFF2B6CB0u : 0xFF1A2840u);
                if (is_sel) {
                    gfx_stroke_rect(kx, ky, kw, cell_h - 4, 2, 0xFFFFFFFFu);
                }
                gfx_draw_text(
                    kx + (kw - gfx_text_width(lbl, scale)) / 2,
                    ky + (cell_h - 4 - 8 * scale) / 2,
                    lbl,
                    scale,
                    0xFFF2F6FFu
                );
            }
        }
    }

    gfx_draw_text(
        mx + 18,
        my + mh - 20 * scale,
        "[X] Type   [[]] Backspace   [START] Confirm   [O] Cancel",
        scale,
        0xFF8CD6FFu
    );
}

static void apply_modal_submission(app_state_t *st)
{
    if (st->modal == modal_search_input) {
        strncpy(st->search_query, st->kb_buffer, sizeof(st->search_query) - 1);
        st->search_query[sizeof(st->search_query) - 1] = '\0';
        st->guide_scroll_top = 0;
        net_rebuild_filtered_channels(st);
        st->modal = modal_none;
    } else if (st->modal == modal_server_input) {
        if (st->kb_buffer[0] == '\0' || strcmp(st->kb_buffer, "auto") == 0 || strcmp(st->kb_buffer, "AUTO") == 0) {
            strncpy(st->cfg.server_host, "auto", sizeof(st->cfg.server_host) - 1);
            st->cfg.auto_discover = 1;
            config_save(&st->cfg);
            st->modal = modal_none;
            if (discovery_connect_best_server(st, 1) && net_fetch_catalog(st, 1)) {
                st->screen = screen_guide;
            } else {
                st->screen = screen_error;
            }
        } else {
            char host_part[64];
            char *colon;
            strncpy(host_part, st->kb_buffer, sizeof(host_part) - 1);
            host_part[sizeof(host_part) - 1] = '\0';
            colon = strchr(host_part, ':');
            if (colon) {
                int p = atoi(colon + 1);
                *colon = '\0';
                if (p >= 1 && p <= 65535) {
                    st->cfg.server_port = p;
                }
            }
            if (host_part[0] != '\0' && strcmp(host_part, "127.0.0.1") != 0) {
                strncpy(st->cfg.server_host, host_part, sizeof(st->cfg.server_host) - 1);
                st->cfg.auto_discover = 1;
                config_save(&st->cfg);
            }
            st->modal = modal_none;
            if (discovery_connect_best_server(st, 0) && net_fetch_catalog(st, 1)) {
                st->screen = screen_guide;
            } else {
                st->screen = screen_error;
            }
        }
    }
}

int guide_handle_modal_input(app_state_t *st, const pad_input_t *pad)
{
    size_t blen;
    if (st->modal == modal_none) {
        return 0;
    }

    if (pad->dir_up) {
        st->kb_row = (st->kb_row + KB_ROWS - 1) % KB_ROWS;
    } else if (pad->dir_down) {
        st->kb_row = (st->kb_row + 1) % KB_ROWS;
    }
    if (pad->dir_left) {
        int step = (st->kb_row == 4) ? 2 : 1;
        st->kb_col = (st->kb_col + KB_COLS - step) % KB_COLS;
    } else if (pad->dir_right) {
        int step = (st->kb_row == 4) ? 2 : 1;
        st->kb_col = (st->kb_col + step) % KB_COLS;
    }
    if (st->kb_row == 4 && (st->kb_col % 2 == 1)) {
        st->kb_col--;
    }

    if (pad->pressed_mask & BTN_MASK_CIRCLE) {
        st->modal = modal_none;
        return 1;
    }
    if (pad->pressed_mask & BTN_MASK_SQUARE) {
        blen = strlen(st->kb_buffer);
        if (blen > 0) st->kb_buffer[blen - 1] = '\0';
        return 1;
    }
    if (pad->pressed_mask & BTN_MASK_START) {
        apply_modal_submission(st);
        return 1;
    }
    if (pad->pressed_mask & BTN_MASK_CROSS) {
        const char *key = g_kb_grid[st->kb_row][st->kb_col];
        blen = strlen(st->kb_buffer);
        if (strcmp(key, "SPACE") == 0) {
            if (blen + 1 < sizeof(st->kb_buffer)) {
                st->kb_buffer[blen] = ' ';
                st->kb_buffer[blen + 1] = '\0';
            }
        } else if (strcmp(key, "DEL") == 0) {
            if (blen > 0) st->kb_buffer[blen - 1] = '\0';
        } else if (strcmp(key, "CLEAR") == 0) {
            st->kb_buffer[0] = '\0';
        } else if (strcmp(key, "AUTO") == 0) {
            strncpy(st->kb_buffer, "auto", sizeof(st->kb_buffer) - 1);
            if (st->modal == modal_server_input) {
                apply_modal_submission(st);
            }
        } else if (strcmp(key, "OK") == 0) {
            apply_modal_submission(st);
        } else {
            char ch = key[0];
            if (st->modal == modal_search_input && ch >= 'A' && ch <= 'Z') {
                ch = (char)(ch - 'A' + 'a');
            }
            if (blen + 1 < sizeof(st->kb_buffer)) {
                st->kb_buffer[blen] = ch;
                st->kb_buffer[blen + 1] = '\0';
            }
        }
        return 1;
    }
    return 1;
}
