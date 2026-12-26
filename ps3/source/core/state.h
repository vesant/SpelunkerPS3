/* shared data structures, constants, and logging declarations for spelunkr ps3 */
#ifndef SPELUNKR_STATE_H
#define SPELUNKR_STATE_H

#include <ppu-types.h>
#include <stddef.h>

#define SPELUNKR_APP_VERSION       "1.13"
#define SPELUNKR_MAX_CHANNELS      64
#define SPELUNKR_MAX_CATEGORIES    12
#define SPELUNKR_USRDIR_PATH       "/dev_hdd0/game/SPELK0001/USRDIR"
#define SPELUNKR_CONFIG_PATH       "/dev_hdd0/game/SPELK0001/USRDIR/config.ini"
#define SPELUNKR_USB_CONFIG_PATH   "/dev_usb000/spelunkr_config.ini"
#define SPELUNKR_FAVORITES_PATH    "/dev_hdd0/game/SPELK0001/USRDIR/favorites.txt"
#define SPELUNKR_LOG_PATH          "/dev_hdd0/tmp/spelunkr_ps3.log"

typedef enum {
    screen_splash = 0,
    screen_guide = 1,
    screen_player = 2,
    screen_error = 3
} app_screen_e;

typedef enum {
    modal_none = 0,
    modal_search_input = 1,
    modal_server_input = 2
} modal_mode_e;

typedef struct {
    int auto_discover;
    char server_host[64];
    char last_server_host[64];
    char active_server_host[64];
    int server_port;
    int video_w;
    int video_h;
    int video_fps;
    int video_q;
    char log_udp_host[64];
} app_config_t;

typedef struct {
    int ok;
    char os_name[32];
    int using_backup;
    int channels_count;
    s64 server_time_epoch;
    int latency_ms;
    char discovery_mode[16];
    char last_error[128];
} server_health_t;

typedef struct {
    int loaded;
    int attempted;
    int width;
    int height;
    u32 *pixels;
} thumb_slot_t;

typedef struct {
    char id[48];
    int number;
    char name[64];
    char category[32];
    u32 color_rgb;
    int is_favorite;

    char now_title[96];
    char now_desc[224];
    char now_kind[20];
    s64 now_start;
    s64 now_end;
    int now_duration;
    int now_elapsed;
    float now_progress;

    char next_title[96];
    char next_desc[224];
    s64 next_start;
    s64 next_end;

    char thumb_url[112];
    thumb_slot_t thumb;
} channel_info_t;

typedef struct {
    volatile int exit_requested;
    app_screen_e screen;
    app_screen_e prev_screen;
    modal_mode_e modal;

    app_config_t cfg;
    server_health_t health;

    channel_info_t channels[SPELUNKR_MAX_CHANNELS];
    int channel_count;

    char categories[SPELUNKR_MAX_CATEGORIES][32];
    int category_count;
    int active_category_idx;

    int filtered_indices[SPELUNKR_MAX_CHANNELS];
    int filtered_count;
    int selected_filtered_pos;
    int guide_scroll_top;
    int guide_preview_next;

    char search_query[64];
    int controls_overlay_open;
    int debug_menu_open;
    int debug_menu_sel;
    char debug_status[128];

    char kb_buffer[64];
    int kb_row;
    int kb_col;

    u64 boot_time_ms;
    u64 last_catalog_refresh_ms;
    u64 last_health_check_ms;
    s64 clock_offset_sec;

    int playing_channel_idx;
    int player_details_open;
    int player_no_signal;
    u64 hud_visible_until_ms;

    char status_banner[128];
    char error_message[160];
} app_state_t;

u64 app_now_ms(void);
void app_log_init(const app_config_t *cfg);
void app_log_line(const char *fmt, ...);
void sanitize_to_ascii(const char *src, char *dst, size_t dst_size);
u32 parse_hex_rgb(const char *hex_str, u32 fallback);

#endif
