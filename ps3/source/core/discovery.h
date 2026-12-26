/* udp broadcast client for automatic spelunkr server discovery on local network */
#ifndef SPELUNKR_DISCOVERY_H
#define SPELUNKR_DISCOVERY_H

#include "state.h"

int discovery_find_server_udp(app_state_t *st, char *out_host, size_t out_host_sz, int *out_port);
int discovery_connect_best_server(app_state_t *st, int force_udp_scan);

#endif
