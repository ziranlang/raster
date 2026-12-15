#ifndef ZIRAN_RASTER_GIF_H
#define ZIRAN_RASTER_GIF_H
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* GIF87a and GIF89a. The caller owns the consecutive, fully composited RGBA
 * canvases. No palette or compressed-data pointers escape the decoder. */
typedef struct ZrGifReader {
  const uint8_t *p;
  int left;
} ZrGifReader;

static inline const uint8_t *zr_gif_take(ZrGifReader *r, int n) {
  if (n < 0 || n > r->left) {
    return NULL;
  }
  const uint8_t *src = r->p;
  r->p += n;
  r->left -= n;
  return src;
}

static inline int zr_gif_byte(ZrGifReader *r) {
  const uint8_t *p = zr_gif_take(r, 1);
  return p ? p[0] : -1;
}

static inline int zr_gif_short(const uint8_t *p) {
  return p[0] + 256 * p[1];
}

static inline int zr_gif_skip(ZrGifReader *r) {
  int n;
  while ((n = zr_gif_byte(r)) > 0) {
    if (!zr_gif_take(r, n)) {
      return 0;
    }
  }
  return n == 0;
}

typedef struct ZrGifCodes {
  uint16_t parent[4096];
  uint8_t tail[4096], stack[4097];
} ZrGifCodes;

/* Codewords are little-endian bit strings and can cross sub-blocks. */
static inline int zr_gif_indices(ZrGifReader *r, ZrGifCodes *table, uint8_t *out,
                                 int count) {
  int min = zr_gif_byte(r);
  if (min < 2 || min > 8) {
    return 0;
  }
  int clear = 1 << min, end = clear + 1, bits = min + 1, next = end + 1, prev = -1;
  int remaining = 0, available = 0, used = 0, first = 0;
  unsigned word = 0;
  for (;;) {
    while (available < bits) {
      if (!remaining) {
        remaining = zr_gif_byte(r);
        if (remaining <= 0 || remaining > r->left) {
          return 0;
        }
      }
      word |= (unsigned)zr_gif_byte(r) << available;
      available += 8;
      remaining--;
    }
    int code = word & ((1 << bits) - 1);
    word >>= bits;
    available -= bits;
    if (code == end) {
      return used == count && zr_gif_take(r, remaining) && zr_gif_skip(r);
    }
    if (code == clear) {
      bits = min + 1;
      next = end + 1;
      prev = -1;
      continue;
    }
    if (code > next || (prev < 0 && code >= clear)) {
      return 0;
    }
    int i = code, depth = 0;
    if (code == next) {
      table->stack[depth++] = first;
      i = prev;
    }
    while (i >= clear) {
      if (i <= end || i >= next || depth >= 4096) {
        return 0;
      }
      table->stack[depth++] = table->tail[i];
      i = table->parent[i];
    }
    first = i;
    table->stack[depth++] = first;
    if (depth > count - used) {
      return 0;
    }
    while (depth) {
      out[used++] = table->stack[--depth];
    }
    if (prev >= 0 && next < 4096) {
      table->parent[next] = prev;
      table->tail[next] = first;
      next++;
      if (next == (1 << bits) && bits < 12) {
        bits++;
      }
    }
    prev = code;
  }
}

static inline uint8_t *zr_gif_read(const uint8_t *bytes, int size, int *width,
                                   int *height, int *frames, int first_only) {
  *width = 0;
  *height = 0;
  *frames = 0;
  if (!bytes || size < 13 ||
      (memcmp(bytes, "GIF87a", 6) && memcmp(bytes, "GIF89a", 6))) {
    return NULL;
  }
  int w = zr_gif_short(bytes + 6), h = zr_gif_short(bytes + 8);
  if (!w || !h || w > 2147483647 / 4 / h) {
    return NULL;
  }
  int stride = w * h * 4;
  ZrGifReader reader = {bytes + 13, size - 13};
  int colors = (bytes[10] & 128) ? 2 << (bytes[10] & 7) : 0;
  const uint8_t *global = zr_gif_take(&reader, colors * 3);
  if (!global) {
    return NULL;
  }
  uint8_t *canvas = calloc(stride, 1), *pixels = NULL, *indices = malloc(w * h),
          *before = NULL;
  ZrGifCodes *table = malloc(sizeof(ZrGifCodes));
  int count = 0, capacity = 0, transparent = -1, disposal = 0, finished = 0;
  while (canvas && table && indices && reader.left > 0) {
    int marker = zr_gif_byte(&reader);
    if (marker == 0x3b) {
      finished = 1;
      break;
    }
    if (marker == 0x21) {
      int label = zr_gif_byte(&reader);
      if (label == 0xf9) {
        if (zr_gif_byte(&reader) != 4) {
          break;
        }
        const uint8_t *control = zr_gif_take(&reader, 4);
        if (!control || zr_gif_byte(&reader) != 0) {
          break;
        }
        disposal = (control[0] >> 2) & 7;
        transparent = (control[0] & 1) ? control[3] : -1;
      } else if (!zr_gif_skip(&reader)) {
        break;
      }
      continue;
    }
    if (marker != 0x2c) {
      break;
    }
    const uint8_t *info = zr_gif_take(&reader, 9);
    if (!info) {
      break;
    }
    int x = zr_gif_short(info), y = zr_gif_short(info + 2), fw = zr_gif_short(info + 4),
        fh = zr_gif_short(info + 6);
    if (!fw || !fh || x + fw > w || y + fh > h) {
      break;
    }
    int local = (info[8] & 128) ? 2 << (info[8] & 7) : 0;
    const uint8_t *palette = local ? zr_gif_take(&reader, local * 3) : global;
    if (!palette || !(local || colors) ||
        !zr_gif_indices(&reader, table, indices, fw * fh)) {
      break;
    }
    if (count == capacity) {
      int limit = 2147483647 / stride;
      if (count >= limit) {
        break;
      }
      capacity = !count ? 1 : (count > limit / 2 ? limit : count * 2);
      uint8_t *next = realloc(pixels, capacity * stride);
      if (!next) {
        break;
      }
      pixels = next;
    }
    if (disposal == 3 && !first_only) {
      if (!before) {
        before = malloc(stride);
      }
      if (!before) {
        break;
      }
      memcpy(before, canvas, stride);
    }
    int interlaced = info[8] & 64, offset = 0, ok = 1;
    const int starts[] = {0, 4, 2, 1}, steps[] = {8, 8, 4, 2};
    for (int pass = 0; pass < (interlaced ? 4 : 1) && ok; pass++) {
      for (int line = starts[pass]; line < fh && ok;
           line += interlaced ? steps[pass] : 1) {
        uint8_t *row = canvas + 4 * ((y + line) * w + x);
        for (int col = 0; col < fw; col++) {
          int ix = indices[offset++];
          if (ix == transparent) {
            continue;
          }
          if (ix >= (local ? local : colors)) {
            ok = 0;
            break;
          }
          memcpy(row + 4 * col, palette + 3 * ix, 3);
          row[4 * col + 3] = 255;
        }
      }
    }
    if (!ok) {
      break;
    }
    memcpy(pixels + count * stride, canvas, stride);
    count++;
    if (first_only) {
      finished = 1;
      break;
    }
    if (disposal == 3) {
      memcpy(canvas, before, stride);
    } else if (disposal == 2) {
      for (int line = 0; line < fh; line++) {
        memset(canvas + 4 * ((y + line) * w + x), 0, 4 * fw);
      }
    }
    disposal = 0;
    transparent = -1;
  }
  free(table);
  free(canvas);
  free(indices);
  free(before);
  if (!finished || !count) {
    free(pixels);
    return NULL;
  }
  *frames = count;
  *width = w;
  *height = h;
  return pixels;
}

static inline uint8_t *zr_gif_decode(const uint8_t *bytes, int size, int *width,
                                     int *height, int *frames) {
  return zr_gif_read(bytes, size, width, height, frames, 0);
}

static inline uint8_t *zr_gif_first(const uint8_t *bytes, int size, int *width,
                                    int *height) {
  int frames;
  return zr_gif_read(bytes, size, width, height, &frames, 1);
}
#endif
