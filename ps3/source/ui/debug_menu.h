/* hidden debug menu toggled by secret combo l1 + r1 + start (not shown in controls ui) */
#ifndef SPELUNKR_DEBUG_MENU_H
#define SPELUNKR_DEBUG_MENU_H

#include "../core/controls_map.h"
#include "../core/state.h"

void debug_menu_render(const app_state_t *st);
int debug_menu_handle_input(app_state_t *st, const pad_input_t *pad);

#endif
