/* http/1.0 client with non-blocking connect timeout, chunked fallback, and catalog loader */
#ifndef SPELUNKR_NET_CLIENT_H
#define SPELUNKR_NET_CLIENT_H

#include "state.h"
#include <stddef.h>

int net_client_init(void);
void net_client_shutdown(void);

void net_socket_close_safe(int *sock_fd);

int net_http_get_bytes(
    const char *host,
    int port,
    const char *path,
    int timeout_ms,
    unsigned char **out_body,
    size_t *out_len,
    int *out_http_status,
    int *out_latency_ms
);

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
);

int net_check_health(app_state_t *st, const char *host, int port, int timeout_ms);
int net_fetch_catalog(app_state_t *st, int force_refresh);
void net_rebuild_filtered_channels(app_state_t *st);

#endif
