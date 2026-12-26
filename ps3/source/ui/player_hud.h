/* live player video canvas, auto-hide osd, details panel, and error/retry screen */
#ifndef SPELUNKR_PLAYER_HUD_H
#define SPELUNKR_PLAYER_HUD_H

#include "../core/controls_map.h"
#include "../core/state.h"

void player_hud_render_splash(const char *status_line);
void player_hud_show_loading(const char *status_line, float progress);

void player_hud_render_player(const app_state_t *st);
void player_hud_handle_player_input(app_state_t *st, const pad_input_t *pad);

void player_hud_render_error(const app_state_t *st);
void player_hud_handle_error_input(app_state_t *st, const pad_input_t *pad);

#endif
