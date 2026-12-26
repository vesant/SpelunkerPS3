/* live channel player orchestrating a/v sync, pause, mute, return-to-live, and zapping */
#ifndef SPELUNKR_PLAYER_H
#define SPELUNKR_PLAYER_H

#include "../core/state.h"
#include "stream_reader.h"

int player_init(void);
void player_shutdown(void);

int player_tune_channel(app_state_t *st, int channel_idx);
void player_stop_stream(app_state_t *st);

int player_return_to_live(app_state_t *st);
void player_zap_relative(app_state_t *st, int delta);
void player_toggle_mute(void);
void player_toggle_pause(void);
const char *player_quality_label(const app_state_t *st);
int player_cycle_quality(app_state_t *st);

const u32 *player_lock_current_frame(int *out_w, int *out_h);
void player_unlock_current_frame(void);

int player_poll_health_and_meta(app_state_t *st, spkf_live_meta_t *out_meta);

#endif
