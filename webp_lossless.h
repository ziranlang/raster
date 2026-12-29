/* The VP8L reader. `zrw_open_lossless` decodes the entropy-coded pixels and
 * `zrw_lossless_row` undoes the transforms, one row after another. */
#ifndef ZIRAN_RASTER_WEBP_LOSSLESS_H
#define ZIRAN_RASTER_WEBP_LOSSLESS_H
#include "webp_core.h"

/* Bits come least significant first. libwebp reads through a window of the
 * last eight bytes, and a file that ends early can be accepted or refused by
 * what it finds there, so `zrw_peek` and `zrw_stop` follow that window. */
typedef struct {
  const uint8_t *bytes;
  size_t size, limit, at;
  uint32_t bit;
  int ended;
} ZrwBits;

/* A canonical prefix code. `root` answers codes of up to eight bits with
 * symbol | length << 12; longer codes continue with the counts. */
typedef struct {
  uint16_t root[256], count[16];
  uint16_t *symbols;
} ZrwCode;

#define ZRW_LONG_CODE 0xf000

enum { ZRW_GREEN, ZRW_RED, ZRW_BLUE, ZRW_OPACITY, ZRW_DISTANCE, ZRW_CODES };

typedef struct {
  ZrwCode *codes; /* ZRW_CODES per group */
  uint16_t *symbols;
  uint32_t *map; /* the group of every tile, or NULL for a single group */
  uint32_t groups, columns;
  int tile_bits, cache_bits;
} ZrwGroups;

enum { ZRW_PREDICT, ZRW_CROSS_COLOR, ZRW_SUBTRACT_GREEN, ZRW_PALETTE };

typedef struct {
  int type, bits;
  uint32_t width;
  uint32_t *data, *above;
} ZrwTransform;

typedef struct {
  ZrwBits in;
  uint32_t width, height, packed; /* `packed` is the width as stored */
  ZrwTransform transform[4];
  int transforms, seen;
  uint32_t *pixels;
} ZrwLossless;

/* Offsets of the 120 short distance codes: 8 - x in the low half byte. */
static const uint8_t zrw_near[120] = {
    0x18, 0x07, 0x17, 0x19, 0x28, 0x06, 0x27, 0x29, 0x16, 0x1a, 0x26, 0x2a, 0x38, 0x05,
    0x37, 0x39, 0x15, 0x1b, 0x36, 0x3a, 0x25, 0x2b, 0x48, 0x04, 0x47, 0x49, 0x14, 0x1c,
    0x35, 0x3b, 0x46, 0x4a, 0x24, 0x2c, 0x58, 0x45, 0x4b, 0x34, 0x3c, 0x03, 0x57, 0x59,
    0x13, 0x1d, 0x56, 0x5a, 0x23, 0x2d, 0x44, 0x4c, 0x55, 0x5b, 0x33, 0x3d, 0x68, 0x02,
    0x67, 0x69, 0x12, 0x1e, 0x66, 0x6a, 0x22, 0x2e, 0x54, 0x5c, 0x43, 0x4d, 0x65, 0x6b,
    0x32, 0x3e, 0x78, 0x01, 0x77, 0x79, 0x53, 0x5d, 0x11, 0x1f, 0x64, 0x6c, 0x42, 0x4e,
    0x76, 0x7a, 0x21, 0x2f, 0x75, 0x7b, 0x31, 0x3f, 0x63, 0x6d, 0x52, 0x5e, 0x00, 0x74,
    0x7c, 0x41, 0x4f, 0x10, 0x20, 0x62, 0x6e, 0x30, 0x73, 0x7d, 0x51, 0x5f, 0x40, 0x72,
    0x7e, 0x61, 0x6f, 0x50, 0x71, 0x7f, 0x60, 0x70};

static const uint8_t zrw_length_order[19] = {17, 18, 0, 1,  2,  3,  4,  5,  16, 6,
                                             7,  8,  9, 10, 11, 12, 13, 14, 15};

static inline void zrw_open_bits(ZrwBits *in, const uint8_t *p, size_t n) {
  *in = (ZrwBits){.bytes = p, .size = n, .limit = n > 8 ? n : 8};
}

static inline int zrw_past(const ZrwBits *in) {
  return in->ended || in->at > in->limit || (in->at == in->limit && in->bit);
}

static inline void zrw_stop(ZrwBits *in) {
  in->ended = 1;
  in->at = in->limit - 8;
  in->bit = 0;
}

static inline void zrw_advance(ZrwBits *in, uint32_t n) {
  n += in->bit;
  in->at += n >> 3;
  in->bit = n & 7;
}

/* At least 24 bits; zeros follow the last byte. */
static inline uint32_t zrw_peek(const ZrwBits *in) {
  size_t at = in->at;
  if (at + 4 <= in->size) {
    return zrw_u32(in->bytes + at) >> in->bit;
  }
  if (at >= in->limit) {
    at = in->limit - 8 + ((at - in->limit) & 7);
  }
  uint32_t v = 0;
  for (uint32_t k = 0; k < 4 && at + k < in->size; k++) {
    v |= (uint32_t)in->bytes[at + k] << 8 * k;
  }
  return v >> in->bit;
}

static inline uint32_t zrw_bits(ZrwBits *in, uint32_t n) {
  uint32_t v = 0;
  if (!in->ended) {
    v = zrw_peek(in) & ((1u << n) - 1);
    zrw_advance(in, n);
  }
  if (zrw_past(in)) {
    zrw_stop(in);
  }
  return v;
}

/* Returns 0 unless the lengths make a complete code or name one symbol. */
static int zrw_build_code(ZrwCode *c, const uint8_t *lengths, uint32_t size) {
  uint16_t start[16];
  uint32_t used = 0;
  int32_t left = 1;
  memset(c->count, 0, sizeof c->count);
  for (uint32_t k = 0; k < size; k++) {
    c->count[lengths[k]]++;
  }
  c->count[0] = 0;
  start[0] = 0;
  for (int k = 1; k < 16; k++) {
    start[k] = used;
    used += c->count[k];
    left = left * 2 - c->count[k];
    if (left < 0) {
      return 0;
    }
  }
  if (!used || (left && used != 1)) {
    return 0;
  }
  for (uint32_t k = 0; k < size; k++) {
    if (lengths[k]) {
      c->symbols[start[lengths[k]]++] = k;
    }
  }
  if (used == 1) {
    for (int k = 0; k < 256; k++) {
      c->root[k] = c->symbols[0];
    }
    return 1;
  }
  uint32_t code = 0, at = 0;
  for (uint32_t length = 1; length <= 8; length++, code <<= 1) {
    for (uint32_t k = c->count[length]; k; k--, code++) {
      uint32_t key = 0;
      for (uint32_t b = 0; b < length; b++) {
        key |= (code >> b & 1) << (length - 1 - b);
      }
      uint16_t entry = c->symbols[at++] | length << 12;
      for (; key < 256; key += 1u << length) {
        c->root[key] = entry;
      }
    }
  }
  /* The longer codes own the prefixes that no short code took. */
  for (code >>= 1; code < 256; code++) {
    uint32_t key = 0;
    for (uint32_t b = 0; b < 8; b++) {
      key |= (code >> b & 1) << (7 - b);
    }
    c->root[key] = ZRW_LONG_CODE;
  }
  return 1;
}

static uint32_t zrw_long_symbol(ZrwBits *in, const ZrwCode *c, uint32_t v) {
  uint32_t code = 0, first = 0, index = 0;
  /* The window can end between the first eight bits and the others. */
  ZrwBits rest = *in;
  zrw_advance(&rest, 8);
  v = (v & 255) | zrw_peek(&rest) << 8;
  for (uint32_t length = 1; length < 16; length++) {
    code = code << 1 | (v & 1);
    v >>= 1;
    first <<= 1;
    if (code - first < c->count[length]) {
      zrw_advance(in, length);
      return c->symbols[index + code - first];
    }
    first += c->count[length];
    index += c->count[length];
  }
  return 0;
}

static inline uint32_t zrw_symbol(ZrwBits *in, const ZrwCode *c) {
  uint32_t v = zrw_peek(in), entry = c->root[v & 255];
  if (entry >= ZRW_LONG_CODE) {
    return zrw_long_symbol(in, c, v);
  }
  zrw_advance(in, entry >> 12);
  return entry & 0xfff;
}

static inline uint32_t zrw_alphabet(int code, int cache_bits) {
  return code == ZRW_GREEN      ? 280u + (cache_bits ? 1u << cache_bits : 0)
         : code == ZRW_DISTANCE ? 40u
                                : 256u;
}

static int zrw_read_lengths(ZrwBits *in, uint8_t *lengths, uint32_t size) {
  uint8_t first[19] = {0};
  uint16_t symbols[19];
  ZrwCode c = {.symbols = symbols};
  uint32_t n = zrw_bits(in, 4) + 4, left = size, previous = 8;
  for (uint32_t k = 0; k < n; k++) {
    first[zrw_length_order[k]] = zrw_bits(in, 3);
  }
  if (!zrw_build_code(&c, first, 19)) {
    return 0;
  }
  if (zrw_bits(in, 1)) {
    left = 2 + 2 * zrw_bits(in, 3);
    left = 2 + zrw_bits(in, left);
    if (left > size) {
      return 0;
    }
  }
  for (uint32_t k = 0; k < size && left; left--) {
    if (zrw_past(in)) {
      zrw_stop(in);
    }
    uint32_t v = zrw_symbol(in, &c);
    if (v < 16) {
      lengths[k++] = v;
      if (v) {
        previous = v;
      }
      continue;
    }
    uint32_t repeat = v == 16   ? 3 + zrw_bits(in, 2)
                      : v == 17 ? 3 + zrw_bits(in, 3)
                                : 11 + zrw_bits(in, 7);
    if (repeat > size - k) {
      return 0;
    }
    memset(lengths + k, v == 16 ? previous : 0, repeat);
    k += repeat;
  }
  return 1;
}

static int zrw_read_code(ZrwBits *in, ZrwCode *c, uint8_t *lengths, uint32_t size) {
  memset(lengths, 0, size);
  if (zrw_bits(in, 1)) {
    /* One or two symbols. Those outside the alphabet do not count. */
    uint32_t two = zrw_bits(in, 1), wide = zrw_bits(in, 1);
    for (uint32_t k = 0; k <= two; k++) {
      uint32_t symbol = zrw_bits(in, k || wide ? 8 : 1);
      if (symbol < size) {
        lengths[symbol] = 1;
      }
    }
  } else if (!zrw_read_lengths(in, lengths, size)) {
    return 0;
  }
  return !in->ended && zrw_build_code(c, lengths, size);
}

static void zrw_free_groups(ZrwGroups *g) {
  free(g->codes);
  free(g->symbols);
  free(g->map);
  *g = (ZrwGroups){0};
}

static uint32_t *zrw_sub_image(ZrwBits *in, uint32_t width, uint32_t height);

static inline uint32_t zrw_tiles(uint32_t size, int bits) {
  return (size + (1u << bits) - 1) >> bits;
}

/* `order` maps the stored groups to the ones in use, numbered as they appear.
 * The codes of the others are read and dropped. */
static uint32_t *zrw_read_map(ZrwBits *in, ZrwGroups *g, uint32_t width,
                              uint32_t height, uint32_t *stored) {
  g->tile_bits = zrw_bits(in, 3) + 2;
  g->columns = zrw_tiles(width, g->tile_bits);
  uint32_t rows = zrw_tiles(height, g->tile_bits);
  if (!(g->map = zrw_sub_image(in, g->columns, rows))) {
    return 0;
  }
  uint32_t n = g->columns * rows;
  for (uint32_t k = 0; k < n; k++) {
    g->map[k] = g->map[k] >> 8 & 0xffff;
    if (g->map[k] >= *stored) {
      *stored = g->map[k] + 1;
    }
  }
  uint32_t *order = calloc(*stored, sizeof *order);
  if (!order) {
    return 0;
  }
  g->groups = 0;
  for (uint32_t k = 0; k < n; k++) {
    if (!order[g->map[k]]) {
      order[g->map[k]] = ++g->groups;
    }
    g->map[k] = order[g->map[k]] - 1;
  }
  return order;
}

static int zrw_read_groups(ZrwBits *in, ZrwGroups *g, uint32_t width, uint32_t height,
                           int first_level) {
  uint32_t stored = 1, per_group = 0;
  uint32_t *order = 0;
  if (zrw_bits(in, 1)) {
    g->cache_bits = zrw_bits(in, 4);
    if (g->cache_bits < 1 || g->cache_bits > 11) {
      return 0;
    }
  }
  g->groups = 1;
  if (first_level && zrw_bits(in, 1) &&
      !(order = zrw_read_map(in, g, width, height, &stored))) {
    return 0;
  }
  for (int k = 0; k < ZRW_CODES; k++) {
    per_group += zrw_alphabet(k, g->cache_bits);
  }
  uint8_t *lengths = malloc(zrw_alphabet(ZRW_GREEN, g->cache_bits));
  /* One more group holds the codes that no tile uses. */
  g->codes = calloc((g->groups + 1) * ZRW_CODES, sizeof *g->codes);
  g->symbols = calloc((g->groups + 1) * per_group, sizeof *g->symbols);
  int ok = lengths && g->codes && g->symbols && !in->ended;
  for (uint32_t k = 0; ok && k < stored; k++) {
    uint32_t group = !order ? 0 : order[k] ? order[k] - 1 : g->groups;
    uint16_t *symbols = g->symbols + group * per_group;
    for (int j = 0; ok && j < ZRW_CODES; j++) {
      ZrwCode *c = g->codes + group * ZRW_CODES + j;
      c->symbols = symbols;
      ok = zrw_read_code(in, c, lengths, zrw_alphabet(j, g->cache_bits));
      symbols += zrw_alphabet(j, g->cache_bits);
    }
  }
  free(lengths);
  free(order);
  return ok;
}

/* Lengths and distances share one code: a bucket and extra bits. */
static inline uint32_t zrw_extent(ZrwBits *in, uint32_t symbol) {
  if (symbol < 4) {
    return symbol + 1;
  }
  uint32_t extra = (symbol - 2) >> 1;
  return ((2 + (symbol & 1)) << extra) + zrw_bits(in, extra) + 1;
}

static inline uint32_t zrw_plane_distance(uint32_t code, uint32_t width) {
  if (code > 120) {
    return code - 120;
  }
  uint32_t near = zrw_near[code - 1];
  int32_t distance = (int32_t)((near >> 4) * width) + 8 - (int32_t)(near & 15);
  return distance >= 1 ? distance : 1;
}

static inline uint32_t zrw_cache_slot(uint32_t color, int bits) {
  return 0x1e35a7bdu * color >> (32 - bits);
}

/* `lenient` accepts a last symbol that runs over the end of the data, as
 * libwebp does for alpha planes that are only a palette. */
static int zrw_read_pixels(ZrwBits *in, const ZrwGroups *g, uint32_t *out,
                           uint32_t width, uint32_t height, int lenient) {
  uint32_t size = width * height, at = 0, x = 0, y = 0, cached = 0;
  uint32_t mask = g->map ? (1u << g->tile_bits) - 1 : ~0u;
  const ZrwCode *c = g->codes;
  uint32_t *cache = 0;
  if (g->cache_bits && !(cache = calloc(1u << g->cache_bits, sizeof *cache))) {
    return 0;
  }
  int moved = 1, ok = 1;
  while (ok && at < size && !(lenient && in->ended)) {
    if (g->map && (moved || !(x & mask))) {
      c = g->codes +
          ZRW_CODES * g->map[(y >> g->tile_bits) * g->columns + (x >> g->tile_bits)];
    }
    moved = 0;
    if (zrw_past(in)) {
      zrw_stop(in);
    }
    uint32_t v = zrw_symbol(in, c), run = 1;
    if (v < 256) {
      uint32_t red = zrw_symbol(in, c + ZRW_RED);
      uint32_t blue = zrw_symbol(in, c + ZRW_BLUE);
      uint32_t opacity = zrw_symbol(in, c + ZRW_OPACITY);
      out[at++] = opacity << 24 | red << 16 | v << 8 | blue;
    } else if (v < 280) {
      run = zrw_extent(in, v - 256);
      uint32_t code = zrw_symbol(in, c + ZRW_DISTANCE);
      if (zrw_past(in)) {
        zrw_stop(in);
      }
      uint32_t distance = zrw_plane_distance(zrw_extent(in, code), width);
      if (distance > at || run > size - at) {
        ok = 0;
        break;
      }
      for (uint32_t k = 0; k < run; k++) {
        out[at + k] = out[at + k - distance];
      }
      at += run;
      moved = 1;
    } else {
      for (; cached < at; cached++) {
        cache[zrw_cache_slot(out[cached], g->cache_bits)] = out[cached];
      }
      out[at++] = cache[v - 280];
    }
    for (x += run; x >= width; x -= width, y++) {
      moved = 1;
    }
    if (zrw_past(in)) {
      in->ended = 1;
      ok = lenient && at >= size;
    }
  }
  free(cache);
  return ok && at >= size && (lenient || !zrw_past(in));
}

static uint32_t *zrw_sub_image(ZrwBits *in, uint32_t width, uint32_t height) {
  ZrwGroups g = {0};
  uint32_t *out = 0;
  int ok = zrw_read_groups(in, &g, width, height, 0) &&
           (out = malloc((size_t)width * height * sizeof *out)) &&
           zrw_read_pixels(in, &g, out, width, height, 0);
  zrw_free_groups(&g);
  if (ok) {
    return out;
  }
  free(out);
  return 0;
}

/* Add the four channels of two pixels. */
static inline uint32_t zrw_add(uint32_t a, uint32_t b) {
  return (((a & 0xff00ff00) + (b & 0xff00ff00)) & 0xff00ff00) |
         (((a & 0xff00ff) + (b & 0xff00ff)) & 0xff00ff);
}

static int zrw_read_transform(ZrwLossless *z) {
  ZrwBits *in = &z->in;
  uint32_t type = zrw_bits(in, 2);
  if (z->seen >> type & 1) {
    return 0;
  }
  z->seen |= 1 << type;
  ZrwTransform *t = &z->transform[z->transforms++];
  *t = (ZrwTransform){.type = type, .width = z->packed};
  if (type == ZRW_SUBTRACT_GREEN) {
    return 1;
  }
  if (type != ZRW_PALETTE) {
    t->bits = zrw_bits(in, 3) + 2;
    t->data =
        zrw_sub_image(in, zrw_tiles(t->width, t->bits), zrw_tiles(z->height, t->bits));
    if (type == ZRW_PREDICT) {
      t->above = malloc(((size_t)t->width + 1) * sizeof *t->above);
    }
    return t->data && (type != ZRW_PREDICT || t->above);
  }
  uint32_t colors = zrw_bits(in, 8) + 1;
  t->bits = colors > 16 ? 0 : colors > 4 ? 1 : colors > 2 ? 2 : 3;
  z->packed = zrw_tiles(t->width, t->bits);
  uint32_t *stored = zrw_sub_image(in, colors, 1);
  if (!stored || !(t->data = calloc(256, sizeof *t->data))) {
    free(stored);
    return 0;
  }
  uint32_t previous = 0;
  for (uint32_t k = 0; k < colors; k++) {
    t->data[k] = previous = zrw_add(stored[k], previous);
  }
  free(stored);
  return 1;
}

static void zrw_close_lossless(ZrwLossless *z) {
  for (int k = 0; k < z->transforms; k++) {
    free(z->transform[k].data);
    free(z->transform[k].above);
  }
  free(z->pixels);
  *z = (ZrwLossless){0};
}

/* A palette and three constant channels: the shape of most alpha planes. */
static int zrw_palette_only(const ZrwLossless *z, const ZrwGroups *g) {
  if (z->transforms != 1 || z->transform[0].type != ZRW_PALETTE || g->cache_bits) {
    return 0;
  }
  for (uint32_t k = 0; k < g->groups; k++) {
    for (int j = ZRW_RED; j <= ZRW_OPACITY; j++) {
      if (g->codes[k * ZRW_CODES + j].root[0] >> 12) {
        return 0;
      }
    }
  }
  return 1;
}

/* The data starts after the image header, which alpha planes do not have. */
static int zrw_open_lossless(ZrwLossless *z, uint32_t width, uint32_t height,
                             int alpha) {
  ZrwGroups g = {0};
  int ok = 1;
  z->width = z->packed = width;
  z->height = height;
  while (ok && zrw_bits(&z->in, 1)) {
    ok = zrw_read_transform(z);
  }
  ok = ok && zrw_read_groups(&z->in, &g, z->packed, height, 1) &&
       (z->pixels = malloc((size_t)z->packed * height * sizeof *z->pixels)) &&
       zrw_read_pixels(&z->in, &g, z->pixels, z->packed, height,
                       alpha && zrw_palette_only(z, &g));
  zrw_free_groups(&g);
  return ok;
}

static inline uint32_t zrw_average(uint32_t a, uint32_t b) {
  return (((a ^ b) & 0xfefefefe) >> 1) + (a & b);
}

static inline uint32_t zrw_clip(int32_t v) {
  return v < 0 ? 0 : v > 255 ? 255 : v;
}

static inline int zrw_byte(uint32_t v, int shift) {
  return v >> shift & 255;
}

/* The mode with the closer neighbor by the sum over all four channels. */
static inline uint32_t zrw_select(uint32_t left, uint32_t top, uint32_t corner) {
  int32_t sum = 0;
  for (int k = 0; k < 32; k += 8) {
    int c = zrw_byte(corner, k);
    sum += abs(zrw_byte(left, k) - c) - abs(zrw_byte(top, k) - c);
  }
  return sum <= 0 ? top : left;
}

/* `top` points at the pixel above; the pixel after the row above is the first of this
 * row. */
static inline uint32_t zrw_predict(uint32_t mode, uint32_t left, const uint32_t *top) {
  uint32_t v = 0;
  switch (mode) {
  case 1:
    return left;
  case 2:
    return top[0];
  case 3:
    return top[1];
  case 4:
    return top[-1];
  case 5:
    return zrw_average(zrw_average(left, top[1]), top[0]);
  case 6:
    return zrw_average(left, top[-1]);
  case 7:
    return zrw_average(left, top[0]);
  case 8:
    return zrw_average(top[-1], top[0]);
  case 9:
    return zrw_average(top[0], top[1]);
  case 10:
    return zrw_average(zrw_average(left, top[-1]), zrw_average(top[0], top[1]));
  case 11:
    return zrw_select(left, top[0], top[-1]);
  case 12:
    for (int k = 0; k < 32; k += 8) {
      v |= zrw_clip(zrw_byte(left, k) + zrw_byte(top[0], k) - zrw_byte(top[-1], k))
           << k;
    }
    return v;
  case 13: {
    uint32_t mean = zrw_average(left, top[0]);
    for (int k = 0; k < 32; k += 8) {
      int a = zrw_byte(mean, k);
      v |= zrw_clip(a + (a - zrw_byte(top[-1], k)) / 2) << k;
    }
    return v;
  }
  }
  return 0xff000000;
}

static inline int zrw_color_delta(uint32_t factor, uint32_t value) {
  return (int8_t)factor * (int8_t)value >> 5;
}

static void zrw_undo_predict(const ZrwTransform *t, uint32_t y, uint32_t *line) {
  const uint32_t *modes = t->data + (y >> t->bits) * zrw_tiles(t->width, t->bits);
  uint32_t *above = t->above;
  uint32_t left = line[0] = zrw_add(line[0], y ? above[0] : 0xff000000);
  /* The pixel after the last one above is the first one of this row. */
  above[t->width] = left;
  for (uint32_t x = 1; x < t->width; x++) {
    uint32_t mode = y ? modes[x >> t->bits] >> 8 & 15 : 1;
    left = line[x] = zrw_add(line[x], zrw_predict(mode, left, above + x));
  }
  memcpy(above, line, t->width * sizeof *line);
}

static void zrw_undo_cross_color(const ZrwTransform *t, uint32_t y, uint32_t *line) {
  const uint32_t *tile = t->data + (y >> t->bits) * zrw_tiles(t->width, t->bits);
  for (uint32_t x = 0; x < t->width; x++) {
    uint32_t v = line[x], m = tile[x >> t->bits], green = v >> 8;
    uint32_t red = ((v >> 16) + zrw_color_delta(m, green)) & 255;
    uint32_t blue =
        (v + zrw_color_delta(m >> 8, green) + zrw_color_delta(m >> 16, red)) & 255;
    line[x] = (v & 0xff00ff00) | red << 16 | blue;
  }
}

static void zrw_undo_palette(const ZrwTransform *t, uint32_t *line) {
  uint32_t mask = (1u << t->bits) - 1, width = 8 >> t->bits;
  uint32_t values = (1u << width) - 1;
  for (uint32_t x = t->width; x--;) { /* In place, from the end. */
    line[x] = t->data[line[x >> t->bits] >> 8 >> (x & mask) * width & values];
  }
}

/* Rows must be asked for in order. `line` holds the width of the image. */
static void zrw_lossless_row(ZrwLossless *z, uint32_t y, uint32_t *line) {
  memcpy(line, z->pixels + (size_t)y * z->packed, z->packed * sizeof *line);
  for (int k = z->transforms; k--;) {
    const ZrwTransform *t = &z->transform[k];
    switch (t->type) {
    case ZRW_PREDICT:
      zrw_undo_predict(t, y, line);
      break;
    case ZRW_CROSS_COLOR:
      zrw_undo_cross_color(t, y, line);
      break;
    case ZRW_PALETTE:
      zrw_undo_palette(t, line);
      break;
    case ZRW_SUBTRACT_GREEN:
      for (uint32_t x = 0; x < t->width; x++) {
        uint32_t green = line[x] >> 8 & 255;
        line[x] = (line[x] & 0xff00ff00) |
                  (((line[x] & 0xff00ff) + (green << 16 | green)) & 0xff00ff);
      }
    }
  }
}
#endif
