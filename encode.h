#ifndef ZIRAN_RASTER_ENCODE_H
#define ZIRAN_RASTER_ENCODE_H
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if !defined(ZR_PORTABLE) && !defined(__ANDROID__) && !defined(_WIN32)
#include <setjmp.h>
#include <jpeglib.h>
#endif
/* The PNG encoder accepts the caller's RFC1950 compressor and CRC function. */
typedef uint8_t *(*ZrCompress)(const uint8_t *, size_t, size_t *);
typedef uint32_t (*ZrCrc)(uint32_t, const uint8_t *, size_t);

static inline void zr_be32(uint8_t *p, unsigned word) {
  p[0] = word >> 24;
  p[1] = word >> 16;
  p[2] = word >> 8;
  p[3] = word;
}

static inline void zr_le32(uint8_t *p, unsigned word) {
  p[0] = word;
  p[1] = word >> 8;
  p[2] = word >> 16;
  p[3] = word >> 24;
}

static inline uint8_t *zr_chunk(uint8_t *p, const char *name, const uint8_t *data,
                                size_t size, ZrCrc crc) {
  zr_be32(p, size);
  memcpy(p + 4, name, 4);
  if (size) {
    memcpy(p + 8, data, size);
  }
  zr_be32(p + 8 + size, crc(0, p + 4, size + 4));
  return p + 12 + size;
}

/* RGBA components are native-endian in memory and big-endian in PNG. */
static inline uint8_t *zr_png_depth(const uint8_t *pixels, unsigned w, unsigned h,
                                    unsigned depth, ZrCompress compress, ZrCrc crc,
                                    size_t *size) {
  if (depth != 8 && depth != 16) {
    return NULL;
  }
  size_t pixel_size = depth / 2;
  if (!h || !w || w > (SIZE_MAX / h - 1) / pixel_size) {
    return NULL;
  }
  size_t row = (size_t)w * pixel_size, raw = (row + 1) * h;
  uint8_t *scan = malloc(raw);
  if (!scan) {
    return NULL;
  }
  for (unsigned y = 0; y < h; y++) {
    uint8_t *dest = scan + y * (row + 1);
    dest[0] = 0;
    const uint8_t *source = pixels + y * row;
    if (depth == 8) {
      memcpy(dest + 1, source, row);
    } else {
      for (size_t x = 0; x < row; x += 2) {
        uint16_t channel;
        memcpy(&channel, source + x, sizeof channel);
        dest[x + 1] = channel >> 8;
        dest[x + 2] = channel;
      }
    }
  }
  size_t n = 0;
  uint8_t *z = compress(scan, raw, &n);
  free(scan);
  if (!z || n > UINT32_MAX - 57) {
    free(z);
    return NULL;
  }
  uint8_t header[13] = {0, 0, 0, 0, 0, 0, 0, 0, (uint8_t)depth, 6, 0, 0, 0};
  zr_be32(header, w);
  zr_be32(header + 4, h);
  uint8_t *out = malloc(57 + n);
  if (out) {
    memcpy(out, "\x89PNG\r\n\x1a\n", 8);
    uint8_t *cursor = zr_chunk(out + 8, "IHDR", header, 13, crc);
    cursor = zr_chunk(cursor, "IDAT", z, n, crc);
    *size = zr_chunk(cursor, "IEND", NULL, 0, crc) - out;
  }
  free(z);
  return out;
}

static inline uint8_t *zr_png(const uint8_t *pixels, unsigned w, unsigned h,
                              ZrCompress compress, ZrCrc crc, size_t *size) {
  return zr_png_depth(pixels, w, h, 8, compress, crc, size);
}

static inline uint8_t *zr_bgra(const uint8_t *pixels, unsigned w, unsigned h, int bmp,
                               size_t *size) {
  if (!w || !h || w > 65535 || h > 65535 || w > (UINT32_MAX - 54) / 4 / h) {
    return NULL;
  }
  size_t header = bmp ? 54 : 18;
  *size = header + (size_t)w * h * 4;
  uint8_t *out = calloc(*size, 1);
  if (!out) {
    return NULL;
  }
  if (bmp) {
    memcpy(out, "BM", 2);
    zr_le32(out + 2, *size);
    out[10] = 54;
    out[14] = 40;
    zr_le32(out + 18, w);
    zr_le32(out + 22, h);
    out[26] = 1;
    out[28] = 32;
    zr_le32(out + 34, *size - 54);
  } else {
    out[2] = 2;
    zr_le32(out + 12, w | (h << 16));
    out[16] = 32;
    out[17] = 40;
  }
  for (unsigned row = 0; row < h; row++) {
    uint8_t *target = out + header + (size_t)(bmp ? h - row - 1 : row) * w * 4;
    size_t count = w;
#if defined(__x86_64__) && defined(__SSE2__) && !defined(ZR_PORTABLE)
    /* Swizzle four RGBA pixels per iteration. SSE2 is part of the x86-64 ABI. */
    const uint32_t mask[4] = {0x00ff00ff, 0x00ff00ff, 0x00ff00ff, 0x00ff00ff};
    for (; count >= 4; count -= 4, pixels += 16, target += 16) {
      __asm__ volatile("movdqu (%0), %%xmm0\n\t"
                       "movdqu (%2), %%xmm1\n\t"
                       "movdqa %%xmm0, %%xmm2\n\t"
                       "pand %%xmm1, %%xmm2\n\t"
                       "pandn %%xmm0, %%xmm1\n\t"
                       "pshuflw $177, %%xmm2, %%xmm2\n\t"
                       "pshufhw $177, %%xmm2, %%xmm2\n\t"
                       "por %%xmm2, %%xmm1\n\t"
                       "movdqu %%xmm1, (%1)" ::"r"(pixels),
                       "r"(target), "r"(mask)
                       : "xmm0", "xmm1", "xmm2", "memory");
    }
#endif
    while (count--) {
      target[0] = pixels[2];
      target[1] = pixels[1];
      target[2] = pixels[0];
      target[3] = pixels[3];
      target += 4;
      pixels += 4;
    }
  }
  return out;
}
#if !defined(ZR_PORTABLE) && !defined(__ANDROID__) && !defined(_WIN32)
typedef struct {
  struct jpeg_error_mgr errors;
  jmp_buf jump;
  unsigned char *out, *row;
  struct jpeg_compress_struct codec;
} ZrJpeg;

static inline void zr_jpeg_fail(j_common_ptr info) {
  longjmp(((ZrJpeg *)info->err)->jump, 1);
}

static inline uint8_t *zr_jpeg(const uint8_t *rgba, unsigned w, unsigned h,
                               size_t *size) {
  ZrJpeg *job = calloc(1, sizeof *job);
  if (!job) {
    return NULL;
  }
  struct jpeg_compress_struct *c = &job->codec;
  c->err = jpeg_std_error(&job->errors);
  job->errors.error_exit = zr_jpeg_fail;
  if (setjmp(job->jump)) {
    jpeg_destroy_compress(c);
    free(job->row);
    free(job->out);
    free(job);
    return NULL;
  }
  jpeg_create_compress(c);
  unsigned long n = 0;
  jpeg_mem_dest(c, &job->out, &n);
  c->image_width = w;
  c->image_height = h;
  c->input_components = 3;
  c->in_color_space = JCS_RGB;
  jpeg_set_defaults(c);
  jpeg_set_quality(c, 92, TRUE);
  jpeg_start_compress(c, TRUE);
  job->row = malloc((size_t)w * 3);
  if (!job->row) {
    longjmp(job->jump, 1);
  }
  while (c->next_scanline < h) {
    for (unsigned x = 0; x < w; x++, rgba += 4) {
      memcpy(job->row + x * 3, rgba, 3);
    }
    jpeg_write_scanlines(c, &job->row, 1);
  }
  jpeg_finish_compress(c);
  jpeg_destroy_compress(c);
  uint8_t *out = job->out;
  free(job->row);
  free(job);
  *size = n;
  return out;
}
#endif
#endif
