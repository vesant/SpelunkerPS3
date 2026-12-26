/* rsx double-buffered 2d renderer, legible bitmap typography, and ps3 button badges */
#ifndef SPELUNKR_GFX_H
#define SPELUNKR_GFX_H

#include "../core/controls_map.h"
#include <ppu-types.h>

int gfx_init(void);
void gfx_shutdown(void);

int gfx_width(void);
int gfx_height(void);
void gfx_safe_area(int *out_x, int *out_y, int *out_w, int *out_h);

void gfx_begin_frame(u32 clear_argb);
void gfx_end_frame(void);

void gfx_fill_rect(int x, int y, int w, int h, u32 argb);
void gfx_blend_rect(int x, int y, int w, int h, u32 rgb, u8 alpha);
void gfx_stroke_rect(int x, int y, int w, int h, int thickness, u32 argb);
void gfx_draw_progress_bar(int x, int y, int w, int h, float progress, u32 bg_col, u32 fill_col);

int gfx_text_width(const char *text, int scale);
void gfx_draw_text(int x, int y, const char *text, int scale, u32 argb);
void gfx_draw_text_trunc(int x, int y, int max_w, const char *text, int scale, u32 argb);
int gfx_draw_text_wrapped(int x, int y, int max_w, int max_lines, const char *text, int scale, u32 argb);

void gfx_blit_xrgb_scaled(
    const u32 *src,
    int src_w,
    int src_h,
    int dst_x,
    int dst_y,
    int dst_w,
    int dst_h
);

int gfx_draw_button_badge(int x, int y, int scale, button_id_e btn);
void gfx_draw_context_footer(control_context_e ctx, int x, int y, int w, int h);

#endif
