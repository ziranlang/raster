/* WebP container headers, shared by the decoder, the demuxer and the muxer.
 * The formats are RFC 9649 (WebP) and RFC 6386 (VP8). */
#ifndef ZIRAN_RASTER_WEBP_CORE_H
#define ZIRAN_RASTER_WEBP_CORE_H
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  const uint8_t *bytes;
  size_t size;
} ZrwData;

typedef enum {
  ZRW_OK = 0,
  ZRW_OUT_OF_MEMORY,
  ZRW_INVALID_PARAM,
  ZRW_BAD_BITSTREAM,
  ZRW_UNSUPPORTED,
  ZRW_SUSPENDED,
  ZRW_USER_ABORT,
  ZRW_NOT_ENOUGH_DATA
} ZrwStatus;

enum {
  ZRW_ANIMATION = 0x02,
  ZRW_XMP = 0x04,
  ZRW_EXIF = 0x08,
  ZRW_ALPHA = 0x10,
  ZRW_ICC = 0x20,
  ZRW_ALL_FLAGS = 0x3e
};

#define ZRW_TAG(a, b, c, d)                                                            \
  ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)
#define ZRW_MAX_PAYLOAD (0xffffffffu - 8 - 1)

typedef struct {
  int width, height, has_alpha, has_animation, format;
} ZrwFeatures;

/* Where the compressed image is, for the decoder. */
typedef struct {
  ZrwData image, alpha;
  int lossless;
} ZrwImage;

/* Where the channels go. An `a` equal to `step` means there is no alpha. */
typedef struct {
  uint8_t step, r, g, b, a;
} ZrwLayout;

static inline uint32_t zrw_u16(const uint8_t *p) {
  return p[0] | p[1] << 8;
}

static inline uint32_t zrw_u24(const uint8_t *p) {
  return zrw_u16(p) | (uint32_t)p[2] << 16;
}

static inline uint32_t zrw_u32(const uint8_t *p) {
  return zrw_u24(p) | (uint32_t)p[3] << 24;
}

static inline void zrw_put24(uint8_t *p, uint32_t v) {
  p[0] = v;
  p[1] = v >> 8;
  p[2] = v >> 16;
}

static inline void zrw_put32(uint8_t *p, uint32_t v) {
  zrw_put24(p, v);
  p[3] = v >> 24;
}

/* No WebP image or canvas may reach 2^32 pixels. */
static inline int zrw_too_large(uint32_t width, uint32_t height) {
  return (uint64_t)width * height >= 0xffffffffu;
}

static inline int zrw_is_lossless(const uint8_t *p, size_t n) {
  return n >= 5 && p[0] == 0x2f && !(p[4] >> 5);
}

static inline int zrw_lossless_info(const uint8_t *p, size_t n, int *width, int *height,
                                    int *alpha) {
  if (!zrw_is_lossless(p, n)) {
    return 0;
  }
  uint32_t v = zrw_u32(p + 1);
  *width = (v & 0x3fff) + 1;
  *height = (v >> 14 & 0x3fff) + 1;
  *alpha = v >> 28 & 1;
  return 1;
}

static inline int zrw_lossy_info(const uint8_t *p, size_t n, size_t chunk, int *width,
                                 int *height) {
  if (n < 10 || p[3] != 0x9d || p[4] != 0x01 || p[5] != 0x2a) {
    return 0;
  }
  uint32_t v = zrw_u24(p);
  /* A shown key frame of a known profile, with a first partition that fits. */
  if ((v & 1) || (v >> 1 & 7) > 3 || !(v >> 4 & 1) || v >> 5 >= chunk) {
    return 0;
  }
  *width = zrw_u16(p + 6) & 0x3fff;
  *height = zrw_u16(p + 8) & 0x3fff;
  return *width && *height;
}

/* Skip the chunks before the image and remember the alpha plane. */
static inline ZrwStatus zrw_skip_chunks(ZrwData *d, size_t riff, ZrwData *alpha) {
  uint32_t total = 4 + 8 + 10;
  for (;;) {
    if (d->size < 8) {
      return ZRW_NOT_ENOUGH_DATA;
    }
    uint32_t size = zrw_u32(d->bytes + 4);
    if (size > ZRW_MAX_PAYLOAD) {
      return ZRW_BAD_BITSTREAM;
    }
    uint32_t disk = (8 + size + 1) & ~1u;
    total += disk;
    if (riff && total > riff) {
      return ZRW_BAD_BITSTREAM;
    }
    if (!memcmp(d->bytes, "VP8 ", 4) || !memcmp(d->bytes, "VP8L", 4)) {
      return ZRW_OK;
    }
    if (d->size < disk) {
      return ZRW_NOT_ENOUGH_DATA;
    }
    if (!memcmp(d->bytes, "ALPH", 4)) {
      *alpha = (ZrwData){d->bytes + 8, size};
    }
    d->bytes += disk;
    d->size -= disk;
  }
}

/* Read the headers. With `image` the file must be complete and still. */
static inline ZrwStatus zrw_parse(ZrwData d, ZrwFeatures *f, ZrwImage *image) {
  memset(f, 0, sizeof *f);
  if (!d.bytes || d.size < 12) {
    return ZRW_NOT_ENOUGH_DATA;
  }
  size_t riff = 0;
  if (!memcmp(d.bytes, "RIFF", 4)) {
    riff = zrw_u32(d.bytes + 4);
    if (memcmp(d.bytes + 8, "WEBP", 4) || riff < 12 || riff > ZRW_MAX_PAYLOAD) {
      return ZRW_BAD_BITSTREAM;
    }
    if (image && riff > d.size - 8) {
      return ZRW_NOT_ENOUGH_DATA;
    }
    d.bytes += 12;
    d.size -= 12;
  }
  if (d.size < 8) {
    return ZRW_NOT_ENOUGH_DATA;
  }
  int extended = !memcmp(d.bytes, "VP8X", 4);
  if (extended) {
    if (zrw_u32(d.bytes + 4) != 10) {
      return ZRW_BAD_BITSTREAM;
    }
    if (d.size < 18) {
      return ZRW_NOT_ENOUGH_DATA;
    }
    uint32_t flags = d.bytes[8];
    f->width = 1 + zrw_u24(d.bytes + 12);
    f->height = 1 + zrw_u24(d.bytes + 15);
    if (zrw_too_large(f->width, f->height) || !riff) {
      return ZRW_BAD_BITSTREAM;
    }
    f->has_alpha = !!(flags & ZRW_ALPHA);
    f->has_animation = !!(flags & ZRW_ANIMATION);
    d.bytes += 18;
    d.size -= 18;
    if (f->has_animation) {
      return image ? ZRW_UNSUPPORTED : ZRW_OK;
    }
  }
  ZrwData alpha = {0};
  /* An extended header alone is enough to answer a question about features. */
  ZrwStatus partial = extended && !image ? ZRW_OK : ZRW_NOT_ENOUGH_DATA;
  if (d.size < 4) {
    return partial;
  }
  if (extended || (!riff && !memcmp(d.bytes, "ALPH", 4))) {
    ZrwStatus status = zrw_skip_chunks(&d, riff, &alpha);
    if (alpha.bytes) {
      f->has_alpha = 1;
    }
    if (status) {
      return status == ZRW_NOT_ENOUGH_DATA ? partial : status;
    }
  }
  if (d.size < 8) {
    return partial;
  }
  size_t chunk = d.size;
  int lossless = !memcmp(d.bytes, "VP8L", 4);
  if (lossless || !memcmp(d.bytes, "VP8 ", 4)) {
    chunk = zrw_u32(d.bytes + 4);
    if (riff >= 12 && chunk > riff - 12) {
      return ZRW_BAD_BITSTREAM;
    }
    if (image && chunk > d.size - 8) {
      return ZRW_NOT_ENOUGH_DATA;
    }
    d.bytes += 8;
    d.size -= 8;
  } else {
    lossless = zrw_is_lossless(d.bytes, d.size);
  }
  if (chunk > ZRW_MAX_PAYLOAD) {
    return ZRW_BAD_BITSTREAM;
  }
  f->format = lossless ? 2 : 1;
  if (d.size < (lossless ? 5 : 10)) {
    return partial;
  }
  int width, height, has_alpha = f->has_alpha;
  if (lossless ? !zrw_lossless_info(d.bytes, d.size, &width, &height, &has_alpha)
               : !zrw_lossy_info(d.bytes, d.size, chunk, &width, &height)) {
    return ZRW_BAD_BITSTREAM;
  }
  if (extended && (width != f->width || height != f->height)) {
    return ZRW_BAD_BITSTREAM;
  }
  f->width = width;
  f->height = height;
  f->has_alpha = has_alpha || alpha.bytes;
  if (image) {
    *image = (ZrwImage){d, alpha, lossless};
  }
  return ZRW_OK;
}
#endif
