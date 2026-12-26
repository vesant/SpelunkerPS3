/* zero-config server discovery using udp broadcast on port 8787 + cached ip fast-path */
#include "discovery.h"
#include "config.h"
#include "json_min.h"
#include "net_client.h"
#include "../ui/player_hud.h"
#include <arpa/inet.h>
#include <net/net.h>
#include <net/netctl.h>
#include <net/poll.h>
#include <net/socket.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sysutil/sysutil.h>

static u32 compute_directed_broadcast(void)
{
    union net_ctl_info ip_info;
    union net_ctl_info mask_info;
    u32 ip_val;
    u32 mask_val;

    memset(&ip_info, 0, sizeof(ip_info));
    memset(&mask_info, 0, sizeof(mask_info));
    if (netCtlGetInfo(NET_CTL_INFO_IP_ADDRESS, &ip_info) < 0) {
        return INADDR_BROADCAST;
    }
    if (netCtlGetInfo(NET_CTL_INFO_NETMASK, &mask_info) < 0) {
        return INADDR_BROADCAST;
    }
    ip_val = inet_addr(ip_info.ip_address);
    mask_val = inet_addr(mask_info.netmask);
    if (ip_val == INADDR_NONE || mask_val == INADDR_NONE || mask_val == 0) {
        return INADDR_BROADCAST;
    }
    return (ip_val & mask_val) | (~mask_val);
}

int discovery_find_server_udp(app_state_t *st, char *out_host, size_t out_host_sz, int *out_port)
{
    int sock;
    int yes = 1;
    struct sockaddr_in bind_addr;
    struct sockaddr_in bcast_global;
    struct sockaddr_in bcast_subnet;
    u32 directed_bcast;
    const char *probe_msg = "SPELUNKR_DISCOVER_V1|PS3|SPELK0001";
    int attempt;
    int disc_port = st->cfg.server_port > 0 ? st->cfg.server_port : 8787;

    sock = netSocket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        app_log_line("discovery: netSocket failed (%d)", sock);
        return 0;
    }

    netSetSockOpt(sock, SOL_SOCKET, SO_BROADCAST, &yes, sizeof(yes));
    netSetSockOpt(sock, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    memset(&bind_addr, 0, sizeof(bind_addr));
    bind_addr.sin_family = AF_INET;
    bind_addr.sin_port = htons(0);
    bind_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    netBind(sock, (struct sockaddr *)&bind_addr, sizeof(bind_addr));

    memset(&bcast_global, 0, sizeof(bcast_global));
    bcast_global.sin_family = AF_INET;
    bcast_global.sin_port = htons((u16)disc_port);
    bcast_global.sin_addr.s_addr = INADDR_BROADCAST;

    directed_bcast = compute_directed_broadcast();
    memset(&bcast_subnet, 0, sizeof(bcast_subnet));
    bcast_subnet.sin_family = AF_INET;
    bcast_subnet.sin_port = htons((u16)disc_port);
    bcast_subnet.sin_addr.s_addr = directed_bcast;
    app_log_line("discovery: udp socket=0x%x port=%d bcast=0x%08x", (unsigned)sock, disc_port, (unsigned)directed_bcast);

    for (attempt = 0; attempt < 3 && !st->exit_requested; attempt++) {
        int slice;
        char probe_lbl[96];
        snprintf(probe_lbl, sizeof(probe_lbl), "Searching for Spelunkr server on LAN (attempt %d/3)...", attempt + 1);
        player_hud_show_loading(probe_lbl, 0.25f + ((float)(attempt + 1) * 0.20f));
        netSendTo(sock, probe_msg, strlen(probe_msg), 0, (struct sockaddr *)&bcast_global, sizeof(bcast_global));
        if (directed_bcast != INADDR_BROADCAST) {
            netSendTo(sock, probe_msg, strlen(probe_msg), 0, (struct sockaddr *)&bcast_subnet, sizeof(bcast_subnet));
        }

        for (slice = 0; slice < 6 && !st->exit_requested; slice++) {
            struct pollfd pfd;
            int rc;
            sysUtilCheckCallback();
            pfd.fd = sock;
            pfd.events = POLLIN;
            pfd.revents = 0;
            /* use netpoll instead of fd_set/select to avoid socket_fd_mask overflow */
            rc = netPoll(&pfd, 1, 150);
            if (rc > 0 && (pfd.revents & POLLIN)) {
                char rbuf[512];
                struct sockaddr_in from_addr;
                socklen_t from_len = sizeof(from_addr);
                ssize_t n = netRecvFrom(sock, rbuf, sizeof(rbuf) - 1, 0, (struct sockaddr *)&from_addr, &from_len);
                if (n > 0) {
                    json_val_t *root;
                    rbuf[n] = '\0';
                    root = json_parse_text(rbuf, (size_t)n);
                    if (root) {
                        const char *magic = json_as_str(json_obj_get(root, "magic"), "");
                        if (strcmp(magic, "SPELUNKR_HERE_V1") == 0) {
                            const char *h = json_as_str(json_obj_get(root, "host"), "");
                            int p = (int)json_as_i64(json_obj_get(root, "port"), disc_port);
                            if (h[0] != '\0' && strcmp(h, "127.0.0.1") != 0) {
                                strncpy(out_host, h, out_host_sz - 1);
                                out_host[out_host_sz - 1] = '\0';
                            } else {
                                const char *sender_ip = inet_ntoa(from_addr.sin_addr);
                                strncpy(out_host, sender_ip ? sender_ip : "", out_host_sz - 1);
                                out_host[out_host_sz - 1] = '\0';
                            }
                            if (out_port && p >= 1 && p <= 65535) {
                                *out_port = p;
                            }
                            json_free_val(root);
                            netClose(sock);
                            app_log_line("udp auto-discovered server at %s:%d", out_host, out_port ? *out_port : disc_port);
                            return out_host[0] != '\0' ? 1 : 0;
                        }
                        json_free_val(root);
                    }
                }
            }
        }
    }

    netClose(sock);
    return 0;
}

int discovery_connect_best_server(app_state_t *st, int force_udp_scan)
{
    int is_auto_host = (st->cfg.server_host[0] == '\0' || strcmp(st->cfg.server_host, "auto") == 0);

    if (!force_udp_scan) {
        if (!is_auto_host) {
            if (net_check_health(st, st->cfg.server_host, st->cfg.server_port, 1800)) {
                strncpy(st->cfg.active_server_host, st->cfg.server_host, sizeof(st->cfg.active_server_host) - 1);
                strncpy(st->cfg.last_server_host, st->cfg.server_host, sizeof(st->cfg.last_server_host) - 1);
                strncpy(st->health.discovery_mode, "MANUAL", sizeof(st->health.discovery_mode) - 1);
                config_save(&st->cfg);
                return 1;
            }
        } else if (st->cfg.last_server_host[0] != '\0') {
            if (net_check_health(st, st->cfg.last_server_host, st->cfg.server_port, 2500)) {
                strncpy(st->cfg.active_server_host, st->cfg.last_server_host, sizeof(st->cfg.active_server_host) - 1);
                strncpy(st->health.discovery_mode, "AUTO", sizeof(st->health.discovery_mode) - 1);
                return 1;
            }
        }
    }

    if (force_udp_scan || st->cfg.auto_discover || is_auto_host) {
        char found_ip[64];
        int found_port = st->cfg.server_port;
        found_ip[0] = '\0';
        if (discovery_find_server_udp(st, found_ip, sizeof(found_ip), &found_port)) {
            /* skip redundant tcp /api/health right after valid udp reply to prevent rapid socket stall */
            strncpy(st->cfg.active_server_host, found_ip, sizeof(st->cfg.active_server_host) - 1);
            strncpy(st->cfg.last_server_host, found_ip, sizeof(st->cfg.last_server_host) - 1);
            st->cfg.server_port = found_port;
            st->health.ok = 1;
            if (force_udp_scan) {
                strncpy(st->cfg.server_host, "auto", sizeof(st->cfg.server_host) - 1);
                st->cfg.auto_discover = 1;
            }
            strncpy(st->health.discovery_mode, "AUTO", sizeof(st->health.discovery_mode) - 1);
            config_save(&st->cfg);
            return 1;
        }
    }

    snprintf(
        st->error_message,
        sizeof(st->error_message),
        "No active Spelunkr server found on LAN (port %d). Make sure start_server.ps1 is running.",
        st->cfg.server_port
    );
    return 0;
}
