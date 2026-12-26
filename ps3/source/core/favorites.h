/* persistent channel favorites storage in internal hdd game usrdir favorites.txt */
#ifndef SPELUNKR_FAVORITES_H
#define SPELUNKR_FAVORITES_H

#include "state.h"

void favorites_apply_to_channels(app_state_t *st);
void favorites_toggle_channel(app_state_t *st, int channel_idx);

#endif
