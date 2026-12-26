/* psl1ght libaudio ring buffer feeder converting s16be 48 khz stereo to float32 */
#include "audio_out.h"
#include "../core/state.h"
#include <audio/audio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/event_queue.h>
#include <sys/mutex.h>
#include <sys/systime.h>
#include <sys/thread.h>
#include <sysmodule/sysmodule.h>

#define AUDIO_RING_FRAMES 96000
#define AUDIO_RING_SAMPLES (AUDIO_RING_FRAMES * 2)

static int g_audio_ready = 0;
static volatile int g_audio_thread_run = 0;
static u32 g_port_num = 0;
static audioPortConfig g_port_cfg;
static sys_event_queue_t g_notify_q = 0;
static sys_ipc_key_t g_notify_key = 0;
static sys_ppu_thread_t g_audio_tid = 0;
static sys_mutex_t g_audio_mtx = 0;

static s16 g_ring_samples[AUDIO_RING_SAMPLES];
static int g_ring_r = 0;
static int g_ring_w = 0;
static int g_ring_count = 0;

static int g_muted = 0;
static int g_paused = 0;
static int g_clock_seeded = 0;
static double g_master_clock_ms = 0.0;
static u64 g_fallback_start_ms = 0;

static void audio_thread_entry(void *arg)
{
    u32 write_block = 0;
    float *port_base = (float *)(uintptr_t)g_port_cfg.audioDataStart;
    (void)arg;

    while (g_audio_thread_run) {
        sys_event_t ev;
        s32 rc = sysEventQueueReceive(g_notify_q, &ev, 50000);
        if (!g_audio_thread_run) {
            break;
        }
        if (rc != 0) {
            continue;
        }

        /* advance sequentially on each notify event instead of dereferencing readindex */
        write_block = (write_block + 1u) % AUDIO_BLOCK_8;

        {
            float *dst = port_base + (write_block * 2u * AUDIO_BLOCK_SAMPLES);
            int i;
            sysMutexLock(g_audio_mtx, 0);
            if (g_paused || g_ring_count < (AUDIO_BLOCK_SAMPLES * 2)) {
                memset(dst, 0, AUDIO_BLOCK_SAMPLES * 2u * sizeof(float));
                /* do not run the clock ahead during silence underflows */
            } else {
                float gain = g_muted ? 0.0f : (1.0f / 32768.0f);
                for (i = 0; i < AUDIO_BLOCK_SAMPLES * 2; i++) {
                    s16 s = g_ring_samples[g_ring_r];
                    g_ring_r = (g_ring_r + 1) % AUDIO_RING_SAMPLES;
                    dst[i] = (float)s * gain;
                }
                g_ring_count -= (AUDIO_BLOCK_SAMPLES * 2);
                g_master_clock_ms += (256.0 * 1000.0) / 48000.0;
            }
            sysMutexUnlock(g_audio_mtx);
        }
    }
}

int audio_out_init(void)
{
    audioPortParam params;
    sys_mutex_attr_t mattr;

    if (g_audio_ready) {
        return 1;
    }

    sysModuleLoad(SYSMODULE_AUDIO);
    if (audioInit() != 0) {
        return 0;
    }

    memset(&params, 0, sizeof(params));
    params.numChannels = AUDIO_PORT_2CH;
    params.numBlocks = AUDIO_BLOCK_8;
    params.attrib = 0;
    params.level = 1.0f;

    if (audioPortOpen(&params, &g_port_num) != 0) {
        audioQuit();
        return 0;
    }
    if (audioGetPortConfig(g_port_num, &g_port_cfg) != 0) {
        audioPortClose(g_port_num);
        audioQuit();
        return 0;
    }
    app_log_line(
        "audio port config: status=%u read_idx=%u port_size=%u start=0x%x",
        g_port_cfg.status,
        g_port_cfg.readIndex,
        g_port_cfg.portSize,
        g_port_cfg.audioDataStart
    );
    if (audioCreateNotifyEventQueue(&g_notify_q, &g_notify_key) != 0) {
        audioPortClose(g_port_num);
        audioQuit();
        return 0;
    }
    if (audioSetNotifyEventQueue(g_notify_key) != 0) {
        sysEventQueueDestroy(g_notify_q, 0);
        audioPortClose(g_port_num);
        audioQuit();
        return 0;
    }
    sysEventQueueDrain(g_notify_q);

    sysMutexAttrInitialize(mattr);
    sysMutexCreate(&g_audio_mtx, &mattr);

    g_ring_r = 0;
    g_ring_w = 0;
    g_ring_count = 0;
    g_muted = 0;
    g_paused = 0;
    g_clock_seeded = 0;
    g_master_clock_ms = 0.0;
    g_fallback_start_ms = app_now_ms();

    if (audioPortStart(g_port_num) != 0) {
        sysMutexDestroy(g_audio_mtx);
        audioRemoveNotifyEventQueue(g_notify_key);
        sysEventQueueDestroy(g_notify_q, 0);
        audioPortClose(g_port_num);
        audioQuit();
        return 0;
    }

    g_audio_thread_run = 1;
    if (sysThreadCreate(&g_audio_tid, audio_thread_entry, NULL, 350, 65536, THREAD_JOINABLE, "spkr_audio") != 0) {
        g_audio_thread_run = 0;
        audioPortStop(g_port_num);
        sysMutexDestroy(g_audio_mtx);
        audioRemoveNotifyEventQueue(g_notify_key);
        sysEventQueueDestroy(g_notify_q, 0);
        audioPortClose(g_port_num);
        audioQuit();
        return 0;
    }

    g_audio_ready = 1;
    return 1;
}

void audio_out_shutdown(void)
{
    u64 ret = 0;
    if (!g_audio_ready) {
        return;
    }
    g_audio_thread_run = 0;
    sysThreadJoin(g_audio_tid, &ret);
    audioPortStop(g_port_num);
    audioRemoveNotifyEventQueue(g_notify_key);
    sysEventQueueDestroy(g_notify_q, 0);
    audioPortClose(g_port_num);
    sysMutexDestroy(g_audio_mtx);
    audioQuit();
    g_audio_ready = 0;
}

void audio_out_reset_stream(void)
{
    if (!g_audio_ready) return;
    sysMutexLock(g_audio_mtx, 0);
    g_ring_r = 0;
    g_ring_w = 0;
    g_ring_count = 0;
    g_paused = 0;
    g_clock_seeded = 0;
    g_master_clock_ms = 0.0;
    g_fallback_start_ms = app_now_ms();
    sysMutexUnlock(g_audio_mtx);
}

void audio_out_push_s16be(u32 pts_ms, const unsigned char *pcm_be, size_t byte_len)
{
    size_t num_samples;
    size_t i;
    if (!g_audio_ready || !pcm_be || byte_len < 4) {
        return;
    }
    num_samples = byte_len / 2u;

    sysMutexLock(g_audio_mtx, 0);
    if (g_paused) {
        sysMutexUnlock(g_audio_mtx);
        return;
    }
    if (!g_clock_seeded) {
        g_master_clock_ms = (double)pts_ms;
        g_clock_seeded = 1;
    } else {
        double buffered_ms = ((double)(g_ring_count / 2) * 1000.0) / 48000.0;
        double expected_play_head = (double)pts_ms - buffered_ms;
        if (expected_play_head > g_master_clock_ms + 90.0 || expected_play_head < g_master_clock_ms - 90.0) {
            g_master_clock_ms = expected_play_head > 0.0 ? expected_play_head : 0.0;
        }
    }

    for (i = 0; i < num_samples; i++) {
        u16 hi = (u16)pcm_be[i * 2];
        u16 lo = (u16)pcm_be[i * 2 + 1];
        s16 val = (s16)((hi << 8) | lo);
        if (g_ring_count >= AUDIO_RING_SAMPLES) {
            g_ring_r = (g_ring_r + 1) % AUDIO_RING_SAMPLES;
            g_ring_count--;
        }
        g_ring_samples[g_ring_w] = val;
        g_ring_w = (g_ring_w + 1) % AUDIO_RING_SAMPLES;
        g_ring_count++;
    }
    /* cap live audio latency to ~220 ms so audio never stays delayed after a wi-fi hiccup */
    {
        const int max_live_samples = (48000 * 2 * 220) / 1000;
        const int target_samples = (48000 * 2 * 100) / 1000;
        if (g_ring_count > max_live_samples) {
            int drop = g_ring_count - target_samples;
            if (drop & 1) drop--;
            if (drop > 0) {
                g_ring_r = (g_ring_r + drop) % AUDIO_RING_SAMPLES;
                g_ring_count -= drop;
                g_master_clock_ms = (double)pts_ms - 100.0;
                if (g_master_clock_ms < 0.0) g_master_clock_ms = 0.0;
            }
        }
    }
    sysMutexUnlock(g_audio_mtx);
}

void audio_out_set_muted(int muted)
{
    if (!g_audio_ready) return;
    sysMutexLock(g_audio_mtx, 0);
    g_muted = muted ? 1 : 0;
    sysMutexUnlock(g_audio_mtx);
}

int audio_out_is_muted(void)
{
    return g_muted;
}

void audio_out_set_paused(int paused)
{
    if (!g_audio_ready) return;
    sysMutexLock(g_audio_mtx, 0);
    g_paused = paused ? 1 : 0;
    sysMutexUnlock(g_audio_mtx);
}

int audio_out_is_paused(void)
{
    return g_paused;
}

u32 audio_out_get_clock_ms(void)
{
    u32 clk;
    if (!g_audio_ready) {
        return (u32)(app_now_ms() - g_fallback_start_ms);
    }
    sysMutexLock(g_audio_mtx, 0);
    if (g_clock_seeded) {
        clk = g_master_clock_ms > 0.0 ? (u32)g_master_clock_ms : 0u;
    } else {
        clk = (u32)(app_now_ms() - g_fallback_start_ms);
    }
    sysMutexUnlock(g_audio_mtx);
    return clk;
}
