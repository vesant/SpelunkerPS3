/* rsx 720p/1080p linear framebuffer 2d graphics engine and programmatic ps3 button badges */
#include "gfx.h"
#include <malloc.h>
#include <rsx/gcm_sys.h>
#include <rsx/rsx.h>
#include <stdlib.h>
#include <string.h>
#include <sys/systime.h>
#include <sysutil/sysutil.h>
#include <sysutil/video.h>

static void *g_host_io = NULL;
static gcmContextData *g_rsx_ctx = NULL;
static u32 *g_fb_ptr[2] = { NULL, NULL };
static u32 *g_ram_fb = NULL;
static u32 g_fb_offset[2] = { 0, 0 };
static int g_cur_fb = 0;
static int g_scr_w = 1280;
static int g_scr_h = 720;
static int g_pitch_px = 1280;
static int g_gfx_ready = 0;
static int g_first_fb = 1;

/* compact 8x8 ascii bitmap font covering 0x20..0x7e */
static const u8 g_font8x8[95][8] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /* ' ' */
    {0x18,0x3C,0x3C,0x18,0x18,0x00,0x18,0x00}, /* '!' */
    {0x6C,0x6C,0x24,0x00,0x00,0x00,0x00,0x00}, /* '"' */
    {0x6C,0x6C,0xFE,0x6C,0xFE,0x6C,0x6C,0x00}, /* '#' */
    {0x18,0x3E,0x60,0x3C,0x06,0x7C,0x18,0x00}, /* '$' */
    {0x00,0xC6,0xCC,0x18,0x30,0x66,0xC6,0x00}, /* '%' */
    {0x38,0x6C,0x38,0x76,0xDC,0xCC,0x76,0x00}, /* '&' */
    {0x18,0x18,0x30,0x00,0x00,0x00,0x00,0x00}, /* '\'' */
    {0x0C,0x18,0x30,0x30,0x30,0x18,0x0C,0x00}, /* '(' */
    {0x30,0x18,0x0C,0x0C,0x0C,0x18,0x30,0x00}, /* ')' */
    {0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00,0x00}, /* '*' */
    {0x00,0x18,0x18,0x7E,0x18,0x18,0x00,0x00}, /* '+' */
    {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x30}, /* ',' */
    {0x00,0x00,0x00,0x7E,0x00,0x00,0x00,0x00}, /* '-' */
    {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x00}, /* '.' */
    {0x06,0x0C,0x18,0x30,0x60,0xC0,0x80,0x00}, /* '/' */
    {0x7C,0xC6,0xCE,0xD6,0xE6,0xC6,0x7C,0x00}, /* '0' */
    {0x18,0x38,0x18,0x18,0x18,0x18,0x7E,0x00}, /* '1' */
    {0x7C,0xC6,0x06,0x1C,0x30,0x66,0xFE,0x00}, /* '2' */
    {0x7C,0xC6,0x06,0x3C,0x06,0xC6,0x7C,0x00}, /* '3' */
    {0x1C,0x3C,0x6C,0xCC,0xFE,0x0C,0x1E,0x00}, /* '4' */
    {0xFE,0xC0,0xFC,0x06,0x06,0xC6,0x7C,0x00}, /* '5' */
    {0x38,0x60,0xC0,0xFC,0xC6,0xC6,0x7C,0x00}, /* '6' */
    {0xFE,0xC6,0x0C,0x18,0x30,0x30,0x30,0x00}, /* '7' */
    {0x7C,0xC6,0xC6,0x7C,0xC6,0xC6,0x7C,0x00}, /* '8' */
    {0x7C,0xC6,0xC6,0x7E,0x06,0x0C,0x78,0x00}, /* '9' */
    {0x00,0x18,0x18,0x00,0x00,0x18,0x18,0x00}, /* ':' */
    {0x00,0x18,0x18,0x00,0x00,0x18,0x18,0x30}, /* ';' */
    {0x0C,0x18,0x30,0x60,0x30,0x18,0x0C,0x00}, /* '<' */
    {0x00,0x00,0x7E,0x00,0x7E,0x00,0x00,0x00}, /* '=' */
    {0x30,0x18,0x0C,0x06,0x0C,0x18,0x30,0x00}, /* '>' */
    {0x7C,0xC6,0x0C,0x18,0x18,0x00,0x18,0x00}, /* '?' */
    {0x7C,0xC6,0xDE,0xDE,0xDE,0xC0,0x78,0x00}, /* '@' */
    {0x38,0x6C,0xC6,0xFE,0xC6,0xC6,0xC6,0x00}, /* 0x41 */
    {0xFC,0x66,0x66,0x7C,0x66,0x66,0xFC,0x00}, /* 0x42 */
    {0x3C,0x66,0xC0,0xC0,0xC0,0x66,0x3C,0x00}, /* 0x43 */
    {0xF8,0x6C,0x66,0x66,0x66,0x6C,0xF8,0x00}, /* 0x44 */
    {0xFE,0x62,0x68,0x78,0x68,0x62,0xFE,0x00}, /* 0x45 */
    {0xFE,0x62,0x68,0x78,0x68,0x60,0xF0,0x00}, /* 0x46 */
    {0x3C,0x66,0xC0,0xC0,0xCE,0x66,0x3E,0x00}, /* 0x47 */
    {0xC6,0xC6,0xC6,0xFE,0xC6,0xC6,0xC6,0x00}, /* 0x48 */
    {0x3C,0x18,0x18,0x18,0x18,0x18,0x3C,0x00}, /* 0x49 */
    {0x1E,0x0C,0x0C,0x0C,0xCC,0xCC,0x78,0x00}, /* 0x4a */
    {0xE6,0x66,0x6C,0x78,0x6C,0x66,0xE6,0x00}, /* 0x4b */
    {0xF0,0x60,0x60,0x60,0x62,0x66,0xFE,0x00}, /* 0x4c */
    {0xC6,0xEE,0xFE,0xFE,0xD6,0xC6,0xC6,0x00}, /* 0x4d */
    {0xC6,0xE6,0xF6,0xDE,0xCE,0xC6,0xC6,0x00}, /* 0x4e */
    {0x7C,0xC6,0xC6,0xC6,0xC6,0xC6,0x7C,0x00}, /* 0x4f */
    {0xFC,0x66,0x66,0x7C,0x60,0x60,0xF0,0x00}, /* 0x50 */
    {0x7C,0xC6,0xC6,0xC6,0xD6,0xDE,0x7C,0x06}, /* 0x51 */
    {0xFC,0x66,0x66,0x7C,0x6C,0x66,0xE6,0x00}, /* 0x52 */
    {0x7C,0xC6,0x60,0x38,0x0C,0xC6,0x7C,0x00}, /* 0x53 */
    {0x7E,0x5A,0x18,0x18,0x18,0x18,0x3C,0x00}, /* 0x54 */
    {0xC6,0xC6,0xC6,0xC6,0xC6,0xC6,0x7C,0x00}, /* 0x55 */
    {0xC6,0xC6,0xC6,0xC6,0x6C,0x38,0x10,0x00}, /* 0x56 */
    {0xC6,0xC6,0xD6,0xFE,0xFE,0xEE,0xC6,0x00}, /* 0x57 */
    {0xC6,0x6C,0x38,0x38,0x6C,0xC6,0xC6,0x00}, /* 0x58 */
    {0x66,0x66,0x66,0x3C,0x18,0x18,0x3C,0x00}, /* 0x59 */
    {0xFE,0xC6,0x8C,0x18,0x32,0x66,0xFE,0x00}, /* 0x5a */
    {0x3C,0x30,0x30,0x30,0x30,0x30,0x3C,0x00}, /* '[' */
    {0xC0,0x60,0x30,0x18,0x0C,0x06,0x02,0x00}, /* '\\' */
    {0x3C,0x0C,0x0C,0x0C,0x0C,0x0C,0x3C,0x00}, /* ']' */
    {0x10,0x38,0x6C,0xC6,0x00,0x00,0x00,0x00}, /* '^' */
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF}, /* '_' */
    {0x30,0x18,0x0C,0x00,0x00,0x00,0x00,0x00}, /* '`' */
    {0x00,0x00,0x78,0x0C,0x7C,0xCC,0x76,0x00}, /* 'a' */
    {0xE0,0x60,0x7C,0x66,0x66,0x66,0xDC,0x00}, /* 'b' */
    {0x00,0x00,0x7C,0xC6,0xC0,0xC6,0x7C,0x00}, /* 'c' */
    {0x1C,0x0C,0x7C,0xCC,0xCC,0xCC,0x76,0x00}, /* 'd' */
    {0x00,0x00,0x7C,0xC6,0xFE,0xC0,0x7C,0x00}, /* 'e' */
    {0x3C,0x66,0x60,0xF8,0x60,0x60,0xF0,0x00}, /* 'f' */
    {0x00,0x00,0x76,0xCC,0xCC,0x7C,0x0C,0xF8}, /* 'g' */
    {0xE0,0x60,0x6C,0x76,0x66,0x66,0xE6,0x00}, /* 'h' */
    {0x18,0x00,0x38,0x18,0x18,0x18,0x3C,0x00}, /* 'i' */
    {0x06,0x00,0x06,0x06,0x06,0x66,0x66,0x3C}, /* 'j' */
    {0xE0,0x60,0x66,0x6C,0x78,0x6C,0xE6,0x00}, /* 'k' */
    {0x38,0x18,0x18,0x18,0x18,0x18,0x3C,0x00}, /* 'l' */
    {0x00,0x00,0xEC,0xFE,0xD6,0xC6,0xC6,0x00}, /* 'm' */
    {0x00,0x00,0xDC,0x66,0x66,0x66,0x66,0x00}, /* 'n' */
    {0x00,0x00,0x7C,0xC6,0xC6,0xC6,0x7C,0x00}, /* 'o' */
    {0x00,0x00,0xDC,0x66,0x66,0x7C,0x60,0xF0}, /* 'p' */
    {0x00,0x00,0x76,0xCC,0xCC,0x7C,0x0C,0x1E}, /* 'q' */
    {0x00,0x00,0xDC,0x76,0x60,0x60,0xF0,0x00}, /* 'r' */
    {0x00,0x00,0x7E,0xC0,0x7C,0x06,0xFC,0x00}, /* 's' */
    {0x30,0x30,0xFC,0x30,0x30,0x36,0x1C,0x00}, /* 't' */
    {0x00,0x00,0xCC,0xCC,0xCC,0xCC,0x76,0x00}, /* 'u' */
    {0x00,0x00,0xC6,0xC6,0xC6,0x6C,0x38,0x00}, /* 'v' */
    {0x00,0x00,0xC6,0xC6,0xD6,0xFE,0x6C,0x00}, /* 'w' */
    {0x00,0x00,0xC6,0x6C,0x38,0x6C,0xC6,0x00}, /* 'x' */
    {0x00,0x00,0xC6,0xC6,0xC6,0x7E,0x06,0xFC}, /* 'y' */
    {0x00,0x00,0xFE,0x8C,0x18,0x32,0xFE,0x00}, /* 'z' */
    {0x0E,0x18,0x18,0x70,0x18,0x18,0x0E,0x00}, /* '{' */
    {0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x00}, /* '|' */
    {0x70,0x18,0x18,0x0E,0x18,0x18,0x70,0x00}, /* '}' */
    {0x76,0xDC,0x00,0x00,0x00,0x00,0x00,0x00}  /* '~' */
};

static void wait_rsx_flip(void)
{
    u32 spins = 0;
    /* gcmgetflipstatus returns non-zero while flip is pending and zero when complete */
    while (gcmGetFlipStatus() != 0 && spins < 500) {
        sysUtilCheckCallback();
        sysUsleep(200);
        spins++;
    }
    gcmResetFlipStatus();
}

int gfx_init(void)
{
    videoState vstate;
    videoResolution vres;
    videoConfiguration vcfg;
    u32 pitch_bytes;
    int i;

    if (g_gfx_ready) {
        return 1;
    }

    g_host_io = memalign(1024 * 1024, 1024 * 1024);
    if (!g_host_io) {
        return 0;
    }
    if (rsxInit(&g_rsx_ctx, 0x10000, 1024 * 1024, g_host_io) != 0) {
        free(g_host_io);
        g_host_io = NULL;
        return 0;
    }

    if (videoGetState(0, 0, &vstate) != 0) {
        return 0;
    }
    if (videoGetResolution(vstate.displayMode.resolution, &vres) != 0) {
        return 0;
    }

    g_scr_w = (int)vres.width;
    g_scr_h = (int)vres.height;
    pitch_bytes = (u32)g_scr_w * 4u;
    g_pitch_px = g_scr_w;

    memset(&vcfg, 0, sizeof(vcfg));
    vcfg.resolution = vstate.displayMode.resolution;
    vcfg.format = VIDEO_BUFFER_FORMAT_XRGB;
    vcfg.aspect = vstate.displayMode.aspect;
    vcfg.pitch = pitch_bytes;

    if (videoConfigure(0, &vcfg, NULL, 0) != 0) {
        return 0;
    }
    for (i = 0; i < 50; i++) {
        if (videoGetState(0, 0, &vstate) == 0 && vstate.state == VIDEO_STATE_ENABLED) {
            break;
        }
        sysUsleep(10000);
    }

    gcmSetFlipMode(GCM_FLIP_VSYNC);
    for (i = 0; i < 2; i++) {
        g_fb_ptr[i] = (u32 *)rsxMemalign(64, pitch_bytes * (u32)g_scr_h);
        if (!g_fb_ptr[i]) {
            return 0;
        }
        memset(g_fb_ptr[i], 0, pitch_bytes * (u32)g_scr_h);
        rsxAddressToOffset(g_fb_ptr[i], &g_fb_offset[i]);
        gcmSetDisplayBuffer((u8)i, g_fb_offset[i], pitch_bytes, (u32)g_scr_w, (u32)g_scr_h);
    }

    g_ram_fb = (u32 *)memalign(128, pitch_bytes * (u32)g_scr_h);
    if (!g_ram_fb) {
        return 0;
    }
    memset(g_ram_fb, 0, pitch_bytes * (u32)g_scr_h);

    gcmResetFlipStatus();
    g_cur_fb = 0;
    g_first_fb = 1;
    g_gfx_ready = 1;
    return 1;
}

void gfx_shutdown(void)
{
    int i;
    if (!g_gfx_ready) return;
    if (g_ram_fb) {
        free(g_ram_fb);
        g_ram_fb = NULL;
    }
    for (i = 0; i < 2; i++) {
        if (g_fb_ptr[i]) {
            rsxFree(g_fb_ptr[i]);
            g_fb_ptr[i] = NULL;
        }
    }
    if (g_host_io) {
        free(g_host_io);
        g_host_io = NULL;
    }
    g_gfx_ready = 0;
}

int gfx_width(void)  { return g_scr_w; }
int gfx_height(void) { return g_scr_h; }

void gfx_safe_area(int *out_x, int *out_y, int *out_w, int *out_h)
{
    int mx = g_scr_w / 20;
    int my = g_scr_h / 20;
    if (out_x) *out_x = mx;
    if (out_y) *out_y = my;
    if (out_w) *out_w = g_scr_w - (mx * 2);
    if (out_h) *out_h = g_scr_h - (my * 2);
}

void gfx_begin_frame(u32 clear_argb)
{
    if (!g_first_fb) {
        wait_rsx_flip();
    }
    gfx_fill_rect(0, 0, g_scr_w, g_scr_h, clear_argb);
}

void gfx_end_frame(void)
{
    /* copy cached system-ram shadow framebuffer to rsx vram in one fast sequential burst */
    if (g_ram_fb && g_fb_ptr[g_cur_fb]) {
        const u64 *src64 = (const u64 *)g_ram_fb;
        u64 *dst64 = (u64 *)g_fb_ptr[g_cur_fb];
        size_t words = ((size_t)g_scr_w * (size_t)g_scr_h * 4u) / 8u;
        size_t i;
        for (i = 0; i < words; i++) {
            dst64[i] = src64[i];
        }
    }
    if (gcmSetFlip(g_rsx_ctx, (u8)g_cur_fb) != 0) {
        return;
    }
    rsxFlushBuffer(g_rsx_ctx);
    gcmSetWaitFlip(g_rsx_ctx);
    g_first_fb = 0;
    g_cur_fb ^= 1;
}

static inline void put_px(u32 *fb, int x, int y, u32 col)
{
    if ((unsigned)x < (unsigned)g_scr_w && (unsigned)y < (unsigned)g_scr_h) {
        fb[y * g_pitch_px + x] = col;
    }
}

void gfx_fill_rect(int x, int y, int w, int h, u32 argb)
{
    u32 *fb = g_ram_fb;
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = (x + w) > g_scr_w ? g_scr_w : (x + w);
    int y1 = (y + h) > g_scr_h ? g_scr_h : (y + h);
    int yy, xx;
    if (!fb || x0 >= x1 || y0 >= y1) return;

    for (yy = y0; yy < y1; yy++) {
        u32 *row = fb + (yy * g_pitch_px) + x0;
        int span = x1 - x0;
        for (xx = 0; xx < span; xx++) {
            row[xx] = argb;
        }
    }
}

void gfx_blend_rect(int x, int y, int w, int h, u32 rgb, u8 alpha)
{
    u32 *fb = g_ram_fb;
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = (x + w) > g_scr_w ? g_scr_w : (x + w);
    int y1 = (y + h) > g_scr_h ? g_scr_h : (y + h);
    u32 sr = (rgb >> 16) & 0xFFu;
    u32 sg = (rgb >> 8) & 0xFFu;
    u32 sb = rgb & 0xFFu;
    u32 a = (u32)alpha;
    u32 ia = 255u - a;
    int yy, xx;
    if (!fb || x0 >= x1 || y0 >= y1) return;

    for (yy = y0; yy < y1; yy++) {
        u32 *row = fb + (yy * g_pitch_px) + x0;
        for (xx = 0; xx < (x1 - x0); xx++) {
            u32 d = row[xx];
            u32 dr = (d >> 16) & 0xFFu;
            u32 dg = (d >> 8) & 0xFFu;
            u32 db = d & 0xFFu;
            u32 rr = (sr * a + dr * ia) / 255u;
            u32 rg = (sg * a + dg * ia) / 255u;
            u32 rb = (sb * a + db * ia) / 255u;
            row[xx] = 0xFF000000u | (rr << 16) | (rg << 8) | rb;
        }
    }
}

void gfx_stroke_rect(int x, int y, int w, int h, int thickness, u32 argb)
{
    if (w <= 0 || h <= 0 || thickness <= 0) return;
    gfx_fill_rect(x, y, w, thickness, argb);
    gfx_fill_rect(x, y + h - thickness, w, thickness, argb);
    gfx_fill_rect(x, y, thickness, h, argb);
    gfx_fill_rect(x + w - thickness, y, thickness, h, argb);
}

void gfx_draw_progress_bar(int x, int y, int w, int h, float progress, u32 bg_col, u32 fill_col)
{
    int fw;
    if (progress < 0.0f) progress = 0.0f;
    if (progress > 1.0f) progress = 1.0f;
    gfx_fill_rect(x, y, w, h, bg_col);
    fw = (int)((float)w * progress);
    if (fw > 0) {
        gfx_fill_rect(x, y, fw, h, fill_col);
    }
}

static void draw_glyph(int x, int y, char ch, int scale, u32 argb)
{
    u32 *fb = g_ram_fb;
    int idx = ((unsigned char)ch >= 32 && (unsigned char)ch <= 126) ? ((int)(unsigned char)ch - 32) : ('?' - 32);
    const u8 *rows = g_font8x8[idx];
    int r, c, sy, sx;
    if (!fb || scale <= 0) return;

    for (r = 0; r < 8; r++) {
        u8 bits = rows[r];
        if (!bits) continue;
        for (c = 0; c < 8; c++) {
            if (bits & (0x80u >> c)) {
                int px = x + c * scale;
                int py = y + r * scale;
                for (sy = 0; sy < scale; sy++) {
                    for (sx = 0; sx < scale; sx++) {
                        put_px(fb, px + sx, py + sy, argb);
                    }
                }
            }
        }
    }
}

int gfx_text_width(const char *text, int scale)
{
    if (!text || scale <= 0) return 0;
    return (int)strlen(text) * (8 * scale + scale);
}

void gfx_draw_text(int x, int y, const char *text, int scale, u32 argb)
{
    int cur_x = x;
    int adv = 8 * scale + scale;
    const char *p;
    if (!text || scale <= 0) return;
    for (p = text; *p; p++) {
        if (*p != ' ') {
            draw_glyph(cur_x + 1, y + 1, *p, scale, 0xFF06080Eu);
            draw_glyph(cur_x, y, *p, scale, argb);
        }
        cur_x += adv;
    }
}

void gfx_draw_text_trunc(int x, int y, int max_w, const char *text, int scale, u32 argb)
{
    int adv;
    int max_chars;
    size_t tlen;
    char buf[256];
    if (!text || scale <= 0 || max_w <= 0) return;
    adv = 8 * scale + scale;
    max_chars = max_w / adv;
    if (max_chars <= 0) return;
    tlen = strlen(text);
    if ((int)tlen <= max_chars) {
        gfx_draw_text(x, y, text, scale, argb);
        return;
    }
    if (max_chars >= (int)sizeof(buf)) {
        max_chars = (int)sizeof(buf) - 1;
    }
    if (max_chars > 3) {
        memcpy(buf, text, (size_t)(max_chars - 3));
        buf[max_chars - 3] = '.';
        buf[max_chars - 2] = '.';
        buf[max_chars - 1] = '.';
        buf[max_chars] = '\0';
    } else {
        memcpy(buf, text, (size_t)max_chars);
        buf[max_chars] = '\0';
    }
    gfx_draw_text(x, y, buf, scale, argb);
}

int gfx_draw_text_wrapped(int x, int y, int max_w, int max_lines, const char *text, int scale, u32 argb)
{
    int adv;
    int max_chars;
    int line_h;
    int lines = 0;
    const char *p = text;
    if (!text || scale <= 0 || max_w <= 16 || max_lines <= 0) return 0;
    adv = 8 * scale + scale;
    max_chars = max_w / adv;
    if (max_chars <= 1) return 0;
    line_h = 8 * scale + (scale * 3);

    while (*p && lines < max_lines) {
        char line[256];
        int len = 0;
        int last_space = -1;
        const char *scan;
        while (*p == ' ') p++;
        if (!*p) break;

        scan = p;
        while (*scan && *scan != '\n' && len < max_chars && len < (int)sizeof(line) - 1) {
            if (*scan == ' ') last_space = len;
            line[len++] = *scan++;
        }
        if (*scan && *scan != '\n' && *scan != ' ' && last_space > (max_chars / 3)) {
            len = last_space;
            p += len + 1;
        } else {
            p += len;
            if (*p == '\n' || *p == ' ') p++;
        }
        line[len] = '\0';
        if (lines == max_lines - 1 && *p) {
            gfx_draw_text_trunc(x, y + lines * line_h, max_w, line, scale, argb);
        } else {
            gfx_draw_text(x, y + lines * line_h, line, scale, argb);
        }
        lines++;
    }
    return lines * line_h;
}

void gfx_blit_xrgb_scaled(
    const u32 *src,
    int src_w,
    int src_h,
    int dst_x,
    int dst_y,
    int dst_w,
    int dst_h
)
{
    u32 *fb = g_ram_fb;
    int x0, y0, x1, y1;
    u32 step_x_fp, step_y_fp;
    int yy;
    if (!fb || !src || src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0) {
        return;
    }

    x0 = dst_x < 0 ? 0 : dst_x;
    y0 = dst_y < 0 ? 0 : dst_y;
    x1 = (dst_x + dst_w) > g_scr_w ? g_scr_w : (dst_x + dst_w);
    y1 = (dst_y + dst_h) > g_scr_h ? g_scr_h : (dst_y + dst_h);
    if (x0 >= x1 || y0 >= y1) return;

    step_x_fp = ((u32)src_w << 16) / (u32)dst_w;
    step_y_fp = ((u32)src_h << 16) / (u32)dst_h;

    {
        u32 prev_sy = 0xFFFFFFFFu;
        u32 *prev_drow = NULL;
        for (yy = y0; yy < y1; yy++) {
            u32 sy = (((u32)(yy - dst_y) * step_y_fp) >> 16);
            u32 *drow = fb + (yy * g_pitch_px) + x0;
            int span = x1 - x0;
            if ((int)sy >= src_h) sy = (u32)(src_h - 1);
            /* reuse identical scaled scanline when upscaling (3x faster at 360p->1080p) */
            if (sy == prev_sy && prev_drow != NULL) {
                memcpy(drow, prev_drow, (size_t)span * 4u);
                continue;
            }
            {
                const u32 *srow = src + (sy * (u32)src_w);
                u32 sx_fp = (u32)(x0 - dst_x) * step_x_fp;
                int xx;
                for (xx = 0; xx < span; xx++) {
                    u32 sx = sx_fp >> 16;
                    if ((int)sx >= src_w) sx = (u32)(src_w - 1);
                    drow[xx] = srow[sx];
                    sx_fp += step_x_fp;
                }
            }
            prev_sy = sy;
            prev_drow = drow;
        }
    }
}

static void fill_circle(int cx, int cy, int r, u32 col)
{
    u32 *fb = g_ram_fb;
    int dy, dx;
    int r2 = r * r;
    if (!fb || r <= 0) return;
    for (dy = -r; dy <= r; dy++) {
        for (dx = -r; dx <= r; dx++) {
            if (dx * dx + dy * dy <= r2) {
                put_px(fb, cx + dx, cy + dy, col);
            }
        }
    }
}

static void draw_thick_line(int x0, int y0, int x1, int y1, int thick, u32 col)
{
    u32 *fb = g_ram_fb;
    int dx = abs(x1 - x0);
    int sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0);
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    int half = thick / 2;
    if (!fb) return;

    for (;;) {
        int oy, ox;
        for (oy = -half; oy <= half; oy++) {
            for (ox = -half; ox <= half; ox++) {
                put_px(fb, x0 + ox, y0 + oy, col);
            }
        }
        if (x0 == x1 && y0 == y1) break;
        {
            int e2 = 2 * err;
            if (e2 >= dy) { err += dy; x0 += sx; }
            if (e2 <= dx) { err += dx; y0 += sy; }
        }
    }
}

int gfx_draw_button_badge(int x, int y, int scale, button_id_e btn)
{
    u32 col = controls_button_badge_color(btn);
    int h = 11 * scale + 6;
    if (controls_button_is_round(btn)) {
        int r = h / 2;
        int cx = x + r;
        int cy = y + r;
        int s = r - (r / 3) - 1;
        fill_circle(cx, cy, r, 0xFF0A0E16u);
        fill_circle(cx, cy, r - 1, col);
        if (btn == btn_cross) {
            draw_thick_line(cx - s, cy - s, cx + s, cy + s, scale, 0xFFFFFFFFu);
            draw_thick_line(cx + s, cy - s, cx - s, cy + s, scale, 0xFFFFFFFFu);
        } else if (btn == btn_circle) {
            fill_circle(cx, cy, s + 1, 0xFFFFFFFFu);
            fill_circle(cx, cy, s - scale, col);
        } else if (btn == btn_triangle) {
            draw_thick_line(cx, cy - s, cx - s, cy + s, scale, 0xFFFFFFFFu);
            draw_thick_line(cx, cy - s, cx + s, cy + s, scale, 0xFFFFFFFFu);
            draw_thick_line(cx - s, cy + s, cx + s, cy + s, scale, 0xFFFFFFFFu);
        } else if (btn == btn_square) {
            gfx_stroke_rect(cx - s, cy - s, s * 2 + 1, s * 2 + 1, scale, 0xFFFFFFFFu);
        }
        return h;
    } else {
        const char *txt = controls_button_badge_text(btn);
        int tw = gfx_text_width(txt, scale);
        int pw = tw + (scale * 8);
        int ty = y + (h - 8 * scale) / 2;
        gfx_fill_rect(x, y, pw, h, 0xFF0A0E16u);
        gfx_fill_rect(x + 1, y + 1, pw - 2, h - 2, col);
        gfx_stroke_rect(x + 1, y + 1, pw - 2, h - 2, 1, 0xFF6A7E9Eu);
        gfx_draw_text(x + (pw - tw) / 2, ty, txt, scale, 0xFFF4F7FCu);
        return pw;
    }
}

void gfx_draw_context_footer(control_context_e ctx, int x, int y, int w, int h)
{
    int count = 0;
    const control_binding_t *tbl = controls_get_table(&count);
    int scale = (g_scr_h >= 900) ? 2 : 1;
    int badge_h = 11 * scale + 6;
    int by = y + (h - badge_h) / 2;
    int ty = y + (h - 8 * scale) / 2;
    int cur_x = x + 14;
    int i;

    gfx_blend_rect(x, y, w, h, 0x0C121Eu, 228);
    gfx_fill_rect(x, y, w, 2, 0xFF2D4668u);

    for (i = 0; i < count; i++) {
        int bw, lw;
        if (tbl[i].context != ctx || !tbl[i].show_in_footer) {
            continue;
        }
        lw = gfx_text_width(tbl[i].short_label, scale);
        if (cur_x + 36 + lw + 18 > x + w - 10) {
            break;
        }
        bw = gfx_draw_button_badge(cur_x, by, scale, tbl[i].button);
        cur_x += bw + (4 * scale);
        gfx_draw_text(cur_x, ty, tbl[i].short_label, scale, 0xFFDCE6F5u);
        cur_x += lw + (12 * scale);
    }
}
