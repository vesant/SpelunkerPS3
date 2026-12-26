/* config.ini management on internal hdd game usrdir with /dev_usb000 fallback */
#include "config.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static void ensure_usrdir_tree(void)
{
    mkdir("/dev_hdd0/game", 0777);
    mkdir("/dev_hdd0/game/SPELK0001", 0777);
    mkdir(SPELUNKR_USRDIR_PATH, 0777);
}

static void trim_inplace(char *s)
{
    size_t len;
    char *start = s;
    while (*start && isspace((unsigned char)*start)) {
        start++;
    }
    if (start != s) {
        memmove(s, start, strlen(start) + 1);
    }
    len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) {
        s[--len] = '\0';
    }
}

void config_set_defaults(app_config_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->auto_discover = 1;
    strncpy(cfg->server_host, "auto", sizeof(cfg->server_host) - 1);
    cfg->last_server_host[0] = '\0';
    cfg->active_server_host[0] = '\0';
    cfg->server_port = 8787;
    cfg->video_w = 640;
    cfg->video_h = 360;
    cfg->video_fps = 25;
    cfg->video_q = 6;
    cfg->log_udp_host[0] = '\0';
}

static int parse_config_file(const char *path, app_config_t *cfg)
{
    FILE *fp = fopen(path, "r");
    char line[256];
    if (!fp) {
        return 0;
    }
    while (fgets(line, sizeof(line), fp)) {
        char *eq;
        char *key;
        char *val;
        trim_inplace(line);
        if (line[0] == '\0' || line[0] == '#' || line[0] == ';') {
            continue;
        }
        eq = strchr(line, '=');
        if (!eq) {
            continue;
        }
        *eq = '\0';
        key = line;
        val = eq + 1;
        trim_inplace(key);
        trim_inplace(val);

        if (strcmp(key, "auto_discover") == 0) {
            cfg->auto_discover = (atoi(val) != 0) ? 1 : 0;
        } else if (strcmp(key, "server_host") == 0) {
            if (val[0] != '\0' && strcmp(val, "127.0.0.1") != 0) {
                strncpy(cfg->server_host, val, sizeof(cfg->server_host) - 1);
                cfg->server_host[sizeof(cfg->server_host) - 1] = '\0';
            }
        } else if (strcmp(key, "last_server_host") == 0) {
            if (strcmp(val, "127.0.0.1") != 0) {
                strncpy(cfg->last_server_host, val, sizeof(cfg->last_server_host) - 1);
                cfg->last_server_host[sizeof(cfg->last_server_host) - 1] = '\0';
            }
        } else if (strcmp(key, "server_port") == 0) {
            int p = atoi(val);
            if (p >= 1 && p <= 65535) cfg->server_port = p;
        } else if (strcmp(key, "video_w") == 0) {
            int w = atoi(val);
            if (w >= 160 && w <= 1280) cfg->video_w = w;
        } else if (strcmp(key, "video_h") == 0) {
            int h = atoi(val);
            if (h >= 120 && h <= 720) cfg->video_h = h;
        } else if (strcmp(key, "video_fps") == 0) {
            int f = atoi(val);
            if (f >= 10 && f <= 60) cfg->video_fps = f;
        } else if (strcmp(key, "video_q") == 0) {
            int q = atoi(val);
            if (q >= 2 && q <= 20) cfg->video_q = q;
        } else if (strcmp(key, "log_udp_host") == 0) {
            strncpy(cfg->log_udp_host, val, sizeof(cfg->log_udp_host) - 1);
            cfg->log_udp_host[sizeof(cfg->log_udp_host) - 1] = '\0';
        }
    }
    fclose(fp);
    return 1;
}

int config_load(app_config_t *cfg)
{
    config_set_defaults(cfg);
    ensure_usrdir_tree();

    if (parse_config_file(SPELUNKR_USB_CONFIG_PATH, cfg)) {
        config_save(cfg);
        return 1;
    }
    if (parse_config_file(SPELUNKR_CONFIG_PATH, cfg)) {
        return 1;
    }
    config_save(cfg);
    return 0;
}

int config_save(const app_config_t *cfg)
{
    FILE *fp;
    ensure_usrdir_tree();
    fp = fopen(SPELUNKR_CONFIG_PATH, "w");
    if (!fp) {
        return 0;
    }
    fprintf(fp, "# spelunkr tv ps3 persistent configuration\n");
    fprintf(fp, "auto_discover=%d\n", cfg->auto_discover ? 1 : 0);
    fprintf(fp, "server_host=%s\n", cfg->server_host[0] ? cfg->server_host : "auto");
    fprintf(fp, "last_server_host=%s\n", cfg->last_server_host);
    fprintf(fp, "server_port=%d\n", cfg->server_port);
    fprintf(fp, "video_w=%d\n", cfg->video_w);
    fprintf(fp, "video_h=%d\n", cfg->video_h);
    fprintf(fp, "video_fps=%d\n", cfg->video_fps);
    fprintf(fp, "video_q=%d\n", cfg->video_q);
    fprintf(fp, "log_udp_host=%s\n", cfg->log_udp_host);
    fclose(fp);
    return 1;
}
