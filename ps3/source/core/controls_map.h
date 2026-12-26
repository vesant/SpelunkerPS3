/* single source of truth for dualshock 3 button mapping, badges, and input polling */
#ifndef SPELUNKR_CONTROLS_MAP_H
#define SPELUNKR_CONTROLS_MAP_H

#include <ppu-types.h>

typedef enum {
    ctx_guide = 0,
    ctx_player = 1,
    ctx_error = 2
} control_context_e;

typedef enum {
    btn_dpad_ud = 0,
    btn_dpad_lr = 1,
    btn_l1 = 2,
    btn_r1 = 3,
    btn_cross = 4,
    btn_circle = 5,
    btn_triangle = 6,
    btn_square = 7,
    btn_start = 8,
    btn_select = 9,
    btn_ps = 10,
    btn_r2 = 11
} button_id_e;

typedef enum {
    act_none = 0,
    act_nav_vertical,
    act_nav_horizontal,
    act_cat_prev,
    act_cat_next,
    act_primary_confirm,
    act_back_or_clear,
    act_favorite_toggle,
    act_search_or_details,
    act_refresh_or_pause,
    act_controls_overlay,
    act_mute_toggle,
    act_return_live,
    act_auto_discover,
    act_edit_server,
    act_cycle_quality,
    act_quit_app
} control_action_e;

typedef struct {
    control_context_e context;
    button_id_e button;
    control_action_e action;
    int show_in_footer;
    const char *short_label;
    const char *full_desc;
} control_binding_t;

typedef struct {
    u32 held_mask;
    u32 pressed_mask;
    int dir_up;
    int dir_down;
    int dir_left;
    int dir_right;
    u64 next_repeat_ms;
} pad_input_t;

#define BTN_MASK_UP        (1u << 0)
#define BTN_MASK_DOWN      (1u << 1)
#define BTN_MASK_LEFT      (1u << 2)
#define BTN_MASK_RIGHT     (1u << 3)
#define BTN_MASK_L1        (1u << 4)
#define BTN_MASK_R1        (1u << 5)
#define BTN_MASK_CROSS     (1u << 6)
#define BTN_MASK_CIRCLE    (1u << 7)
#define BTN_MASK_TRIANGLE  (1u << 8)
#define BTN_MASK_SQUARE    (1u << 9)
#define BTN_MASK_START     (1u << 10)
#define BTN_MASK_SELECT    (1u << 11)
#define BTN_MASK_R2        (1u << 12)

const control_binding_t *controls_get_table(int *out_count);
const char *controls_button_badge_text(button_id_e btn);
u32 controls_button_badge_color(button_id_e btn);
int controls_button_is_round(button_id_e btn);

void controls_poll_pad(pad_input_t *state, u64 now_ms);
int controls_action_pressed(control_context_e ctx, control_action_e act, const pad_input_t *pad);

#endif
