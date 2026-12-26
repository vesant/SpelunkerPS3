/* read and write line-delimited favorite channel ids */
#include "favorites.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#define MAX_SAVED_FAVS 128

static char g_fav_ids[MAX_SAVED_FAVS][48];
static int g_fav_count = 0;
static int g_fav_loaded = 0;

static void load_fav_file_once(void)
{
    FILE *fp;
    char line[128];
    if (g_fav_loaded) {
        return;
    }
    g_fav_loaded = 1;
    g_fav_count = 0;

    fp = fopen(SPELUNKR_FAVORITES_PATH, "r");
    if (!fp) {
        return;
    }
    while (fgets(line, sizeof(line), fp) && g_fav_count < MAX_SAVED_FAVS) {
        size_t len = strlen(line);
        while (len > 0 && isspace((unsigned char)line[len - 1])) {
            line[--len] = '\0';
        }
        if (len > 0 && line[0] != '#') {
            strncpy(g_fav_ids[g_fav_count], line, sizeof(g_fav_ids[0]) - 1);
            g_fav_ids[g_fav_count][sizeof(g_fav_ids[0]) - 1] = '\0';
            g_fav_count++;
        }
    }
    fclose(fp);
}

static void save_fav_file(void)
{
    FILE *fp;
    int i;
    mkdir("/dev_hdd0/game", 0777);
    mkdir("/dev_hdd0/game/SPELK0001", 0777);
    mkdir(SPELUNKR_USRDIR_PATH, 0777);
    fp = fopen(SPELUNKR_FAVORITES_PATH, "w");
    if (!fp) {
        return;
    }
    for (i = 0; i < g_fav_count; i++) {
        if (g_fav_ids[i][0] != '\0') {
            fprintf(fp, "%s\n", g_fav_ids[i]);
        }
    }
    fclose(fp);
}

static int is_id_fav(const char *id)
{
    int i;
    load_fav_file_once();
    for (i = 0; i < g_fav_count; i++) {
        if (strcmp(g_fav_ids[i], id) == 0) {
            return 1;
        }
    }
    return 0;
}

void favorites_apply_to_channels(app_state_t *st)
{
    int i;
    load_fav_file_once();
    for (i = 0; i < st->channel_count; i++) {
        st->channels[i].is_favorite = is_id_fav(st->channels[i].id);
    }
}

void favorites_toggle_channel(app_state_t *st, int channel_idx)
{
    int i;
    const char *cid;
    if (channel_idx < 0 || channel_idx >= st->channel_count) {
        return;
    }
    load_fav_file_once();
    cid = st->channels[channel_idx].id;

    for (i = 0; i < g_fav_count; i++) {
        if (strcmp(g_fav_ids[i], cid) == 0) {
            int j;
            for (j = i; j < g_fav_count - 1; j++) {
                memcpy(g_fav_ids[j], g_fav_ids[j + 1], sizeof(g_fav_ids[0]));
            }
            g_fav_count--;
            st->channels[channel_idx].is_favorite = 0;
            save_fav_file();
            return;
        }
    }

    if (g_fav_count < MAX_SAVED_FAVS) {
        strncpy(g_fav_ids[g_fav_count], cid, sizeof(g_fav_ids[0]) - 1);
        g_fav_ids[g_fav_count][sizeof(g_fav_ids[0]) - 1] = '\0';
        g_fav_count++;
        st->channels[channel_idx].is_favorite = 1;
        save_fav_file();
    }
}
