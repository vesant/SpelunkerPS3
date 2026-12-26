/* spkf tcp stream reader thread with mutex/condvar ring buffer and instant socket abort */
#include "stream_reader.h"
#include "../core/json_min.h"
#include "../core/net_client.h"
#include "audio_out.h"
#include <net/net.h>
#include <net/poll.h>
#include <net/socket.h>
#include <ppu-lv2.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mutex.h>
#include <sys/cond.h>
#include <sys/systime.h>
#include <sys/thread.h>

typedef struct {
    unsigned char data[SPKF_MAX_JPEG_BYTES];
    size_t len;
    u32 pts_ms;
} jpeg_slot_t;

static int g_stream_sock = -1;
static volatile int g_reader_running = 0;
static int g_thread_alive = 0;
static sys_ppu_thread_t g_reader_tid = 0;
static sys_mutex_t g_ring_mtx = 0;
static sys_cond_t g_ring_cond = 0;
static int g_sync_created = 0;

static jpeg_slot_t *g_slots = NULL;
static int g_slot_r = 0;
static int g_slot_w = 0;
static int g_slot_count = 0;

static unsigned char g_preread[4096];
static size_t g_preread_len = 0;
static size_t g_preread_pos = 0;
static int g_is_chunked = 0;
static size_t g_chunk_rem = 0;

static spkf_live_meta_t g_live_meta;
static int g_stream_failed = 0;
static int g_stream_upstream_err = 0;
static char g_stream_err[160];

static void ensure_reader_resources(void)
{
    if (!g_sync_created) {
        sys_mutex_attr_t mattr;
        sys_cond_attr_t cattr;
        sysMutexAttrInitialize(mattr);
        sysMutexCreate(&g_ring_mtx, &mattr);
        sysCondAttrInitialize(cattr);
        sysCondCreate(&g_ring_cond, g_ring_mtx, &cattr);
        g_sync_created = 1;
    }
    if (!g_slots) {
        g_slots = (jpeg_slot_t *)malloc(sizeof(jpeg_slot_t) * SPKF_RING_SLOTS);
    }
}

static int read_raw_exact(unsigned char *dst, size_t count)
{
    size_t off = 0;
    while (off < count && g_reader_running) {
        if (g_preread_pos < g_preread_len) {
            size_t avail = g_preread_len - g_preread_pos;
            size_t take = (count - off) < avail ? (count - off) : avail;
            memcpy(dst + off, g_preread + g_preread_pos, take);
            g_preread_pos += take;
            off += take;
            continue;
        }
        if (g_stream_sock < 0) {
            return 0;
        }
        {
            size_t want = count - off;
            ssize_t n;
            u64 idle_t0 = app_now_ms();
            if (want > 16384u) want = 16384u;
            for (;;) {
                if (!g_reader_running) return 0;
                n = netRecv(g_stream_sock, dst + off, want, 0);
                if (n > 0) {
                    off += (size_t)n;
                    break;
                }
                if (n < 0) {
                    int err = net_errno;
                    if (err == NET_EINTR || err == NET_EAGAIN || err == NET_EWOULDBLOCK) {
                        if ((app_now_ms() - idle_t0) > 20000ULL) {
                            app_log_line("spkf stream idle timeout after 20s (off=%u/%u)", (unsigned)off, (unsigned)count);
                            return 0;
                        }
                        sysUsleep(2000);
                        continue;
                    }
                    app_log_line("spkf stream recv err=%d (off=%u/%u)", err, (unsigned)off, (unsigned)count);
                    return 0;
                }
                app_log_line("spkf stream eof (off=%u/%u)", (unsigned)off, (unsigned)count);
                return 0;
            }
        }
    }
    return (off == count) ? 1 : 0;
}

static int read_chunk_size_line(size_t *out_size)
{
    char line[32];
    size_t pos = 0;
    while (pos < sizeof(line) - 1 && g_reader_running) {
        unsigned char ch = 0;
        if (!read_raw_exact(&ch, 1)) {
            return 0;
        }
        if (ch == '\r') {
            continue;
        }
        if (ch == '\n') {
            if (pos == 0) {
                /* skip trailing crlf from previous chunk */
                continue;
            }
            line[pos] = '\0';
            *out_size = (size_t)strtoul(line, NULL, 16);
            return 1;
        }
        line[pos++] = (char)ch;
    }
    return 0;
}

static int read_stream_exact(unsigned char *dst, size_t count)
{
    size_t off = 0;
    if (!g_is_chunked) {
        return read_raw_exact(dst, count);
    }
    while (off < count && g_reader_running) {
        if (g_chunk_rem == 0) {
            size_t next_sz = 0;
            if (!read_chunk_size_line(&next_sz) || next_sz == 0) {
                return 0;
            }
            g_chunk_rem = next_sz;
        }
        {
            size_t want = count - off;
            size_t take = want < g_chunk_rem ? want : g_chunk_rem;
            if (!read_raw_exact(dst + off, take)) {
                return 0;
            }
            off += take;
            g_chunk_rem -= take;
        }
    }
    return (off == count) ? 1 : 0;
}

static int skip_stream_bytes(size_t count)
{
    unsigned char scratch[2048];
    size_t left = count;
    while (left > 0 && g_reader_running) {
        size_t chunk = left < sizeof(scratch) ? left : sizeof(scratch);
        if (!read_stream_exact(scratch, chunk)) {
            return 0;
        }
        left -= chunk;
    }
    return left == 0 ? 1 : 0;
}

static void parse_meta_json(const char *txt, size_t len)
{
    json_val_t *root = json_parse_text(txt, len);
    if (!root) return;

    sysMutexLock(g_ring_mtx, 0);
    sanitize_to_ascii(json_as_str(json_obj_get(root, "title"), ""), g_live_meta.title, sizeof(g_live_meta.title));
    sanitize_to_ascii(json_as_str(json_obj_get(root, "next_title"), ""), g_live_meta.next_title, sizeof(g_live_meta.next_title));
    sanitize_to_ascii(json_as_str(json_obj_get(root, "kind"), "program"), g_live_meta.kind, sizeof(g_live_meta.kind));
    sanitize_to_ascii(json_as_str(json_obj_get(root, "audio_label"), ""), g_live_meta.audio_label, sizeof(g_live_meta.audio_label));
    g_live_meta.elapsed_sec = (int)json_as_i64(json_obj_get(root, "elapsed_sec"), 0);
    g_live_meta.duration_sec = (int)json_as_i64(json_obj_get(root, "duration_sec"), 1);
    g_live_meta.has_audio_overlay = json_as_bool(json_obj_get(root, "has_audio_overlay"), 0);
    g_live_meta.received_at_ms = app_now_ms();
    g_live_meta.valid = 1;
    sysMutexUnlock(g_ring_mtx);

    json_free_val(root);
}

static void mark_stream_failed(const char *msg)
{
    if (!g_reader_running) {
        return;
    }
    sysMutexLock(g_ring_mtx, 0);
    if (!g_stream_failed) {
        g_stream_failed = 1;
        strncpy(g_stream_err, msg, sizeof(g_stream_err) - 1);
        g_stream_err[sizeof(g_stream_err) - 1] = '\0';
        app_log_line("spkf stream error: %s", g_stream_err);
    }
    sysCondBroadcast(g_ring_cond);
    sysMutexUnlock(g_ring_mtx);
}

static void reader_thread_entry(void *arg)
{
    unsigned char hdr[16];
    unsigned char *audio_tmp = (unsigned char *)malloc(32768);
    (void)arg;

    while (g_reader_running) {
        u8 pkt_type;
        u32 pts_ms;
        u32 payload_len;

        if (!read_stream_exact(hdr, 16)) {
            mark_stream_failed("Stream connection dropped by server or Wi-Fi.");
            break;
        }

        if (hdr[0] != 'S' || hdr[1] != 'P' || hdr[2] != 'K' || hdr[3] != 'F') {
            mark_stream_failed("Invalid SPKF packet header received from network.");
            break;
        }

        pkt_type = hdr[4];
        pts_ms = ((u32)hdr[8] << 24) | ((u32)hdr[9] << 16) | ((u32)hdr[10] << 8) | (u32)hdr[11];
        payload_len = ((u32)hdr[12] << 24) | ((u32)hdr[13] << 16) | ((u32)hdr[14] << 8) | (u32)hdr[15];

        if (payload_len > 2097152u) {
            mark_stream_failed("SPKF packet exceeded maximum allowed size.");
            break;
        }

        if (pkt_type == 0x01) {
            if (payload_len == 0 || payload_len > SPKF_MAX_JPEG_BYTES || !g_slots) {
                if (!skip_stream_bytes(payload_len)) {
                    mark_stream_failed("Stream ended while skipping video frame.");
                    break;
                }
                continue;
            }
            {
                unsigned char *temp_jpg = (unsigned char *)malloc(payload_len);
                if (!temp_jpg) {
                    if (!skip_stream_bytes(payload_len)) {
                        mark_stream_failed("Stream ended while dropping oversized frame.");
                        break;
                    }
                    continue;
                }
                if (!read_stream_exact(temp_jpg, payload_len)) {
                    free(temp_jpg);
                    mark_stream_failed("Stream connection dropped during video frame.");
                    break;
                }
                if (!audio_out_is_paused()) {
                    sysMutexLock(g_ring_mtx, 0);
                    if (g_slot_count >= SPKF_RING_SLOTS) {
                        g_slot_r = (g_slot_r + 1) % SPKF_RING_SLOTS;
                        g_slot_count--;
                    }
                    memcpy(g_slots[g_slot_w].data, temp_jpg, payload_len);
                    g_slots[g_slot_w].len = payload_len;
                    g_slots[g_slot_w].pts_ms = pts_ms;
                    g_slot_w = (g_slot_w + 1) % SPKF_RING_SLOTS;
                    g_slot_count++;
                    sysCondSignal(g_ring_cond);
                    sysMutexUnlock(g_ring_mtx);
                }
                free(temp_jpg);
            }
        } else if (pkt_type == 0x02) {
            if (payload_len > 0 && payload_len <= 32768u && audio_tmp) {
                if (!read_stream_exact(audio_tmp, payload_len)) {
                    mark_stream_failed("Stream connection dropped during audio packet.");
                    break;
                }
                audio_out_push_s16be(pts_ms, audio_tmp, payload_len);
            } else {
                if (!skip_stream_bytes(payload_len)) {
                    mark_stream_failed("Stream ended while skipping audio packet.");
                    break;
                }
            }
        } else if (pkt_type == 0x03) {
            if (payload_len > 0 && payload_len < 8192u) {
                char *mtxt = (char *)malloc(payload_len + 1);
                if (!mtxt) {
                    if (!skip_stream_bytes(payload_len)) {
                        mark_stream_failed("Stream ended while skipping metadata.");
                        break;
                    }
                    continue;
                }
                if (!read_stream_exact((unsigned char *)mtxt, payload_len)) {
                    free(mtxt);
                    mark_stream_failed("Stream connection dropped during metadata.");
                    break;
                }
                mtxt[payload_len] = '\0';
                parse_meta_json(mtxt, payload_len);
                free(mtxt);
            } else {
                if (!skip_stream_bytes(payload_len)) {
                    mark_stream_failed("Stream ended while skipping metadata.");
                    break;
                }
            }
        } else if (pkt_type == 0xFF) {
            char err_raw[160];
            size_t copy_len = payload_len < (sizeof(err_raw) - 1) ? payload_len : (sizeof(err_raw) - 1);
            memset(err_raw, 0, sizeof(err_raw));
            if (copy_len > 0) {
                if (!read_stream_exact((unsigned char *)err_raw, copy_len)) {
                    mark_stream_failed("Stream error received from server.");
                    break;
                }
            }
            if (payload_len > copy_len) {
                skip_stream_bytes(payload_len - copy_len);
            }
            {
                char clean_err[160];
                sanitize_to_ascii(err_raw[0] ? err_raw : "Channel temporarily unavailable on Archive.org.", clean_err, sizeof(clean_err));
                /* only flag upstream error when server explicitly reports remote site/media failure */
                if (strncasecmp(clean_err, "upstream ", 9) == 0 ||
                    strstr(clean_err, "Archive.org") != NULL ||
                    strstr(clean_err, "archive.org") != NULL) {
                    sysMutexLock(g_ring_mtx, 0);
                    g_stream_upstream_err = 1;
                    sysMutexUnlock(g_ring_mtx);
                }
                mark_stream_failed(clean_err);
            }
            break;
        } else {
            if (!skip_stream_bytes(payload_len)) {
                mark_stream_failed("Stream ended while skipping unknown packet.");
                break;
            }
        }
    }

    free(audio_tmp);
}

int stream_reader_start(const char *host, int port, const char *path)
{
    int sock = -1;
    stream_reader_stop();
    ensure_reader_resources();
    if (!g_slots) {
        return 0;
    }

    g_preread_len = 0;
    g_preread_pos = 0;
    g_is_chunked = 0;
    g_chunk_rem = 0;
    if (!net_open_spkf_stream(host, port, path, 7000, &sock, g_preread, sizeof(g_preread), &g_preread_len, &g_is_chunked)) {
        return 0;
    }
    app_log_line("spkf stream opened (chunked=%d preread=%u)", g_is_chunked, (unsigned)g_preread_len);

    sysMutexLock(g_ring_mtx, 0);
    g_slot_r = 0;
    g_slot_w = 0;
    g_slot_count = 0;
    memset(&g_live_meta, 0, sizeof(g_live_meta));
    g_stream_failed = 0;
    g_stream_upstream_err = 0;
    g_stream_err[0] = '\0';
    sysMutexUnlock(g_ring_mtx);

    g_stream_sock = sock;
    g_reader_running = 1;
    if (sysThreadCreate(&g_reader_tid, reader_thread_entry, NULL, 450, 131072, THREAD_JOINABLE, "spkr_net") != 0) {
        g_reader_running = 0;
        net_socket_close_safe(&g_stream_sock);
        return 0;
    }
    g_thread_alive = 1;
    return 1;
}

void stream_reader_stop(void)
{
    if (!g_sync_created) {
        return;
    }
    g_reader_running = 0;
    net_socket_close_safe(&g_stream_sock);

    sysMutexLock(g_ring_mtx, 0);
    sysCondBroadcast(g_ring_cond);
    sysMutexUnlock(g_ring_mtx);

    if (g_thread_alive) {
        u64 ret = 0;
        sysThreadJoin(g_reader_tid, &ret);
        g_thread_alive = 0;
    }
}

int stream_reader_pop_jpeg(unsigned char *dst_buf, size_t dst_cap, size_t *out_len, u32 *out_pts_ms, u32 timeout_ms)
{
    int got = 0;
    if (!g_sync_created || !g_slots) return 0;

    sysMutexLock(g_ring_mtx, 0);
    if (g_slot_count == 0 && g_reader_running && !g_stream_failed && timeout_ms > 0) {
        sysCondWait(g_ring_cond, (u64)timeout_ms * 1000ULL);
    }
    if (g_slot_count > 0) {
        jpeg_slot_t *sl = &g_slots[g_slot_r];
        if (sl->len <= dst_cap) {
            memcpy(dst_buf, sl->data, sl->len);
            if (out_len) *out_len = sl->len;
            if (out_pts_ms) *out_pts_ms = sl->pts_ms;
            got = 1;
        }
        g_slot_r = (g_slot_r + 1) % SPKF_RING_SLOTS;
        g_slot_count--;
    }
    sysMutexUnlock(g_ring_mtx);
    return got;
}

void stream_reader_get_meta(spkf_live_meta_t *out_meta)
{
    if (!out_meta) return;
    if (!g_sync_created) {
        memset(out_meta, 0, sizeof(*out_meta));
        return;
    }
    sysMutexLock(g_ring_mtx, 0);
    *out_meta = g_live_meta;
    sysMutexUnlock(g_ring_mtx);
}

int stream_reader_has_error(char *out_msg, size_t out_msg_sz)
{
    int failed = 0;
    if (!g_sync_created) return 0;
    sysMutexLock(g_ring_mtx, 0);
    failed = g_stream_failed;
    if (failed && out_msg && out_msg_sz > 0) {
        strncpy(out_msg, g_stream_err, out_msg_sz - 1);
        out_msg[out_msg_sz - 1] = '\0';
    }
    sysMutexUnlock(g_ring_mtx);
    return failed;
}

int stream_reader_is_upstream_error(void)
{
    int up = 0;
    if (!g_sync_created) return 0;
    sysMutexLock(g_ring_mtx, 0);
    up = g_stream_upstream_err;
    sysMutexUnlock(g_ring_mtx);
    return up;
}

int stream_reader_is_active(void)
{
    return (g_thread_alive && g_reader_running && !g_stream_failed) ? 1 : 0;
}
