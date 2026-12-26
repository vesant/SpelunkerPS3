/* background network thread parsing spkf packets into thread-safe video and metadata buffers */
#ifndef SPELUNKR_STREAM_READER_H
#define SPELUNKR_STREAM_READER_H

#include "../core/state.h"
#include <ppu-types.h>
#include <stddef.h>

#define SPKF_RING_SLOTS     10
#define SPKF_MAX_JPEG_BYTES 262144u

typedef struct {
    char title[96];
    char next_title[96];
    char kind[20];
    char audio_label[96];
    int elapsed_sec;
    int duration_sec;
    int has_audio_overlay;
    u64 received_at_ms;
    int valid;
} spkf_live_meta_t;

int stream_reader_start(const char *host, int port, const char *path);
void stream_reader_stop(void);

int stream_reader_pop_jpeg(unsigned char *dst_buf, size_t dst_cap, size_t *out_len, u32 *out_pts_ms, u32 timeout_ms);
void stream_reader_get_meta(spkf_live_meta_t *out_meta);
int stream_reader_has_error(char *out_msg, size_t out_msg_sz);
int stream_reader_is_upstream_error(void);
int stream_reader_is_active(void);

#endif
