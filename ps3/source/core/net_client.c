/* psl1ght socket http/1.0 client, chunked decoder fallback, and catalog/health api parser */
#include "net_client.h"
#include "favorites.h"
#include "json_min.h"
#include <arpa/inet.h>
#include <ctype.h>
#include <net/net.h>
#include <net/netctl.h>
#include <net/poll.h>
#include <net/socket.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/systime.h>
#include <sys/time.h>

static int g_net_ready = 0;

int net_client_init(void)
{
    if (g_net_ready) {
        return 1;
    }
    if (netInitialize() < 0) {
        return 0;
    }
    netCtlInit();
    g_net_ready = 1;
    return 1;
}

void net_client_shutdown(void)
{
    if (!g_net_ready) {
        return;
    }
    netCtlTerm();
    netDeinitialize();
    g_net_ready = 0;
}

void net_socket_close_safe(int *sock_fd)
{
    if (sock_fd && *sock_fd >= 0) {
        int fd = *sock_fd;
        *sock_fd = -1;
        shutdown(fd, SHUT_RDWR);
        netClose(fd);
    }
}

static int connect_with_timeout(const char *host, int port, int timeout_ms)
{
    struct sockaddr_in addr;
    int fd;
    int nbio = 1;
    int rc;
    struct pollfd pfd;

    if (!host || !host[0] || port <= 0) {
        return -1;
    }
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((u16)port);
    addr.sin_addr.s_addr = inet_addr(host);
    if (addr.sin_addr.s_addr == INADDR_NONE) {
        return -1;
    }

    fd = netSocket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) {
        return -1;
    }

    netSetSockOpt(fd, SOL_SOCKET, SO_NBIO, &nbio, sizeof(nbio));
    rc = netConnect(fd, (struct sockaddr *)&addr, sizeof(addr));
    if (rc < 0) {
        int err = net_errno;
        if (err != NET_EINPROGRESS && err != NET_EWOULDBLOCK && err != NET_EALREADY) {
            netClose(fd);
            return -1;
        }
        pfd.fd = fd;
        pfd.events = POLLOUT;
        pfd.revents = 0;
        /* use netpoll instead of fd_set/select to avoid socket_fd_mask overflow */
        rc = netPoll(&pfd, 1, timeout_ms);
        if (rc <= 0 || !(pfd.revents & POLLOUT)) {
            netClose(fd);
            return -1;
        }
        {
            int so_err = 0;
            socklen_t slen = sizeof(so_err);
            if (netGetSockOpt(fd, SOL_SOCKET, SO_ERROR, &so_err, &slen) < 0 || so_err != 0) {
                netClose(fd);
                return -1;
            }
        }
    }

    nbio = 1;
    netSetSockOpt(fd, SOL_SOCKET, SO_NBIO, &nbio, sizeof(nbio));
    /* leave socket non-blocking; net_http_get_bytes drives timeouts via netpoll */
    return fd;
}

static int send_all_bytes(int fd, const char *buf, size_t len)
{
    size_t off = 0;
    int retries = 0;
    while (off < len) {
        ssize_t n = netSend(fd, buf + off, len - off, 0);
        if (n > 0) {
            off += (size_t)n;
            continue;
        }
        if (n < 0 && (net_errno == NET_EINTR || net_errno == NET_EAGAIN || net_errno == NET_EWOULDBLOCK)) {
            struct pollfd pfd;
            pfd.fd = fd;
            pfd.events = POLLOUT;
            pfd.revents = 0;
            if (netPoll(&pfd, 1, 1500) <= 0 || ++retries > 4) {
                return 0;
            }
            continue;
        }
        return 0;
    }
    return 1;
}

static int str_icontains(const char *hay, const char *needle)
{
    size_t nlen;
    const char *p;
    if (!hay || !needle) return 0;
    nlen = strlen(needle);
    if (nlen == 0) return 1;
    for (p = hay; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) return 1;
    }
    return 0;
}

static unsigned char *decode_chunked_body(const unsigned char *src, size_t src_len, size_t *out_len)
{
    unsigned char *dst = (unsigned char *)malloc(src_len + 1);
    size_t pos = 0;
    size_t wpos = 0;
    if (!dst) return NULL;

    while (pos < src_len) {
        size_t line_end = pos;
        unsigned long chunk_sz = 0;
        char hex_buf[24];
        size_t hlen;
        while (line_end + 1 < src_len && !(src[line_end] == '\r' && src[line_end + 1] == '\n')) {
            line_end++;
        }
        if (line_end + 1 >= src_len) break;
        hlen = line_end - pos;
        if (hlen >= sizeof(hex_buf)) hlen = sizeof(hex_buf) - 1;
        memcpy(hex_buf, src + pos, hlen);
        hex_buf[hlen] = '\0';
        chunk_sz = strtoul(hex_buf, NULL, 16);
        pos = line_end + 2;
        if (chunk_sz == 0) break;
        if (pos + chunk_sz > src_len) {
            chunk_sz = src_len - pos;
        }
        memcpy(dst + wpos, src + pos, chunk_sz);
        wpos += chunk_sz;
        pos += chunk_sz;
        if (pos + 2 <= src_len && src[pos] == '\r' && src[pos + 1] == '\n') {
            pos += 2;
        }
    }
    dst[wpos] = '\0';
    *out_len = wpos;
    return dst;
}

static long parse_content_length(const char *headers)
{
    const char *p = headers;
    while (p && *p) {
        if (strncasecmp(p, "content-length:", 15) == 0) {
            return strtol(p + 15, NULL, 10);
        }
        p = strchr(p, '\n');
        if (p) p++;
    }
    return -1;
}

int net_http_get_bytes(
    const char *host,
    int port,
    const char *path,
    int timeout_ms,
    unsigned char **out_body,
    size_t *out_len,
    int *out_http_status,
    int *out_latency_ms
)
{
    u64 t0 = app_now_ms();
    int fd;
    char req[512];
    size_t cap = 65536;
    size_t total = 0;
    unsigned char *raw;
    size_t hdr_end = 0;
    int found_hdr = 0;
    int status_code = 0;
    long content_len = -1;

    if (out_body) *out_body = NULL;
    if (out_len) *out_len = 0;
    if (out_http_status) *out_http_status = 0;

    fd = connect_with_timeout(host, port, timeout_ms);
    if (fd < 0) {
        app_log_line("http connect failed: %s:%d%s", host ? host : "", port, path ? path : "");
        return 0;
    }

    snprintf(
        req,
        sizeof(req),
        "GET %s HTTP/1.0\r\nHost: %s:%d\r\nUser-Agent: SpelunkrPS3/1.0\r\nAccept: */*\r\nConnection: close\r\n\r\n",
        path,
        host,
        port
    );
    if (!send_all_bytes(fd, req, strlen(req))) {
        app_log_line("http send failed: %s:%d%s", host, port, path);
        netClose(fd);
        return 0;
    }

    raw = (unsigned char *)malloc(cap);
    if (!raw) {
        netClose(fd);
        return 0;
    }

    while (total < 2097152u) {
        ssize_t n;
        size_t want;
        u64 elapsed = app_now_ms() - t0;

        if (total + 8192 >= cap) {
            size_t ncap = cap * 2;
            unsigned char *nraw = (unsigned char *)realloc(raw, ncap);
            if (!nraw) {
                free(raw);
                netClose(fd);
                return 0;
            }
            raw = nraw;
            cap = ncap;
        }

        if (elapsed >= (u64)timeout_ms) {
            app_log_line("http recv timeout on %s (total=%u found_hdr=%d last_err=%d)", path, (unsigned)total, found_hdr, net_errno);
            break;
        }

        /* poll non-blocking netrecv directly in 4kb chunks to avoid ps3 netpoll stalls */
        want = cap - total - 1;
        if (want > 4096u) want = 4096u;
        n = netRecv(fd, raw + total, want, 0);
        if (n < 0) {
            int err = net_errno;
            if (err == NET_EINTR || err == NET_EAGAIN || err == NET_EWOULDBLOCK) {
                sysUsleep(5000);
                continue;
            }
            app_log_line("http recv err=%d on %s (total=%u)", err, path, (unsigned)total);
            break;
        }
        if (n == 0) {
            break;
        }
        total += (size_t)n;
        raw[total] = '\0';
        if (!found_hdr) {
            size_t i;
            for (i = 0; i + 3 < total; i++) {
                if (raw[i] == '\r' && raw[i + 1] == '\n' && raw[i + 2] == '\r' && raw[i + 3] == '\n') {
                    char tmp_hdr[1024];
                    size_t tl = (i + 4) < sizeof(tmp_hdr) - 1 ? (i + 4) : sizeof(tmp_hdr) - 1;
                    memcpy(tmp_hdr, raw, tl);
                    tmp_hdr[tl] = '\0';
                    found_hdr = 1;
                    hdr_end = i + 4;
                    content_len = parse_content_length(tmp_hdr);
                    if (out_latency_ms) {
                        *out_latency_ms = (int)(app_now_ms() - t0);
                    }
                    break;
                }
            }
        }
        /* stop immediately once full content-length body is received */
        if (found_hdr && content_len >= 0 && (long)(total - hdr_end) >= content_len) {
            break;
        }
    }
    netShutdown(fd, SHUT_RDWR);
    netClose(fd);

    if (!found_hdr || hdr_end < 12) {
        app_log_line("http invalid header from %s:%d%s (total=%u)", host, port, path, (unsigned)total);
        free(raw);
        return 0;
    }

    {
        char hdr_copy[1024];
        size_t hcopy_len = hdr_end < sizeof(hdr_copy) - 1 ? hdr_end : sizeof(hdr_copy) - 1;
        const char *sp;
        size_t body_len = total - hdr_end;
        unsigned char *body_buf;

        memcpy(hdr_copy, raw, hcopy_len);
        hdr_copy[hcopy_len] = '\0';
        sp = strchr(hdr_copy, ' ');
        if (sp) {
            status_code = atoi(sp + 1);
        }
        if (out_http_status) {
            *out_http_status = status_code;
        }

        if (str_icontains(hdr_copy, "transfer-encoding: chunked")) {
            size_t dec_len = 0;
            body_buf = decode_chunked_body(raw + hdr_end, body_len, &dec_len);
            free(raw);
            if (!body_buf) return 0;
            if (out_body) *out_body = body_buf; else free(body_buf);
            if (out_len) *out_len = dec_len;
            body_len = dec_len;
        } else {
            body_buf = (unsigned char *)malloc(body_len + 1);
            if (!body_buf) {
                free(raw);
                return 0;
            }
            if (body_len > 0) {
                memcpy(body_buf, raw + hdr_end, body_len);
            }
            body_buf[body_len] = '\0';
            free(raw);
            if (out_body) *out_body = body_buf; else free(body_buf);
            if (out_len) *out_len = body_len;
        }
        app_log_line("http %d %s (body=%u cl=%ld)", status_code, path, (unsigned)body_len, content_len);
    }

    return (status_code >= 200 && status_code < 300) ? 1 : 0;
}

int net_open_spkf_stream(
    const char *host,
    int port,
    const char *path,
    int timeout_ms,
    int *out_sock,
    unsigned char *preread_buf,
    size_t preread_cap,
    size_t *out_preread_len,
    int *out_is_chunked
)
{
    int fd;
    char req[512];
    unsigned char hdr_buf[4096];
    size_t total = 0;
    size_t hdr_end = 0;
    int found_hdr = 0;
    int status_code = 0;
    int rcv_buf_sz = 262144;
    struct timeval tv;

    if (out_sock) *out_sock = -1;
    if (out_preread_len) *out_preread_len = 0;
    if (out_is_chunked) *out_is_chunked = 0;

    fd = connect_with_timeout(host, port, timeout_ms);
    if (fd < 0) {
        return 0;
    }

    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcv_buf_sz, sizeof(rcv_buf_sz));
    tv.tv_sec = 12;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    snprintf(
        req,
        sizeof(req),
        "GET %s HTTP/1.0\r\nHost: %s:%d\r\nUser-Agent: SpelunkrPS3/1.0\r\nConnection: close\r\n\r\n",
        path,
        host,
        port
    );
    if (!send_all_bytes(fd, req, strlen(req))) {
        netClose(fd);
        return 0;
    }

    {
        u64 h_t0 = app_now_ms();
        while (total < sizeof(hdr_buf) - 1) {
            ssize_t n;
            size_t i;
            if ((app_now_ms() - h_t0) > 7000ULL) {
                break;
            }
            n = netRecv(fd, hdr_buf + total, sizeof(hdr_buf) - 1 - total, 0);
            if (n < 0) {
                int err = net_errno;
                if (err == NET_EINTR || err == NET_EAGAIN || err == NET_EWOULDBLOCK) {
                    sysUsleep(5000);
                    continue;
                }
                break;
            }
            if (n == 0) {
                break;
            }
            total += (size_t)n;
            hdr_buf[total] = '\0';
            for (i = 0; i + 3 < total; i++) {
                if (hdr_buf[i] == '\r' && hdr_buf[i + 1] == '\n' && hdr_buf[i + 2] == '\r' && hdr_buf[i + 3] == '\n') {
                    found_hdr = 1;
                    hdr_end = i + 4;
                    break;
                }
            }
            if (found_hdr) break;
        }
    }

    if (!found_hdr) {
        netClose(fd);
        return 0;
    }

    {
        char hdr_only[1024];
        size_t hl = hdr_end < sizeof(hdr_only) - 1 ? hdr_end : sizeof(hdr_only) - 1;
        const char *sp;
        memcpy(hdr_only, hdr_buf, hl);
        hdr_only[hl] = '\0';
        sp = strchr(hdr_only, ' ');
        if (sp) status_code = atoi(sp + 1);
        if (out_is_chunked && str_icontains(hdr_only, "transfer-encoding: chunked")) {
            *out_is_chunked = 1;
        }
    }
    if (status_code < 200 || status_code >= 300) {
        app_log_line("spkf stream http error %d for %s", status_code, path);
        netShutdown(fd, SHUT_RDWR);
        netClose(fd);
        return 0;
    }

    if (total > hdr_end && preread_buf && out_preread_len) {
        size_t rem = total - hdr_end;
        if (rem > preread_cap) rem = preread_cap;
        memcpy(preread_buf, hdr_buf + hdr_end, rem);
        *out_preread_len = rem;
    }

    *out_sock = fd;
    return 1;
}

int net_check_health(app_state_t *st, const char *host, int port, int timeout_ms)
{
    unsigned char *body = NULL;
    size_t len = 0;
    int status = 0;
    int lat = 0;
    json_val_t *root;

    if (!net_http_get_bytes(host, port, "/api/health", timeout_ms, &body, &len, &status, &lat)) {
        st->health.ok = 0;
        snprintf(st->health.last_error, sizeof(st->health.last_error), "No response from %s:%d (HTTP %d)", host, port, status);
        free(body);
        return 0;
    }

    root = json_parse_text((const char *)body, len);
    free(body);
    if (!root) {
        st->health.ok = 0;
        snprintf(st->health.last_error, sizeof(st->health.last_error), "Invalid JSON from %s:%d", host, port);
        return 0;
    }

    st->health.ok = json_as_bool(json_obj_get(root, "ok"), 0);
    sanitize_to_ascii(json_as_str(json_obj_get(root, "os"), "unknown"), st->health.os_name, sizeof(st->health.os_name));
    st->health.using_backup = json_as_bool(json_obj_get(root, "using_backup_catalog"), 0);
    st->health.channels_count = (int)json_as_i64(json_obj_get(root, "channels_count"), 0);
    st->health.server_time_epoch = (s64)json_as_i64(json_obj_get(root, "server_time_epoch"), 0);
    st->health.latency_ms = lat;
    sanitize_to_ascii(json_as_str(json_obj_get(root, "last_error"), ""), st->health.last_error, sizeof(st->health.last_error));

    if (st->health.server_time_epoch > 0) {
        st->clock_offset_sec = st->health.server_time_epoch - (s64)(app_now_ms() / 1000ULL);
    }
    st->last_health_check_ms = app_now_ms();
    json_free_val(root);
    return st->health.ok;
}

static void free_all_thumbs(app_state_t *st)
{
    int i;
    for (i = 0; i < SPELUNKR_MAX_CHANNELS; i++) {
        if (st->channels[i].thumb.pixels) {
            free(st->channels[i].thumb.pixels);
            st->channels[i].thumb.pixels = NULL;
        }
        st->channels[i].thumb.loaded = 0;
        st->channels[i].thumb.attempted = 0;
    }
}

void net_rebuild_filtered_channels(app_state_t *st)
{
    int i;
    const char *active_cat = (st->active_category_idx >= 0 && st->active_category_idx < st->category_count)
                             ? st->categories[st->active_category_idx]
                             : "All";
    int filter_favs = (strcmp(active_cat, "Favorites") == 0);
    int filter_all = (strcmp(active_cat, "All") == 0);
    char prev_sel_id[48];

    prev_sel_id[0] = '\0';
    if (st->selected_filtered_pos >= 0 && st->selected_filtered_pos < st->filtered_count) {
        int old_idx = st->filtered_indices[st->selected_filtered_pos];
        if (old_idx >= 0 && old_idx < st->channel_count) {
            strncpy(prev_sel_id, st->channels[old_idx].id, sizeof(prev_sel_id) - 1);
            prev_sel_id[sizeof(prev_sel_id) - 1] = '\0';
        }
    }

    st->filtered_count = 0;
    for (i = 0; i < st->channel_count; i++) {
        const channel_info_t *ch = &st->channels[i];
        if (filter_favs && !ch->is_favorite) {
            continue;
        }
        if (!filter_all && !filter_favs && strcmp(ch->category, active_cat) != 0) {
            continue;
        }
        if (st->search_query[0] != '\0') {
            char num_buf[16];
            snprintf(num_buf, sizeof(num_buf), "%d", ch->number);
            if (!str_icontains(ch->name, st->search_query) &&
                !str_icontains(ch->now_title, st->search_query) &&
                !str_icontains(ch->now_desc, st->search_query) &&
                !str_icontains(ch->next_title, st->search_query) &&
                !str_icontains(num_buf, st->search_query)) {
                continue;
            }
        }
        st->filtered_indices[st->filtered_count++] = i;
    }

    st->selected_filtered_pos = 0;
    if (prev_sel_id[0] != '\0') {
        for (i = 0; i < st->filtered_count; i++) {
            int cidx = st->filtered_indices[i];
            if (strcmp(st->channels[cidx].id, prev_sel_id) == 0) {
                st->selected_filtered_pos = i;
                break;
            }
        }
    }
    if (st->guide_scroll_top > st->selected_filtered_pos) {
        st->guide_scroll_top = st->selected_filtered_pos;
    }
}

int net_fetch_catalog(app_state_t *st, int force_refresh)
{
    char path[96];
    unsigned char *body = NULL;
    size_t len = 0;
    int status = 0;
    int lat = 0;
    json_val_t *root;
    const json_val_t *cats_arr;
    const json_val_t *chs_arr;
    int i;
    int n_cats;
    int n_chs;

    if (!st->cfg.active_server_host[0]) {
        return 0;
    }
    snprintf(path, sizeof(path), "/api/catalog?refresh=%d", force_refresh ? 1 : 0);
    {
        int attempt;
        int ok = 0;
        int req_timeout_ms = force_refresh ? 15000 : 10000;
        for (attempt = 0; attempt < 3; attempt++) {
            free(body);
            body = NULL;
            len = 0;
            status = 0;
            if (net_http_get_bytes(st->cfg.active_server_host, st->cfg.server_port, path, req_timeout_ms, &body, &len, &status, &lat)) {
                ok = 1;
                break;
            }
            app_log_line("catalog attempt %d/3 failed: status=%d len=%u", attempt + 1, status, (unsigned)len);
            sysUsleep(250000);
        }
        if (!ok) {
            snprintf(st->error_message, sizeof(st->error_message), "Failed to fetch catalog (HTTP %d, %u bytes).", status, (unsigned)len);
            free(body);
            return 0;
        }
    }

    root = json_parse_text((const char *)body, len);
    free(body);
    if (!root) {
        snprintf(st->error_message, sizeof(st->error_message), "Failed to parse catalog JSON (%u bytes).", (unsigned)len);
        app_log_line("catalog json parse failed: len=%u", (unsigned)len);
        return 0;
    }

    st->health.ok = 1;
    st->health.latency_ms = lat;
    st->health.using_backup = json_as_bool(json_obj_get(root, "using_backup_catalog"), 0);
    st->health.server_time_epoch = (s64)json_as_i64(json_obj_get(root, "server_time_epoch"), 0);
    if (st->health.server_time_epoch > 0) {
        st->clock_offset_sec = st->health.server_time_epoch - (s64)(app_now_ms() / 1000ULL);
    }

    st->category_count = 0;
    strncpy(st->categories[st->category_count++], "All", 31);
    strncpy(st->categories[st->category_count++], "Favorites", 31);

    cats_arr = json_obj_get(root, "categories");
    n_cats = json_arr_count(cats_arr);
    for (i = 0; i < n_cats && st->category_count < SPELUNKR_MAX_CATEGORIES; i++) {
        const char *cname = json_as_str(json_arr_at(cats_arr, i), "");
        if (cname[0] != '\0') {
            sanitize_to_ascii(cname, st->categories[st->category_count], 32);
            st->category_count++;
        }
    }
    if (st->active_category_idx >= st->category_count) {
        st->active_category_idx = 0;
    }

    free_all_thumbs(st);
    chs_arr = json_obj_get(root, "channels");
    n_chs = json_arr_count(chs_arr);
    st->channel_count = 0;

    for (i = 0; i < n_chs && st->channel_count < SPELUNKR_MAX_CHANNELS; i++) {
        const json_val_t *cobj = json_arr_at(chs_arr, i);
        const json_val_t *now_obj = json_obj_get(cobj, "now");
        const json_val_t *nxt_obj = json_obj_get(cobj, "next");
        channel_info_t *dst = &st->channels[st->channel_count];
        memset(dst, 0, sizeof(*dst));

        sanitize_to_ascii(json_as_str(json_obj_get(cobj, "id"), ""), dst->id, sizeof(dst->id));
        if (!dst->id[0]) continue;
        dst->number = (int)json_as_i64(json_obj_get(cobj, "number"), st->channel_count + 1);
        sanitize_to_ascii(json_as_str(json_obj_get(cobj, "name"), dst->id), dst->name, sizeof(dst->name));
        sanitize_to_ascii(json_as_str(json_obj_get(cobj, "category"), "Other"), dst->category, sizeof(dst->category));
        dst->color_rgb = parse_hex_rgb(json_as_str(json_obj_get(cobj, "color"), "#3A7CC2"), 0xFF3A7CC2u);
        sanitize_to_ascii(json_as_str(json_obj_get(cobj, "thumb_url"), ""), dst->thumb_url, sizeof(dst->thumb_url));

        if (now_obj) {
            sanitize_to_ascii(json_as_str(json_obj_get(now_obj, "title"), "Em Emissao"), dst->now_title, sizeof(dst->now_title));
            sanitize_to_ascii(json_as_str(json_obj_get(now_obj, "description"), ""), dst->now_desc, sizeof(dst->now_desc));
            sanitize_to_ascii(json_as_str(json_obj_get(now_obj, "kind"), "program"), dst->now_kind, sizeof(dst->now_kind));
            dst->now_start = (s64)json_as_i64(json_obj_get(now_obj, "start_epoch"), 0);
            dst->now_end = (s64)json_as_i64(json_obj_get(now_obj, "end_epoch"), 0);
            dst->now_duration = (int)json_as_i64(json_obj_get(now_obj, "duration_sec"), 1);
            dst->now_elapsed = (int)json_as_i64(json_obj_get(now_obj, "elapsed_sec"), 0);
            dst->now_progress = (float)json_as_f64(json_obj_get(now_obj, "progress"), 0.0);
        }
        if (nxt_obj) {
            sanitize_to_ascii(json_as_str(json_obj_get(nxt_obj, "title"), ""), dst->next_title, sizeof(dst->next_title));
            sanitize_to_ascii(json_as_str(json_obj_get(nxt_obj, "description"), ""), dst->next_desc, sizeof(dst->next_desc));
            dst->next_start = (s64)json_as_i64(json_obj_get(nxt_obj, "start_epoch"), 0);
            dst->next_end = (s64)json_as_i64(json_obj_get(nxt_obj, "end_epoch"), 0);
        }

        st->channel_count++;
    }

    st->health.channels_count = st->channel_count;
    st->last_catalog_refresh_ms = app_now_ms();
    favorites_apply_to_channels(st);
    net_rebuild_filtered_channels(st);
    json_free_val(root);
    app_log_line("loaded catalog with %d channels from %s:%d", st->channel_count, st->cfg.active_server_host, st->cfg.server_port);
    return st->channel_count > 0 ? 1 : 0;
}
