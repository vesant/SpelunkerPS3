/* libjpeg 8 memory-source baseline decoder with setjmp error recovery */
#include "video_decode.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include <jpeglib.h>

typedef struct {
    struct jpeg_error_mgr pub;
    jmp_buf escape_buf;
} safe_jpeg_err_t;

static void safe_jpeg_exit(j_common_ptr cinfo)
{
    safe_jpeg_err_t *myerr = (safe_jpeg_err_t *)cinfo->err;
    longjmp(myerr->escape_buf, 1);
}

static unsigned char *g_shared_row_buf = NULL;
static size_t g_shared_row_cap = 0;

int video_decode_jpeg_into(
    const unsigned char *jpg_data,
    size_t jpg_len,
    u32 *dst_pixels,
    int max_w,
    int max_h,
    int *out_w,
    int *out_h
)
{
    struct jpeg_decompress_struct cinfo;
    safe_jpeg_err_t jerr;
    unsigned char *row_buf = NULL;
    size_t need;
    int w;
    int h;

    if (!jpg_data || jpg_len < 4 || !dst_pixels || max_w <= 0 || max_h <= 0) {
        return 0;
    }
    if (jpg_data[0] != 0xFF || jpg_data[1] != 0xD8) {
        return 0;
    }

    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = safe_jpeg_exit;
    if (setjmp(jerr.escape_buf)) {
        jpeg_destroy_decompress(&cinfo);
        return 0;
    }

    jpeg_create_decompress(&cinfo);
    jpeg_mem_src(&cinfo, (unsigned char *)jpg_data, (unsigned long)jpg_len);
    if (jpeg_read_header(&cinfo, TRUE) != JPEG_HEADER_OK) {
        jpeg_destroy_decompress(&cinfo);
        return 0;
    }

    cinfo.out_color_space = JCS_RGB;
    cinfo.dct_method = JDCT_IFAST;
    cinfo.do_fancy_upsampling = FALSE;
    cinfo.do_block_smoothing = FALSE;
    jpeg_start_decompress(&cinfo);

    w = (int)cinfo.output_width;
    h = (int)cinfo.output_height;
    if (w <= 0 || h <= 0 || w > max_w || h > max_h || cinfo.output_components != 3) {
        jpeg_abort_decompress(&cinfo);
        jpeg_destroy_decompress(&cinfo);
        return 0;
    }

    /* reuse persistent row buffer to avoid per-frame malloc/free overhead on ppu */
    need = (size_t)w * 3u;
    if (need > g_shared_row_cap) {
        unsigned char *nb = (unsigned char *)realloc(g_shared_row_buf, need);
        if (!nb) {
            jpeg_abort_decompress(&cinfo);
            jpeg_destroy_decompress(&cinfo);
            return 0;
        }
        g_shared_row_buf = nb;
        g_shared_row_cap = need;
    }
    row_buf = g_shared_row_buf;

    while ((int)cinfo.output_scanline < h) {
        int y = (int)cinfo.output_scanline;
        JSAMPROW row_ptr[1];
        u32 *dst_row = dst_pixels + ((size_t)y * (size_t)w);
        const unsigned char *s = row_buf;
        int x;
        row_ptr[0] = (JSAMPROW)row_buf;
        if (jpeg_read_scanlines(&cinfo, row_ptr, 1) != 1) {
            break;
        }
        for (x = 0; x < w; x++) {
            dst_row[x] = 0xFF000000u | ((u32)s[0] << 16) | ((u32)s[1] << 8) | (u32)s[2];
            s += 3;
        }
    }

    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);

    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
    return 1;
}

int video_decode_jpeg_alloc(
    const unsigned char *jpg_data,
    size_t jpg_len,
    u32 **out_pixels,
    int *out_w,
    int *out_h
)
{
    struct jpeg_decompress_struct cinfo;
    safe_jpeg_err_t jerr;
    u32 *pixels = NULL;
    int w = 0;
    int h = 0;

    if (out_pixels) *out_pixels = NULL;
    if (!jpg_data || jpg_len < 4 || !out_pixels) {
        return 0;
    }

    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = safe_jpeg_exit;
    if (setjmp(jerr.escape_buf)) {
        jpeg_destroy_decompress(&cinfo);
        return 0;
    }

    jpeg_create_decompress(&cinfo);
    jpeg_mem_src(&cinfo, (unsigned char *)jpg_data, (unsigned long)jpg_len);
    if (jpeg_read_header(&cinfo, TRUE) != JPEG_HEADER_OK) {
        jpeg_destroy_decompress(&cinfo);
        return 0;
    }
    w = (int)cinfo.image_width;
    h = (int)cinfo.image_height;
    jpeg_destroy_decompress(&cinfo);

    if (w <= 0 || h <= 0 || w > 1280 || h > 720) {
        return 0;
    }

    pixels = (u32 *)malloc((size_t)w * (size_t)h * sizeof(u32));
    if (!pixels) {
        return 0;
    }
    if (!video_decode_jpeg_into(jpg_data, jpg_len, pixels, w, h, out_w, out_h)) {
        free(pixels);
        return 0;
    }
    *out_pixels = pixels;
    return 1;
}
