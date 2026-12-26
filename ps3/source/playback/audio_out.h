/* 48 khz stereo float32 psl1ght audio port output and a/v master clock */
#ifndef SPELUNKR_AUDIO_OUT_H
#define SPELUNKR_AUDIO_OUT_H

#include <ppu-types.h>
#include <stddef.h>

int audio_out_init(void);
void audio_out_shutdown(void);

void audio_out_reset_stream(void);
void audio_out_push_s16be(u32 pts_ms, const unsigned char *pcm_be, size_t byte_len);

void audio_out_set_muted(int muted);
int audio_out_is_muted(void);

void audio_out_set_paused(int paused);
int audio_out_is_paused(void);

u32 audio_out_get_clock_ms(void);

#endif
