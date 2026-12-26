/* jpeg decode worker thread with 60ms late-frame drop sync against audio master clock */
#include "player.h"
#include "../core/config.h"
#include "audio_out.h"
#include "stream_reader.h"
#include "video_decode.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mutex.h>
#include <sys/systime.h>
#include <sys/thread.h>

#define MAX_DECODE_W 1280
#define MAX_DECODE_H 720

static int g_player_inited = 0;
static volatile int g_decode_running = 0;
static int g_decode_alive = 0;
static sys_ppu_thread_t g_decode_tid = 0;
static sys_mutex_t g_frame_mtx = 0;

static u32 *g_frame_buffers[2] = { NULL, NULL };
static int g_front_idx = 0;
static int g_front_w = 0;
static int g_front_h = 0;
static int g_has_frame = 0;
static int g_auto_retries = 0;
static u64 g_stream_started_ms = 0;

static void decode_thread_entry(void *arg)
{
    unsigned char *jpg_buf = (unsigned char *)malloc(SPKF_MAX_JPEG_BYTES);
    (void)arg;
    if (!jpg_buf) {
        return;
    }

    while (g_decode_running) {
        size_t jpg_len = 0;
        u32 pts_ms = 0;
        u32 aud_ms;
        int back_idx;
        int dec_w = 0;
        int dec_h = 0;

        if (audio_out_is_paused()) {
            sysUsleep(20000);
            continue;
        }
        if (!stream_reader_pop_jpeg(jpg_buf, SPKF_MAX_JPEG_BYTES, &jpg_len, &pts_ms, 40)) {
            continue;
        }

        /* drop late video frames (> 40 ms behind audio master clock) to keep tight sync */
        aud_ms = audio_out_get_clock_ms();
        if (g_has_frame && (pts_ms + 40u < aud_ms)) {
            continue;
        }

        back_idx = 1 - g_front_idx;
        if (!video_decode_jpeg_into(jpg_buf, jpg_len, g_frame_buffers[back_idx], MAX_DECODE_W, MAX_DECODE_H, &dec_w, &dec_h)) {
            continue;
        }

        while (g_decode_running && !audio_out_is_paused()) {
            aud_ms = audio_out_get_clock_ms();
            if (pts_ms <= aud_ms + 8u || pts_ms > aud_ms + 300u) {
                break;
            }
            sysUsleep(2000);
        }

        sysMutexLock(g_frame_mtx, 0);
        g_front_idx = back_idx;
        g_front_w = dec_w;
        g_front_h = dec_h;
        g_has_frame = 1;
        sysMutexUnlock(g_frame_mtx);
    }

    free(jpg_buf);
}

int player_init(void)
{
    sys_mutex_attr_t mattr;
    size_t fb_bytes = (size_t)MAX_DECODE_W * (size_t)MAX_DECODE_H * sizeof(u32);

    if (g_player_inited) {
        return 1;
    }
    audio_out_init();
    sysMutexAttrInitialize(mattr);
    sysMutexCreate(&g_frame_mtx, &mattr);

    g_frame_buffers[0] = (u32 *)malloc(fb_bytes);
    g_frame_buffers[1] = (u32 *)malloc(fb_bytes);
    if (!g_frame_buffers[0] || !g_frame_buffers[1]) {
        free(g_frame_buffers[0]);
        free(g_frame_buffers[1]);
        g_frame_buffers[0] = NULL;
        g_frame_buffers[1] = NULL;
        return 0;
    }

    g_player_inited = 1;
    return 1;
}

static void stop_decode_worker(void)
{
    if (g_decode_alive) {
        u64 ret = 0;
        g_decode_running = 0;
        sysThreadJoin(g_decode_tid, &ret);
        g_decode_alive = 0;
    }
}

void player_stop_stream(app_state_t *st)
{
    (void)st;
    stop_decode_worker();
    stream_reader_stop();
    audio_out_reset_stream();

    if (g_player_inited) {
        sysMutexLock(g_frame_mtx, 0);
        g_has_frame = 0;
        g_front_w = 0;
        g_front_h = 0;
        sysMutexUnlock(g_frame_mtx);
    }
}

void player_shutdown(void)
{
    if (!g_player_inited) {
        return;
    }
    player_stop_stream(NULL);
    audio_out_shutdown();
    free(g_frame_buffers[0]);
    free(g_frame_buffers[1]);
    g_frame_buffers[0] = NULL;
    g_frame_buffers[1] = NULL;
    sysMutexDestroy(g_frame_mtx);
    g_player_inited = 0;
}

int player_tune_channel(app_state_t *st, int channel_idx)
{
    char path[192];
    const channel_info_t *ch;

    if (!g_player_inited && !player_init()) {
        return 0;
    }
    if (channel_idx < 0 || channel_idx >= st->channel_count) {
        return 0;
    }

    player_stop_stream(st);
    ch = &st->channels[channel_idx];
    st->playing_channel_idx = channel_idx;
    st->player_details_open = 0;
    st->player_no_signal = 0;

    snprintf(
        path,
        sizeof(path),
        "/api/channels/%s/stream?start=live&w=%d&h=%d&fps=%d&q=%d",
        ch->id,
        st->cfg.video_w,
        st->cfg.video_h,
        st->cfg.video_fps,
        st->cfg.video_q
    );

    app_log_line("tuning channel #%d (%s) via %s:%d%s", ch->number, ch->id, st->cfg.active_server_host, st->cfg.server_port, path);
    if (!stream_reader_start(st->cfg.active_server_host, st->cfg.server_port, path)) {
        snprintf(
            st->error_message,
            sizeof(st->error_message),
            "Failed to open stream for CH %02d (%s) at %s:%d.",
            ch->number,
            ch->name,
            st->cfg.active_server_host,
            st->cfg.server_port
        );
        st->prev_screen = screen_player;
        st->screen = screen_error;
        return 0;
    }

    g_decode_running = 1;
    if (sysThreadCreate(&g_decode_tid, decode_thread_entry, NULL, 500, 131072, THREAD_JOINABLE, "spkr_dec") != 0) {
        g_decode_running = 0;
        stream_reader_stop();
        return 0;
    }
    g_decode_alive = 1;

    st->screen = screen_player;
    st->hud_visible_until_ms = app_now_ms() + 4200ULL;
    g_stream_started_ms = app_now_ms();
    return 1;
}

int player_return_to_live(app_state_t *st)
{
    g_auto_retries = 0;
    if (st->playing_channel_idx < 0 || st->playing_channel_idx >= st->channel_count) {
        return 0;
    }
    return player_tune_channel(st, st->playing_channel_idx);
}

void player_zap_relative(app_state_t *st, int delta)
{
    int next_idx;
    if (st->channel_count <= 0) {
        return;
    }
    next_idx = st->playing_channel_idx + delta;
    while (next_idx < 0) next_idx += st->channel_count;
    next_idx = next_idx % st->channel_count;
    player_tune_channel(st, next_idx);
}

void player_toggle_mute(void)
{
    audio_out_set_muted(!audio_out_is_muted());
}

void player_toggle_pause(void)
{
    audio_out_set_paused(!audio_out_is_paused());
}

const char *player_quality_label(const app_state_t *st)
{
    if (!st) return "BALANCED";
    if (st->cfg.video_w <= 512) return "FAST";
    if (st->cfg.video_w >= 768) return "HIGH";
    return "BALANCED";
}

int player_cycle_quality(app_state_t *st)
{
    if (!st) return 0;
    if (st->cfg.video_w <= 512) {
        /* fast (60fps) -> balanced (45fps) */
        st->cfg.video_w = 640;
        st->cfg.video_h = 360;
        st->cfg.video_fps = 45;
        st->cfg.video_q = 7;
    } else if (st->cfg.video_w >= 768) {
        /* high (30fps) -> fast (60fps) */
        st->cfg.video_w = 480;
        st->cfg.video_h = 270;
        st->cfg.video_fps = 60;
        st->cfg.video_q = 9;
    } else {
        /* balanced (45fps) -> high (30fps) */
        st->cfg.video_w = 854;
        st->cfg.video_h = 480;
        st->cfg.video_fps = 30;
        st->cfg.video_q = 5;
    }
    config_save(&st->cfg);
    app_log_line("quality preset changed to %s (%dx%d @ %dfps q=%d)",
        player_quality_label(st), st->cfg.video_w, st->cfg.video_h, st->cfg.video_fps, st->cfg.video_q);
    if (st->playing_channel_idx >= 0 && st->playing_channel_idx < st->channel_count) {
        return player_tune_channel(st, st->playing_channel_idx);
    }
    return 1;
}

const u32 *player_lock_current_frame(int *out_w, int *out_h)
{
    if (!g_player_inited) return NULL;
    sysMutexLock(g_frame_mtx, 0);
    if (!g_has_frame || g_front_w <= 0 || g_front_h <= 0) {
        sysMutexUnlock(g_frame_mtx);
        return NULL;
    }
    if (out_w) *out_w = g_front_w;
    if (out_h) *out_h = g_front_h;
    return g_frame_buffers[g_front_idx];
}

void player_unlock_current_frame(void)
{
    if (g_player_inited) {
        sysMutexUnlock(g_frame_mtx);
    }
}

int player_poll_health_and_meta(app_state_t *st, spkf_live_meta_t *out_meta)
{
    char err_txt[160];
    spkf_live_meta_t meta;

    stream_reader_get_meta(&meta);
    if (out_meta) {
        *out_meta = meta;
    }
    if (meta.valid && st->playing_channel_idx >= 0 && st->playing_channel_idx < st->channel_count) {
        channel_info_t *ch = &st->channels[st->playing_channel_idx];
        if (meta.title[0]) {
            strncpy(ch->now_title, meta.title, sizeof(ch->now_title) - 1);
        }
        if (meta.next_title[0]) {
            strncpy(ch->next_title, meta.next_title, sizeof(ch->next_title) - 1);
        }
        if (meta.kind[0]) {
            strncpy(ch->now_kind, meta.kind, sizeof(ch->now_kind) - 1);
        }
        if (meta.duration_sec > 0) {
            int add_sec = (int)((app_now_ms() - meta.received_at_ms) / 1000ULL);
            int cur_elap = meta.elapsed_sec + add_sec;
            if (cur_elap > meta.duration_sec) cur_elap = meta.duration_sec;
            ch->now_duration = meta.duration_sec;
            ch->now_elapsed = cur_elap;
            ch->now_progress = (float)cur_elap / (float)meta.duration_sec;
        }
    }

    if (stream_reader_has_error(err_txt, sizeof(err_txt))) {
        int is_upstream = stream_reader_is_upstream_error();
        u64 up_ms = app_now_ms() - g_stream_started_ms;
        if (up_ms > 15000ULL) {
            g_auto_retries = 0;
        }
        if (g_auto_retries < 2 && st->playing_channel_idx >= 0 && st->playing_channel_idx < st->channel_count) {
            g_auto_retries++;
            app_log_line("stream dropped (%s), auto-reconnect %d/2", err_txt, g_auto_retries);
            if (player_tune_channel(st, st->playing_channel_idx)) {
                return 1;
            }
        }
        player_stop_stream(st);
        g_auto_retries = 0;
        if (is_upstream) {
            /* show retro white noise + bouncing no signal only for upstream site failures */
            app_log_line("upstream failure for channel; showing no signal screen: %s", err_txt);
            st->player_no_signal = 1;
            st->screen = screen_player;
            st->hud_visible_until_ms = app_now_ms() + 4000ULL;
            return 1;
        }
        strncpy(st->error_message, err_txt[0] ? err_txt : "Channel stream error.", sizeof(st->error_message) - 1);
        st->error_message[sizeof(st->error_message) - 1] = '\0';
        st->prev_screen = screen_player;
        st->screen = screen_error;
        return 0;
    }
    return 1;
}
