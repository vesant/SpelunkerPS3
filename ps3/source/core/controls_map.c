/* dualshock 3 mapping table feeding footer badges, select overlay, and input dispatch */
#include "controls_map.h"
#include <io/pad.h>
#include <string.h>

static const control_binding_t g_bindings[] = {
    /* channel guide context */
    { ctx_guide, btn_dpad_ud,  act_nav_vertical,      1, "Channels",   "Browse channels in the guide" },
    { ctx_guide, btn_dpad_lr,  act_nav_horizontal,    0, "Now/Next",   "Toggle On Air / Up Next preview" },
    { ctx_guide, btn_l1,       act_cat_prev,          1, "Cat -",      "Previous category (All, Favorites, ...)" },
    { ctx_guide, btn_r1,       act_cat_next,          1, "Cat +",      "Next category" },
    { ctx_guide, btn_cross,    act_primary_confirm,   1, "Watch",      "Tune selected channel" },
    { ctx_guide, btn_circle,   act_back_or_clear,     0, "Clear",      "Clear search/filter or close panel" },
    { ctx_guide, btn_triangle, act_favorite_toggle,   1, "Favorite",   "Add or remove channel from Favorites" },
    { ctx_guide, btn_square,   act_search_or_details, 1, "Search",     "Search channel, number, or program" },
    { ctx_guide, btn_start,    act_refresh_or_pause,  0, "Refresh",    "Refresh catalog from server now" },
    { ctx_guide, btn_select,   act_controls_overlay,  1, "Controls",   "Toggle Controls + Diagnostics" },
    { ctx_guide, btn_ps,       act_quit_app,          0, "Quit",       "Exit app cleanly to XMB" },

    /* live player context */
    { ctx_player, btn_dpad_ud,  act_nav_vertical,      1, "Zap",       "Previous / next channel" },
    { ctx_player, btn_dpad_lr,  act_nav_horizontal,    0, "Up Next",   "Show HUD and preview next program" },
    { ctx_player, btn_l1,       act_mute_toggle,       1, "Mute",      "Mute / unmute audio" },
    { ctx_player, btn_r1,       act_return_live,       1, "Live",      "Return to live broadcast" },
    { ctx_player, btn_r2,       act_cycle_quality,     1, "Quality",   "Cycle quality (FAST / BALANCED / HIGH)" },
    { ctx_player, btn_cross,    act_primary_confirm,   1, "HUD",       "Show / hide info bar" },
    { ctx_player, btn_circle,   act_back_or_clear,     1, "Guide",     "Close stream and return to Guide" },
    { ctx_player, btn_triangle, act_favorite_toggle,   0, "Favorite",  "Add / remove channel from Favorites" },
    { ctx_player, btn_square,   act_search_or_details, 1, "Details",   "Toggle On Air + Up Next panel" },
    { ctx_player, btn_start,    act_refresh_or_pause,  1, "Pause",     "Pause / resume local playback" },
    { ctx_player, btn_select,   act_controls_overlay,  1, "Controls",  "Toggle Controls + Diagnostics" },
    { ctx_player, btn_ps,       act_quit_app,          0, "Quit",      "Close stream and exit to XMB" },

    /* error and retry context */
    { ctx_error, btn_cross,    act_primary_confirm,   1, "Retry",      "Retry connection and search network" },
    { ctx_error, btn_triangle, act_auto_discover,     1, "Auto-LAN",   "Auto-discover server on LAN (UDP)" },
    { ctx_error, btn_square,   act_edit_server,       1, "Edit IP",    "Manually edit server IP and port" },
    { ctx_error, btn_circle,   act_back_or_clear,     1, "Guide",      "Return to Guide if cached" },
    { ctx_error, btn_dpad_ud,  act_nav_vertical,      0, "Ch +/-",     "Switch to previous / next channel" },
    { ctx_error, btn_start,    act_refresh_or_pause,  0, "Status",     "Refresh server diagnostics" },
    { ctx_error, btn_select,   act_controls_overlay,  1, "Controls",   "Open Controls + Diagnostics" }
};

const control_binding_t *controls_get_table(int *out_count)
{
    if (out_count) {
        *out_count = (int)(sizeof(g_bindings) / sizeof(g_bindings[0]));
    }
    return g_bindings;
}

const char *controls_button_badge_text(button_id_e btn)
{
    switch (btn) {
        case btn_dpad_ud:  return "UP/DN";
        case btn_dpad_lr:  return "L/R";
        case btn_l1:       return "L1";
        case btn_r1:       return "R1";
        case btn_cross:    return "X";
        case btn_circle:   return "O";
        case btn_triangle: return "^";
        case btn_square:   return "[]";
        case btn_start:    return "START";
        case btn_select:   return "SELECT";
        case btn_ps:       return "PS";
        case btn_r2:       return "R2";
        default:           return "?";
    }
}

u32 controls_button_badge_color(button_id_e btn)
{
    switch (btn) {
        case btn_cross:    return 0xFF2868D8u;
        case btn_circle:   return 0xFFD63840u;
        case btn_triangle: return 0xFF24A464u;
        case btn_square:   return 0xFFD0489Cu;
        case btn_l1:
        case btn_r1:
        case btn_r2:       return 0xFF3A4862u;
        case btn_select:
        case btn_start:    return 0xFF42526Eu;
        default:           return 0xFF323E54u;
    }
}

int controls_button_is_round(button_id_e btn)
{
    return (btn == btn_cross || btn == btn_circle || btn == btn_triangle || btn == btn_square) ? 1 : 0;
}

static u32 button_id_to_mask(button_id_e btn)
{
    switch (btn) {
        case btn_dpad_ud:  return BTN_MASK_UP | BTN_MASK_DOWN;
        case btn_dpad_lr:  return BTN_MASK_LEFT | BTN_MASK_RIGHT;
        case btn_l1:       return BTN_MASK_L1;
        case btn_r1:       return BTN_MASK_R1;
        case btn_cross:    return BTN_MASK_CROSS;
        case btn_circle:   return BTN_MASK_CIRCLE;
        case btn_triangle: return BTN_MASK_TRIANGLE;
        case btn_square:   return BTN_MASK_SQUARE;
        case btn_start:    return BTN_MASK_START;
        case btn_select:   return BTN_MASK_SELECT;
        case btn_r2:       return BTN_MASK_R2;
        default:           return 0;
    }
}

void controls_poll_pad(pad_input_t *state, u64 now_ms)
{
    padInfo2 info;
    padData pdata;
    u32 current = state->held_mask;
    int got_active_port = 0;

    state->pressed_mask = 0;
    state->dir_up = 0;
    state->dir_down = 0;
    state->dir_left = 0;
    state->dir_right = 0;

    if (ioPadGetInfo2(&info) == 0) {
        u32 port;
        for (port = 0; port < MAX_PORT_NUM; port++) {
            if (info.port_status[port] & 1u) {
                got_active_port = 1;
                memset(&pdata, 0, sizeof(pdata));
                if (ioPadGetData(port, &pdata) == 0 && pdata.len > 0) {
                    u32 mask = 0;
                    if (pdata.BTN_UP || pdata.ANA_L_V < 0x30)    mask |= BTN_MASK_UP;
                    if (pdata.BTN_DOWN || pdata.ANA_L_V > 0xD0)  mask |= BTN_MASK_DOWN;
                    if (pdata.BTN_LEFT || pdata.ANA_L_H < 0x30)  mask |= BTN_MASK_LEFT;
                    if (pdata.BTN_RIGHT || pdata.ANA_L_H > 0xD0) mask |= BTN_MASK_RIGHT;
                    if (pdata.BTN_L1)       mask |= BTN_MASK_L1;
                    if (pdata.BTN_R1)       mask |= BTN_MASK_R1;
                    if (pdata.BTN_R2)       mask |= BTN_MASK_R2;
                    if (pdata.BTN_CROSS)    mask |= BTN_MASK_CROSS;
                    if (pdata.BTN_CIRCLE)   mask |= BTN_MASK_CIRCLE;
                    if (pdata.BTN_TRIANGLE) mask |= BTN_MASK_TRIANGLE;
                    if (pdata.BTN_SQUARE)   mask |= BTN_MASK_SQUARE;
                    if (pdata.BTN_START)    mask |= BTN_MASK_START;
                    if (pdata.BTN_SELECT)   mask |= BTN_MASK_SELECT;
                    current = mask;
                }
                break;
            }
        }
    }

    if (!got_active_port) {
        current = 0;
    }

    state->pressed_mask = current & (~state->held_mask);
    state->held_mask = current;

    if (state->pressed_mask & (BTN_MASK_UP | BTN_MASK_DOWN | BTN_MASK_LEFT | BTN_MASK_RIGHT)) {
        state->dir_up = (state->pressed_mask & BTN_MASK_UP) ? 1 : 0;
        state->dir_down = (state->pressed_mask & BTN_MASK_DOWN) ? 1 : 0;
        state->dir_left = (state->pressed_mask & BTN_MASK_LEFT) ? 1 : 0;
        state->dir_right = (state->pressed_mask & BTN_MASK_RIGHT) ? 1 : 0;
        state->next_repeat_ms = now_ms + 340;
    } else if ((current & (BTN_MASK_UP | BTN_MASK_DOWN | BTN_MASK_LEFT | BTN_MASK_RIGHT)) &&
               now_ms >= state->next_repeat_ms) {
        state->dir_up = (current & BTN_MASK_UP) ? 1 : 0;
        state->dir_down = (current & BTN_MASK_DOWN) ? 1 : 0;
        state->dir_left = (current & BTN_MASK_LEFT) ? 1 : 0;
        state->dir_right = (current & BTN_MASK_RIGHT) ? 1 : 0;
        state->next_repeat_ms = now_ms + 95;
    }
}

int controls_action_pressed(control_context_e ctx, control_action_e act, const pad_input_t *pad)
{
    int count = 0;
    int i;
    const control_binding_t *tbl = controls_get_table(&count);
    for (i = 0; i < count; i++) {
        if (tbl[i].context == ctx && tbl[i].action == act) {
            u32 mask = button_id_to_mask(tbl[i].button);
            if (pad->pressed_mask & mask) {
                return 1;
            }
        }
    }
    return 0;
}
