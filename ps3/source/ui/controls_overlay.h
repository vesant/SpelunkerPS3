/* full-screen dualshock 3 controls and server diagnostics overlay toggled with select */
#ifndef SPELUNKR_CONTROLS_OVERLAY_H
#define SPELUNKR_CONTROLS_OVERLAY_H

#include "../core/controls_map.h"
#include "../core/state.h"

void controls_overlay_render(const app_state_t *st);
int controls_overlay_handle_input(app_state_t *st, const pad_input_t *pad);

#endif
