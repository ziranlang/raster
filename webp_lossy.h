/* The VP8 key frame reader. `zrw_lossy_rows` hands over finished RGB rows from
 * the top; memory holds two macroblock rows, whatever the height. */
#ifndef ZIRAN_RASTER_WEBP_LOSSY_H
#define ZIRAN_RASTER_WEBP_LOSSY_H
#include "webp_core.h"
#include "webp_lossy_tables.h"

/* The boolean decoder of RFC 6386, section 7. `past` is set as soon as a byte
 * after the end is needed, even if its bits do not matter. */
typedef struct {
  const uint8_t *next, *end;
  uint64_t value;
  uint32_t range;
  int bits, past;
} ZrwBool;

enum { ZRW_DC, ZRW_TM, ZRW_VE, ZRW_HE, ZRW_RD, ZRW_VR, ZRW_LD, ZRW_VL };

enum { ZRW_HD = 8, ZRW_HU };

typedef struct {
  int y1[2], y2[2], uv[2];
} ZrwSteps;

typedef struct {
  uint8_t limit, inner, edge, threshold;
} ZrwFilter;

typedef struct {
  uint8_t y[16], u[8], v[8]; /* the unfiltered last lines */
  uint8_t modes[4], tokens[4 + 2 + 2], dc;
  ZrwFilter filter;
} ZrwColumn;

/* `block` is the macroblock being rebuilt with its neighbors, 32 bytes a line:
 * luma from (8, 1), blue chroma from (8, 18) and red chroma from (24, 18). */
#define ZRW_LINE 32

enum {
  ZRW_LUMA = ZRW_LINE + 8,
  ZRW_BLUE_AT = 18 * ZRW_LINE + 8,
  ZRW_RED_AT = ZRW_BLUE_AT + 16
};

typedef struct {
  ZrwBool head, parts[8];
  uint32_t part_mask;
  int width, height, columns, rows;
  int segmented, map_segments, absolute, skip;
  int quantizer[4], strength[4];
  int simple, level, sharpness, adjust, reference_delta, mode_delta;
  uint8_t segment_nodes[3], skip_node;
  uint8_t tokens[4][8][3][11];
  ZrwSteps steps[4];
  ZrwFilter filters[4][2];
  uint8_t left_modes[4], left_tokens[8], left_dc;
  uint8_t modes[16], chroma_mode;
  int16_t coefficients[25][16];
  uint8_t kinds[24]; /* 0: nothing, 1: only DC, 2: three, 3: all */
  uint8_t block[27 * ZRW_LINE];
  ZrwColumn *column;
  /* The last macroblock row and the current one. */
  uint8_t *y, *u, *v;
} ZrwLossy;

typedef void ZrwRow(void *owner, uint32_t y, const uint8_t *rgb);

/* Damaged data can hold more than the range allows. What becomes of the excess
 * depends on the size of the steps, which are those of libwebp. */
static void zrw_fill_bool(ZrwBool *b) {
  if (b->end - b->next >= 8) {
    const uint8_t *p = b->next;
    uint32_t high = (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
    uint32_t low =
        (uint32_t)p[3] << 24 | (uint32_t)p[4] << 16 | (uint32_t)p[5] << 8 | p[6];
    b->value = b->value << 56 | (uint64_t)high << 32 | low;
    b->next += 7;
    b->bits += 56;
    return;
  }
  b->value <<= 8;
  b->bits += 8;
  if (b->next < b->end) {
    b->value |= *b->next++;
  } else {
    b->past = 1;
  }
}

static void zrw_open_bool(ZrwBool *b, const uint8_t *p, size_t n) {
  *b = (ZrwBool){.next = p, .end = p + n, .range = 255, .bits = -8};
  zrw_fill_bool(b);
}

static inline int zrw_bool(ZrwBool *b, uint32_t probability) {
  if (b->bits < 0) {
    zrw_fill_bool(b);
  }
  uint32_t split = 1 + ((b->range - 1) * probability >> 8);
  int bit = (uint32_t)(b->value >> b->bits) >= split;
  if (bit) {
    b->value -= (uint64_t)split << b->bits;
    b->range -= split;
  } else {
    b->range = split;
  }
  while (b->range < 128) {
    b->range <<= 1;
    b->bits--;
  }
  return bit;
}

/* A sign. This is zrw_bool(b, 128) except for a full range, which only comes
 * after a probability of zero. */
static inline int zrw_sign(ZrwBool *b, int v) {
  if (b->bits < 0) {
    zrw_fill_bool(b);
  }
  uint32_t range = b->range - 1, split = 1 + (range >> 1);
  int bit = (split - 1 - (uint32_t)(b->value >> b->bits)) >> 31;
  if (bit) {
    b->value -= (uint64_t)split << b->bits;
  }
  b->range = ((range - bit) | 1) + 1;
  b->bits--;
  return bit ? -v : v;
}

static int zrw_number(ZrwBool *b, int bits) {
  int v = 0;
  while (bits--) {
    v = v << 1 | zrw_bool(b, 128);
  }
  return v;
}

static int zrw_signed(ZrwBool *b, int bits) {
  int v = zrw_number(b, bits);
  return zrw_bool(b, 128) ? -v : v;
}

static int zrw_optional(ZrwBool *b, int bits) {
  return zrw_bool(b, 128) ? zrw_signed(b, bits) : 0;
}

static inline int zrw_limit(int v, int low, int high) {
  return v < low ? low : v > high ? high : v;
}

static void zrw_read_segments(ZrwLossy *z) {
  ZrwBool *b = &z->head;
  z->absolute = 1;
  memset(z->segment_nodes, 255, sizeof z->segment_nodes);
  if (!(z->segmented = zrw_bool(b, 128))) {
    return;
  }
  z->map_segments = zrw_bool(b, 128);
  if (zrw_bool(b, 128)) {
    z->absolute = zrw_bool(b, 128);
    for (int k = 0; k < 4; k++) {
      z->quantizer[k] = zrw_optional(b, 7);
    }
    for (int k = 0; k < 4; k++) {
      z->strength[k] = zrw_optional(b, 6);
    }
  }
  if (z->map_segments) {
    for (int k = 0; k < 3; k++) {
      if (zrw_bool(b, 128)) {
        z->segment_nodes[k] = zrw_number(b, 8);
      }
    }
  }
}

static void zrw_read_filter(ZrwLossy *z) {
  ZrwBool *b = &z->head;
  z->simple = zrw_bool(b, 128);
  z->level = zrw_number(b, 6);
  z->sharpness = zrw_number(b, 3);
  z->adjust = zrw_bool(b, 128);
  if (z->adjust && zrw_bool(b, 128)) {
    for (int k = 0; k < 8; k++) {
      if (zrw_bool(b, 128)) {
        int delta = zrw_signed(b, 6);
        /* Key frames have one reference; of the modes only 4x4 counts. */
        if (k == 0) {
          z->reference_delta = delta;
        }
        if (k == 4) {
          z->mode_delta = delta;
        }
      }
    }
  }
}

static int zrw_read_parts(ZrwLossy *z, const uint8_t *p, size_t n) {
  uint32_t last = (1u << zrw_number(&z->head, 2)) - 1;
  z->part_mask = last;
  if (n < 3 * last) {
    return 0;
  }
  const uint8_t *sizes = p;
  p += 3 * last;
  n -= 3 * last;
  for (uint32_t k = 0; k < last; k++) {
    size_t size = zrw_u24(sizes + 3 * k);
    if (size > n) {
      size = n;
    }
    zrw_open_bool(&z->parts[k], p, size);
    p += size;
    n -= size;
  }
  zrw_open_bool(&z->parts[last], p, n);
  return n > 0;
}

static void zrw_read_quantizers(ZrwLossy *z) {
  int base = zrw_number(&z->head, 7), delta[5];
  for (int k = 0; k < 5; k++) {
    delta[k] = zrw_optional(&z->head, 4);
  }
  for (int k = 0; k < 4; k++) {
    int q = !z->segmented ? base : z->quantizer[k] + (z->absolute ? 0 : base);
    ZrwSteps *s = &z->steps[k];
    s->y1[0] = zrw_dc_steps[zrw_limit(q + delta[0], 0, 127)];
    s->y1[1] = zrw_ac_steps[zrw_limit(q, 0, 127)];
    s->y2[0] = zrw_dc_steps[zrw_limit(q + delta[1], 0, 127)] * 2;
    s->y2[1] = zrw_ac_steps[zrw_limit(q + delta[2], 0, 127)] * 101581 >> 16;
    if (s->y2[1] < 8) {
      s->y2[1] = 8;
    }
    s->uv[0] = zrw_dc_steps[zrw_limit(q + delta[3], 0, 117)];
    s->uv[1] = zrw_ac_steps[zrw_limit(q + delta[4], 0, 127)];
  }
}

static void zrw_set_filters(ZrwLossy *z) {
  for (int k = 0; k < 4; k++) {
    for (int small = 0; small < 2; small++) {
      int level =
          !z->segmented ? z->level : z->strength[k] + (z->absolute ? 0 : z->level);
      if (z->adjust) {
        level += z->reference_delta + (small ? z->mode_delta : 0);
      }
      level = zrw_limit(level, 0, 63);
      int edge = level;
      if (z->sharpness) {
        edge >>= z->sharpness > 4 ? 2 : 1;
        if (edge > 9 - z->sharpness) {
          edge = 9 - z->sharpness;
        }
      }
      if (edge < 1) {
        edge = 1;
      }
      z->filters[k][small] = (ZrwFilter){.limit = level ? 2 * level + edge : 0,
                                         .inner = small,
                                         .edge = edge,
                                         .threshold = level >= 40   ? 2
                                                      : level >= 15 ? 1
                                                                    : 0};
    }
  }
}

static void zrw_close_lossy(ZrwLossy *z) {
  free(z->column);
  free(z->y);
  z->column = 0;
  z->y = 0;
}

/* The caller checked the frame header with zrw_lossy_info. */
static ZrwStatus zrw_open_lossy(ZrwLossy *z, const uint8_t *p, size_t n) {
  memset(z, 0, sizeof *z);
  size_t first = zrw_u24(p) >> 5;
  z->width = zrw_u16(p + 6) & 0x3fff;
  z->height = zrw_u16(p + 8) & 0x3fff;
  z->columns = (z->width + 15) >> 4;
  z->rows = (z->height + 15) >> 4;
  p += 10;
  n -= 10;
  if (first > n) {
    return ZRW_NOT_ENOUGH_DATA;
  }
  ZrwBool *b = &z->head;
  zrw_open_bool(b, p, first);
  zrw_number(b, 2); /* Color space and clamping, which decoders ignore. */
  zrw_read_segments(z);
  if (b->past) {
    return ZRW_BAD_BITSTREAM;
  }
  zrw_read_filter(z);
  if (b->past) {
    return ZRW_BAD_BITSTREAM;
  }
  if (!zrw_read_parts(z, p + first, n - first)) {
    return ZRW_NOT_ENOUGH_DATA;
  }
  zrw_read_quantizers(z);
  zrw_set_filters(z);
  zrw_number(b, 1); /* Keeping the probabilities only matters for video. */
  for (int t = 0; t < 4; t++) {
    for (int band = 0; band < 8; band++) {
      for (int c = 0; c < 3; c++) {
        for (int k = 0; k < 11; k++) {
          z->tokens[t][band][c][k] = zrw_bool(b, zrw_token_updates[t][band][c][k])
                                         ? zrw_number(b, 8)
                                         : zrw_token_defaults[t][band][c][k];
        }
      }
    }
  }
  if ((z->skip = zrw_bool(b, 128))) {
    z->skip_node = zrw_number(b, 8);
  }
  size_t row = (size_t)z->columns * 16;
  z->column = calloc(z->columns, sizeof *z->column);
  z->y = calloc(row, 32 + 16);
  if (!z->column || !z->y) {
    return ZRW_OUT_OF_MEMORY;
  }
  z->u = z->y + row * 32;
  z->v = z->u + row * 8;
  return ZRW_OK;
}

static int zrw_read_mode(ZrwBool *b, const uint8_t *p) {
  static const int8_t tree[18] = {-ZRW_DC, 1, -ZRW_TM, 2, -ZRW_VE, 3,
                                  4,       6, -ZRW_HE, 5, -ZRW_RD, -ZRW_VR,
                                  -ZRW_LD, 7, -ZRW_VL, 8, -ZRW_HD, -ZRW_HU};
  int k = tree[zrw_bool(b, p[0])];
  while (k > 0) {
    k = tree[2 * k + zrw_bool(b, p[k])];
  }
  return -k;
}

/* Read the modes of one macroblock. Returns its segment, or adds 4 to it for
 * a macroblock without coefficients. */
static int zrw_read_modes(ZrwLossy *z, ZrwColumn *top, int *small) {
  ZrwBool *b = &z->head;
  int segment = 0;
  if (z->map_segments) {
    segment = zrw_bool(b, z->segment_nodes[0]) ? 2 + zrw_bool(b, z->segment_nodes[2])
                                               : zrw_bool(b, z->segment_nodes[1]);
  }
  if (z->skip && zrw_bool(b, z->skip_node)) {
    segment += 4;
  }
  *small = !zrw_bool(b, 145);
  if (*small) {
    for (int k = 0; k < 16; k++) {
      uint8_t *above = &top->modes[k & 3], *left = &z->left_modes[k >> 2];
      *above = *left = z->modes[k] = zrw_read_mode(b, zrw_mode_nodes[*above][*left]);
    }
  } else {
    int mode = zrw_bool(b, 156)   ? zrw_bool(b, 128) ? ZRW_TM : ZRW_HE
               : zrw_bool(b, 163) ? ZRW_VE
                                  : ZRW_DC;
    z->modes[0] = mode;
    memset(top->modes, mode, 4);
    memset(z->left_modes, mode, 4);
  }
  z->chroma_mode = !zrw_bool(b, 142)   ? ZRW_DC
                   : !zrw_bool(b, 114) ? ZRW_VE
                   : zrw_bool(b, 183)  ? ZRW_TM
                                       : ZRW_HE;
  return segment;
}

static int zrw_large_token(ZrwBool *b, const uint8_t *p) {
  static const uint8_t extra[4][12] = {
      {173, 148, 140},
      {176, 155, 140, 135},
      {180, 157, 141, 134, 130},
      {254, 254, 243, 230, 196, 177, 153, 140, 133, 130, 129}};
  if (!zrw_bool(b, p[3])) {
    if (!zrw_bool(b, p[4])) {
      return 2;
    }
    return 3 + zrw_bool(b, p[5]);
  }
  if (!zrw_bool(b, p[6])) {
    if (!zrw_bool(b, p[7])) {
      return 5 + zrw_bool(b, 159);
    }
    int v = 7 + 2 * zrw_bool(b, 165);
    return v + zrw_bool(b, 145);
  }
  int kind = zrw_bool(b, p[8]), v = 0;
  kind = 2 * kind + zrw_bool(b, p[9 + kind]);
  for (const uint8_t *q = extra[kind]; *q; q++) {
    v = 2 * v + zrw_bool(b, *q);
  }
  return v + 3 + (8 << kind);
}

/* Returns the place after the last coefficient that is not zero. */
static int zrw_read_block(ZrwBool *b, uint8_t (*bands)[3][11], int context,
                          const int *steps, int at, int16_t *out) {
  static const uint8_t band[17] = {0, 1, 2, 3, 6, 4, 5, 6, 6, 6, 6, 6, 6, 6, 6, 7, 0};
  static const uint8_t zigzag[16] = {0, 1,  4,  8,  5, 2,  3,  6,
                                     9, 12, 13, 10, 7, 11, 14, 15};
  const uint8_t *p = bands[band[at]][context];
  for (; at < 16; at++) {
    if (!zrw_bool(b, p[0])) {
      return at;
    }
    while (!zrw_bool(b, p[1])) {
      p = bands[band[++at]][0];
      if (at == 16) {
        return 16;
      }
    }
    int v = zrw_bool(b, p[2]) ? zrw_large_token(b, p) : 1;
    p = bands[band[at + 1]][v > 1 ? 2 : 1];
    out[zigzag[at]] = (int16_t)(zrw_sign(b, v) * steps[at > 0]);
  }
  return 16;
}

/* The second-order transform spreads its output over the DC of 16 blocks. */
static void zrw_undo_hadamard(ZrwLossy *z) {
  const int16_t *in = z->coefficients[24];
  int t[16];
  for (int k = 0; k < 4; k++) {
    int a = in[k] + in[12 + k], b = in[4 + k] + in[8 + k];
    int c = in[4 + k] - in[8 + k], d = in[k] - in[12 + k];
    t[k] = a + b;
    t[4 + k] = d + c;
    t[8 + k] = a - b;
    t[12 + k] = d - c;
  }
  for (int k = 0; k < 16; k += 4) {
    int a = t[k] + 3 + t[k + 3], b = t[k + 1] + t[k + 2];
    int c = t[k + 1] - t[k + 2], d = t[k] + 3 - t[k + 3];
    z->coefficients[k][0] = (int16_t)((a + b) >> 3);
    z->coefficients[k + 1][0] = (int16_t)((d + c) >> 3);
    z->coefficients[k + 2][0] = (int16_t)((a - b) >> 3);
    z->coefficients[k + 3][0] = (int16_t)((d - c) >> 3);
  }
}

/* Returns whether any block of the macroblock has something to add. */
static int zrw_read_tokens(ZrwLossy *z, ZrwBool *b, ZrwColumn *top, const ZrwSteps *s,
                           int small) {
  static const struct {
    uint8_t first, side, context;
  } planes[3] = {{0, 4, 0}, {16, 2, 4}, {20, 2, 6}};

  int first = 0, any = 0;
  memset(z->coefficients, 0, sizeof z->coefficients);
  if (!small) {
    int n = zrw_read_block(b, z->tokens[1], top->dc + z->left_dc, s->y2, 0,
                           z->coefficients[24]);
    top->dc = z->left_dc = n > 0;
    zrw_undo_hadamard(z);
    first = 1;
  }
  for (int k = 0; k < 3; k++) {
    int side = planes[k].side;
    uint8_t *above = top->tokens + planes[k].context;
    uint8_t *left = z->left_tokens + planes[k].context;
    uint8_t(*bands)[3][11] = z->tokens[k ? 2 : small ? 3 : 0];
    for (int j = 0; j < side * side; j++) {
      int at = planes[k].first + j, x = j % side, y = j / side;
      int start = k ? 0 : first;
      int16_t *out = z->coefficients[at];
      int n =
          zrw_read_block(b, bands, above[x] + left[y], k ? s->uv : s->y1, start, out);
      above[x] = left[y] = n > start;
      z->kinds[at] = n > 1 ? 2 + (n > 3 || k) : out[0] != 0;
      any |= z->kinds[at];
    }
  }
  return any;
}

static inline uint8_t zrw_pixel(int v) {
  return v < 0 ? 0 : v > 255 ? 255 : v;
}

/* Damaged files can overflow. libwebp's x86 code then wraps to 16 bits, but
 * not for the blocks of kind 2, which have three coefficients at most. */
static inline int zrw_sum(int v, int kind) {
  return kind == 2 ? v : (int16_t)v;
}

static void zrw_add_block(const int16_t *in, int kind, uint8_t *p) {
  int t[16];
  if (kind == 1) {
    int v = (in[0] + 4) >> 3;
    for (int k = 0; k < 16; k++) {
      uint8_t *q = p + (k >> 2) * ZRW_LINE + (k & 3);
      *q = zrw_pixel(*q + v);
    }
    return;
  }
  for (int pass = 0; pass < 2; pass++) {
    for (int k = 0; k < 4; k++) {
      int v[4];
      for (int j = 0; j < 4; j++) {
        v[j] = pass ? t[j * 4 + k] : in[j * 4 + k];
      }
      int a = v[0] + v[2] + 4 * pass, b = v[0] - v[2] + 4 * pass;
      int c = (v[1] * 35468 >> 16) - ((v[3] * 20091 >> 16) + v[3]);
      int d = (v[1] * 20091 >> 16) + v[1] + (v[3] * 35468 >> 16);
      if (!pass) {
        t[k * 4] = zrw_sum(a + d, kind);
        t[k * 4 + 1] = zrw_sum(b + c, kind);
        t[k * 4 + 2] = zrw_sum(b - c, kind);
        t[k * 4 + 3] = zrw_sum(a - d, kind);
        continue;
      }
      uint8_t *q = p + k * ZRW_LINE;
      q[0] = zrw_pixel(q[0] + (zrw_sum(a + d, kind) >> 3));
      q[1] = zrw_pixel(q[1] + (zrw_sum(b + c, kind) >> 3));
      q[2] = zrw_pixel(q[2] + (zrw_sum(b - c, kind) >> 3));
      q[3] = zrw_pixel(q[3] + (zrw_sum(a - d, kind) >> 3));
    }
  }
}

/* Predict a whole plane of a macroblock from the pixels around it. */
static void zrw_predict_plane(uint8_t *p, int size, int mode, int has_left,
                              int has_top) {
  const uint8_t *top = p - ZRW_LINE;
  int dc = 0, count = 0, corner = top[-1];
  if (mode == ZRW_DC) {
    for (int k = 0; k < size; k++) {
      dc += (has_top ? top[k] : 0) + (has_left ? p[k * ZRW_LINE - 1] : 0);
    }
    count = size * (has_top + has_left);
    dc = count ? (dc + count / 2) / count : 128;
  }
  for (int y = 0; y < size; y++, p += ZRW_LINE) {
    int left = p[-1];
    switch (mode) {
    case ZRW_DC:
      memset(p, dc, size);
      break;
    case ZRW_HE:
      memset(p, left, size);
      break;
    case ZRW_VE:
      memcpy(p, top, size);
      break;
    case ZRW_TM:
      for (int x = 0; x < size; x++) {
        p[x] = zrw_pixel(left + top[x] - corner);
      }
    }
  }
}

/* The ten 4x4 predictors of section 12.3. The diagonal ones walk along the
 * edge: left from the bottom, the corner, then the row above. */
static void zrw_predict_small(uint8_t *p, int mode) {
  uint8_t e[13];
  for (int k = 0; k < 4; k++) {
    e[k] = p[(3 - k) * ZRW_LINE - 1];
  }
  memcpy(e + 4, p - ZRW_LINE - 1, 9);
#define ZRW_TWO(k) ((e[k] + e[(k) + 1] + 1) >> 1)
#define ZRW_THREE(k) ((e[(k) - 1] + 2 * e[k] + e[(k) + 1] + 2) >> 2)
#define ZRW_AT(x, y) p[(y) * ZRW_LINE + (x)]
  switch (mode) {
  case ZRW_DC: {
    int v = 4;
    for (int k = 0; k < 4; k++) {
      v += e[k] + e[5 + k];
    }
    for (int y = 0; y < 4; y++) {
      memset(&ZRW_AT(0, y), v >> 3, 4);
    }
    break;
  }
  case ZRW_TM:
    zrw_predict_plane(p, 4, ZRW_TM, 1, 1);
    break;
  case ZRW_VE:
    for (int k = 0; k < 16; k++) {
      ZRW_AT(k & 3, k >> 2) = ZRW_THREE(5 + (k & 3));
    }
    break;
  case ZRW_HE:
    for (int y = 0; y < 3; y++) {
      memset(&ZRW_AT(0, y), ZRW_THREE(3 - y), 4);
    }
    memset(&ZRW_AT(0, 3), (e[1] + 3 * e[0] + 2) >> 2, 4);
    break;
  case ZRW_RD:
    for (int k = 0; k < 16; k++) {
      ZRW_AT(k & 3, k >> 2) = ZRW_THREE(4 + (k & 3) - (k >> 2));
    }
    break;
  case ZRW_LD:
    for (int k = 0; k < 15; k++) {
      ZRW_AT(k & 3, k >> 2) = ZRW_THREE(6 + (k & 3) + (k >> 2));
    }
    ZRW_AT(3, 3) = (e[11] + 3 * e[12] + 2) >> 2;
    break;
  case ZRW_VR:
    for (int x = 0; x < 4; x++) {
      ZRW_AT(x, 0) = ZRW_TWO(4 + x);
      ZRW_AT(x, 1) = ZRW_THREE(4 + x);
    }
    for (int x = 1; x < 4; x++) {
      ZRW_AT(x, 2) = ZRW_TWO(3 + x);
      ZRW_AT(x, 3) = ZRW_THREE(3 + x);
    }
    ZRW_AT(0, 2) = ZRW_THREE(3);
    ZRW_AT(0, 3) = ZRW_THREE(2);
    break;
  case ZRW_VL:
    for (int x = 0; x < 4; x++) {
      ZRW_AT(x, 0) = ZRW_TWO(5 + x);
      ZRW_AT(x, 1) = ZRW_THREE(6 + x);
      ZRW_AT(x, 2) = ZRW_TWO(6 + x);
      ZRW_AT(x, 3) = ZRW_THREE(7 + x);
    }
    ZRW_AT(3, 2) = ZRW_THREE(10);
    ZRW_AT(3, 3) = ZRW_THREE(11);
    break;
  case ZRW_HD:
    for (int y = 0; y < 4; y++) {
      ZRW_AT(0, y) = ZRW_TWO(3 - y);
      ZRW_AT(1, y) = ZRW_THREE(4 - y);
    }
    ZRW_AT(2, 0) = ZRW_THREE(5);
    ZRW_AT(3, 0) = ZRW_THREE(6);
    for (int y = 1; y < 4; y++) {
      ZRW_AT(2, y) = ZRW_TWO(4 - y);
      ZRW_AT(3, y) = ZRW_THREE(5 - y);
    }
    break;
  case ZRW_HU:
    for (int k = 0; k < 16; k++) {
      int at = (k & 3) + 2 * (k >> 2); /* half steps down the left edge */
      ZRW_AT(k & 3, k >> 2) = at > 5    ? e[0]
                              : at == 5 ? (e[1] + 3 * e[0] + 2) >> 2
                              : at & 1  ? ZRW_THREE(2 - at / 2)
                                        : ZRW_TWO(2 - at / 2);
    }
  }
#undef ZRW_TWO
#undef ZRW_THREE
#undef ZRW_AT
}

static void zrw_copy(uint8_t *to, size_t to_line, const uint8_t *from, size_t from_line,
                     int size) {
  for (int y = 0; y < size; y++) {
    memcpy(to + y * to_line, from + y * from_line, size);
  }
}

/* Put the neighbors of a macroblock around `block`. */
static void zrw_place_edges(ZrwLossy *z, int x, int y) {
  static const uint16_t planes[3] = {ZRW_LUMA, ZRW_BLUE_AT, ZRW_RED_AT};
  for (int k = 0; k < 3; k++) {
    uint8_t *p = z->block + planes[k];
    int size = k ? 8 : 16;
    for (int j = -1; j < size; j++) {
      uint8_t *q = p + j * ZRW_LINE;
      q[-1] = x ? q[size - 1] : j < 0 && !y ? 127 : 129;
    }
    const ZrwColumn *top = z->column + x;
    if (y) {
      memcpy(p - ZRW_LINE, !k ? top->y : k == 1 ? top->u : top->v, size);
    } else {
      memset(p - ZRW_LINE, 127, size);
    }
  }
  /* The four pixels above at the right serve every line of 4x4 blocks. */
  uint8_t *right = z->block + ZRW_LUMA + 16;
  if (!y) {
    memset(right - ZRW_LINE, 127, 4);
  } else if (x + 1 < z->columns) {
    memcpy(right - ZRW_LINE, z->column[x + 1].y, 4);
  } else {
    memset(right - ZRW_LINE, z->column[x].y[15], 4);
  }
  for (int k = 3; k < 15; k += 4) {
    memcpy(right + k * ZRW_LINE, right - ZRW_LINE, 4);
  }
}

static void zrw_rebuild(ZrwLossy *z, int x, int y, int small, int any) {
  uint8_t *luma = z->block + ZRW_LUMA;
  uint8_t *blue = z->block + ZRW_BLUE_AT, *red = z->block + ZRW_RED_AT;
  ZrwColumn *top = z->column + x;
  zrw_place_edges(z, x, y);
  if (!small) {
    zrw_predict_plane(luma, 16, z->modes[0], x > 0, y > 0);
  }
  for (int k = 0; k < 16; k++) {
    uint8_t *p = luma + (k >> 2) * 4 * ZRW_LINE + (k & 3) * 4;
    if (small) {
      zrw_predict_small(p, z->modes[k]);
    }
    if (any && z->kinds[k]) {
      zrw_add_block(z->coefficients[k], z->kinds[k], p);
    }
  }
  zrw_predict_plane(blue, 8, z->chroma_mode, x > 0, y > 0);
  zrw_predict_plane(red, 8, z->chroma_mode, x > 0, y > 0);
  for (int k = 0; any && k < 8; k++) {
    if (z->kinds[16 + k]) {
      zrw_add_block(z->coefficients[16 + k], z->kinds[16 + k],
                    (k < 4 ? blue : red) + (k >> 1 & 1) * 4 * ZRW_LINE + (k & 1) * 4);
    }
  }
  memcpy(top->y, luma + 15 * ZRW_LINE, 16);
  memcpy(top->u, blue + 7 * ZRW_LINE, 8);
  memcpy(top->v, red + 7 * ZRW_LINE, 8);
  size_t line = (size_t)z->columns * 16;
  zrw_copy(z->y + 16 * line + x * 16, line, luma, ZRW_LINE, 16);
  zrw_copy(z->u + 4 * line + x * 8, line / 2, blue, ZRW_LINE, 8);
  zrw_copy(z->v + 4 * line + x * 8, line / 2, red, ZRW_LINE, 8);
}

/* Section 15: soften `size` pixels along one edge. `step` crosses the edge and
 * `next` follows it. `wide` is the filter between macroblocks. */
static void zrw_filter_edge(uint8_t *p, ptrdiff_t step, ptrdiff_t next, int size,
                            int limit, const ZrwFilter *f, int wide) {
  for (; size--; p += next) {
    int p1 = p[-2 * step], p0 = p[-step], q0 = p[0], q1 = p[step];
    if (4 * abs(p0 - q0) + abs(p1 - q1) > 2 * limit + 1) {
      continue;
    }
    int p2 = 0, q2 = 0, high = 1;
    if (f) {
      int p3 = p[-4 * step], q3 = p[3 * step], edge = f->edge;
      p2 = p[-3 * step];
      q2 = p[2 * step];
      if (abs(p3 - p2) > edge || abs(p2 - p1) > edge || abs(p1 - p0) > edge ||
          abs(q3 - q2) > edge || abs(q2 - q1) > edge || abs(q1 - q0) > edge) {
        continue;
      }
      high = abs(p1 - p0) > f->threshold || abs(q1 - q0) > f->threshold;
    }
    int a = 3 * (q0 - p0);
    if (high || wide) {
      a += zrw_limit(p1 - q1, -128, 127);
    }
    if (!high && wide) {
      a = zrw_limit(a, -128, 127);
      int near = (27 * a + 63) >> 7, middle = (18 * a + 63) >> 7;
      int far = (9 * a + 63) >> 7;
      p[-3 * step] = zrw_pixel(p2 + far);
      p[-2 * step] = zrw_pixel(p1 + middle);
      p[-step] = zrw_pixel(p0 + near);
      p[0] = zrw_pixel(q0 - near);
      p[step] = zrw_pixel(q1 - middle);
      p[2 * step] = zrw_pixel(q2 - far);
      continue;
    }
    int down = zrw_limit((a + 4) >> 3, -16, 15);
    int up = zrw_limit((a + 3) >> 3, -16, 15);
    p[-step] = zrw_pixel(p0 + up);
    p[0] = zrw_pixel(q0 - down);
    if (!high) {
      int outer = (down + 1) >> 1;
      p[-2 * step] = zrw_pixel(p1 + outer);
      p[step] = zrw_pixel(q1 - outer);
    }
  }
}

static void zrw_filter_block(uint8_t *p, ptrdiff_t line, int size, const ZrwFilter *f,
                             int simple, int left, int top) {
  const ZrwFilter *full = simple ? 0 : f;
  if (left) {
    zrw_filter_edge(p, 1, line, size, f->limit + 4, full, 1);
  }
  for (int k = 4; f->inner && k < size; k += 4) {
    zrw_filter_edge(p + k, 1, line, size, f->limit, full, 0);
  }
  if (top) {
    zrw_filter_edge(p, line, 1, size, f->limit + 4, full, 1);
  }
  for (int k = 4; f->inner && k < size; k += 4) {
    zrw_filter_edge(p + k * line, line, 1, size, f->limit, full, 0);
  }
}

static void zrw_filter_row(ZrwLossy *z, int y) {
  size_t line = (size_t)z->columns * 16;
  for (int x = 0; x < z->columns; x++) {
    const ZrwFilter *f = &z->column[x].filter;
    if (!f->limit) {
      continue;
    }
    zrw_filter_block(z->y + 16 * line + x * 16, line, 16, f, z->simple, x, y);
    if (z->simple) {
      continue;
    }
    zrw_filter_block(z->u + 4 * line + x * 8, line / 2, 8, f, 0, x, y);
    zrw_filter_block(z->v + 4 * line + x * 8, line / 2, 8, f, 0, x, y);
  }
}

static inline uint8_t zrw_channel(int v) {
  return v < 0 ? 0 : v >= 256 << 6 ? 255 : v >> 6;
}

/* Interpolate chroma between its four nearest samples, 9:3:3:1, in the two
 * rounding steps of libwebp. */
static inline int zrw_chroma(int near, int side, int far, int corner) {
  int sum = near + side + far + corner + 8;
  return (((sum + 2 * (side + far)) >> 3) + near) >> 1;
}

static void zrw_color_row(const uint8_t *y, const uint8_t *u, const uint8_t *v,
                          const uint8_t *far_u, const uint8_t *far_v, int width,
                          uint8_t *out) {
  for (int x = 0; x < width; x++, out += 3) {
    int k = x >> 1, side = x & 1 ? k + 1 : k - 1, blue, red;
    if (x == 0 || side > (width - 1) >> 1) {
      blue = (3 * u[k] + far_u[k] + 2) >> 2;
      red = (3 * v[k] + far_v[k] + 2) >> 2;
    } else {
      blue = zrw_chroma(u[k], u[side], far_u[k], far_u[side]);
      red = zrw_chroma(v[k], v[side], far_v[k], far_v[side]);
    }
    int luma = y[x] * 19077 >> 8;
    out[0] = zrw_channel(luma + (red * 26149 >> 8) - 14234);
    out[1] = zrw_channel(luma - (blue * 6419 >> 8) - (red * 13320 >> 8) + 8708);
    out[2] = zrw_channel(luma + (blue * 33050 >> 8) - 17685);
  }
}

/* The next row still changes the last pixels of this one, so rows leave seven
 * lines behind the current macroblock row, except at the end. */
static void zrw_send_rows(ZrwLossy *z, int row, uint8_t *rgb, ZrwRow *send,
                          void *owner) {
  size_t line = (size_t)z->columns * 16;
  int base = (row - 1) * 16, last = (z->height - 1) >> 1;
  int from = row ? base + 7 : 0;
  int to = row + 1 == z->rows ? z->height : base + 16 + 7;
  for (int y = from; y < to; y++) {
    int near = y >> 1, far = y & 1 ? near + 1 : near - 1;
    if (far < 0 || far > last) {
      far = near;
    }
    size_t a = (near - base / 2) * (line / 2), b = (far - base / 2) * (line / 2);
    zrw_color_row(z->y + (y - base) * line, z->u + a, z->v + a, z->u + b, z->v + b,
                  z->width, rgb);
    send(owner, y, rgb);
  }
  memcpy(z->y, z->y + 16 * line, 16 * line);
  memcpy(z->u, z->u + 4 * line, 4 * line);
  memcpy(z->v, z->v + 4 * line, 4 * line);
}

static ZrwStatus zrw_lossy_rows(ZrwLossy *z, ZrwRow *send, void *owner) {
  uint8_t *rgb = malloc((size_t)z->width * 3);
  if (!rgb) {
    return ZRW_OUT_OF_MEMORY;
  }
  int past = 0;
  for (int y = 0; y < z->rows && !past; y++) {
    ZrwBool *b = &z->parts[y & z->part_mask];
    memset(z->left_modes, ZRW_DC, sizeof z->left_modes);
    memset(z->left_tokens, 0, sizeof z->left_tokens);
    z->left_dc = 0;
    for (int x = 0; x < z->columns && !past; x++) {
      ZrwColumn *top = z->column + x;
      int small, segment = zrw_read_modes(z, top, &small), any = 0;
      if (segment < 4) {
        any = zrw_read_tokens(z, b, top, &z->steps[segment], small);
      } else {
        memset(top->tokens, 0, sizeof top->tokens);
        memset(z->left_tokens, 0, sizeof z->left_tokens);
        if (!small) {
          top->dc = z->left_dc = 0;
        }
      }
      past = b->past || z->head.past;
      top->filter = z->filters[segment & 3][small];
      top->filter.inner |= any;
      zrw_rebuild(z, x, y, small, any);
    }
    if (past) {
      break;
    }
    if (z->level) {
      zrw_filter_row(z, y);
    }
    zrw_send_rows(z, y, rgb, send, owner);
  }
  free(rgb);
  return past ? ZRW_NOT_ENOUGH_DATA : ZRW_OK;
}
#endif
