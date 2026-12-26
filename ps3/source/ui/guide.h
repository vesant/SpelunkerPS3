/* retro-cable channel guide screen, thumbnail loader, and d-pad keyboard modal */
#ifndef SPELUNKR_GUIDE_H
#define SPELUNKR_GUIDE_H

#include "../core/controls_map.h"
#include "../core/state.h"

void guide_render(const app_state_t *st);
void guide_handle_input(app_state_t *st, const pad_input_t *pad);
void guide_step_background(app_state_t *st, const pad_input_t *pad);

void guide_render_modal(const app_state_t *st);
int guide_handle_modal_input(app_state_t *st, const pad_input_t *pad);

#endif
