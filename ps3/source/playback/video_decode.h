/* baseline jpeg decoder using portlibs libjpeg into xrgb8888 pixel buffers */
#ifndef SPELUNKR_VIDEO_DECODE_H
#define SPELUNKR_VIDEO_DECODE_H

#include <ppu-types.h>
#include <stddef.h>

int video_decode_jpeg_into(
    const unsigned char *jpg_data,
    size_t jpg_len,
    u32 *dst_pixels,
    int max_w,
    int max_h,
    int *out_w,
    int *out_h
);

int video_decode_jpeg_alloc(
    const unsigned char *jpg_data,
    size_t jpg_len,
    u32 **out_pixels,
    int *out_w,
    int *out_h
);

#endif
