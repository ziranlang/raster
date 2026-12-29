/* Decode a still WebP image into interleaved 8-bit pixels. */
#ifndef ZIRAN_RASTER_WEBP_READ_H
#define ZIRAN_RASTER_WEBP_READ_H
#include "webp_lossless.h"
#include "webp_lossy.h"

typedef struct {
  uint8_t *pixels;
  ptrdiff_t stride;
  ZrwLayout layout;
  uint32_t width;
  const uint8_t *alpha; /* a plane, or NULL for an opaque image */
} ZrwOutput;

/* Undo the prediction of one alpha line; `above` is NULL for the first. */
static void zrw_undo_alpha(int filter, const uint8_t *above, uint8_t *line,
                           uint32_t width) {
  if (!filter) {
    return;
  }
  if (!above || filter == 1) {
    uint8_t left = above ? above[0] : 0;
    for (uint32_t x = 0; x < width; x++) {
      left = line[x] += left;
    }
    return;
  }
  uint8_t left = above[0], corner = above[0];
  for (uint32_t x = 0; x < width; x++) {
    line[x] += filter == 2 ? above[x] : zrw_pixel(left + above[x] - corner);
    left = line[x];
    corner = above[x];
  }
}

static uint8_t *zrw_read_alpha(ZrwData d, uint32_t width, uint32_t height) {
  size_t size = (size_t)width * height;
  /* Compression, filter, a hint about quantized levels, two reserved bits. */
  if (d.size < 2 || (d.bytes[0] & 3) > 1 || (d.bytes[0] >> 4 & 3) > 1 ||
      d.bytes[0] >> 6) {
    return 0;
  }
  int filter = d.bytes[0] >> 2 & 3, packed = d.bytes[0] & 1, ok = 1;
  if (!packed && d.size - 1 < size) {
    return 0;
  }
  uint8_t *out = malloc(size);
  ZrwLossless z = {0};
  uint32_t *line = 0;
  if (packed) {
    zrw_open_bits(&z.in, d.bytes + 1, d.size - 1);
    line = malloc((size_t)width * sizeof *line);
    ok = out && line && zrw_open_lossless(&z, width, height, 1);
  } else if (out) {
    memcpy(out, d.bytes + 1, size);
  }
  for (uint32_t y = 0; ok && out && y < height; y++) {
    uint8_t *row = out + (size_t)y * width;
    if (packed) {
      zrw_lossless_row(&z, y, line);
      for (uint32_t x = 0; x < width; x++) {
        row[x] = line[x] >> 8;
      }
    }
    zrw_undo_alpha(filter, y ? row - width : 0, row, width);
  }
  zrw_close_lossless(&z);
  free(line);
  if (ok) {
    return out;
  }
  free(out);
  return 0;
}

static void zrw_store_row(void *owner, uint32_t y, const uint8_t *rgb) {
  const ZrwOutput *o = owner;
  ZrwLayout l = o->layout;
  uint8_t *p = o->pixels + (ptrdiff_t)y * o->stride;
  const uint8_t *alpha = o->alpha ? o->alpha + (size_t)y * o->width : 0;
  for (uint32_t x = 0; x < o->width; x++, p += l.step, rgb += 3) {
    p[l.r] = rgb[0];
    p[l.g] = rgb[1];
    p[l.b] = rgb[2];
    if (l.a < l.step) {
      p[l.a] = alpha ? alpha[x] : 255;
    }
  }
}

static ZrwStatus zrw_decode_lossy(const ZrwImage *image, ZrwOutput *o,
                                  uint32_t height) {
  ZrwLossy *z = malloc(sizeof *z);
  uint8_t *alpha = 0;
  if (!z) {
    return ZRW_OUT_OF_MEMORY;
  }
  ZrwStatus status = zrw_open_lossy(z, image->image.bytes, image->image.size);
  if (!status && image->alpha.bytes &&
      !(alpha = zrw_read_alpha(image->alpha, o->width, height))) {
    status = ZRW_BAD_BITSTREAM;
  }
  o->alpha = alpha;
  if (!status) {
    status = zrw_lossy_rows(z, zrw_store_row, o);
  }
  o->alpha = 0;
  free(alpha);
  zrw_close_lossy(z);
  free(z);
  return status;
}

static ZrwStatus zrw_decode_lossless(const ZrwImage *image, const ZrwOutput *o,
                                     uint32_t height) {
  ZrwLossless z = {0};
  ZrwLayout l = o->layout;
  uint32_t *line = malloc((size_t)o->width * sizeof *line);
  zrw_open_bits(&z.in, image->image.bytes, image->image.size);
  zrw_advance(&z.in, 40);
  int ok = line && zrw_open_lossless(&z, o->width, height, 0);
  for (uint32_t y = 0; ok && y < height; y++) {
    uint8_t *p = o->pixels + (ptrdiff_t)y * o->stride;
    zrw_lossless_row(&z, y, line);
    for (uint32_t x = 0; x < o->width; x++, p += l.step) {
      p[l.r] = line[x] >> 16;
      p[l.g] = line[x] >> 8;
      p[l.b] = line[x];
      if (l.a < l.step) {
        p[l.a] = line[x] >> 24;
      }
    }
  }
  zrw_close_lossless(&z);
  free(line);
  return ok ? ZRW_OK : ZRW_BAD_BITSTREAM;
}

/* Decode into `size` bytes at `pixels`. The rows are `stride` bytes apart. */
static ZrwStatus zrw_decode(ZrwData d, uint8_t *pixels, size_t size, int stride,
                            ZrwLayout layout) {
  ZrwFeatures f;
  ZrwImage image;
  ZrwStatus status = zrw_parse(d, &f, &image);
  if (status) {
    return status;
  }
  uint64_t row = (uint64_t)f.width * layout.step;
  uint64_t line = stride < 0 ? -(int64_t)stride : stride;
  if (!pixels || line < row || line * (f.height - 1) + row > size) {
    return ZRW_INVALID_PARAM;
  }
  ZrwOutput o = {pixels, stride, layout, f.width, 0};
  return image.lossless ? zrw_decode_lossless(&image, &o, f.height)
                        : zrw_decode_lossy(&image, &o, f.height);
}
#endif
