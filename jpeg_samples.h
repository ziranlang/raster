#ifndef ZR_JPEG_SAMPLES_H
#define ZR_JPEG_SAMPLES_H
#include "jpeg_segments.h"

static inline int zrj_clip(int x) {
  return x < 0 ? 0 : x > 255 ? 255 : x;
}

static inline int zrj_clip16(int x) {
  return x < -32768 ? -32768 : x > 32767 ? 32767 : x;
}

/* The slow integer Loeffler transform with 13-bit constants, for one line.
   Sums that enter it wrap at 16 bits and results are clipped to 16 bits,
   as in libjpeg-turbo's vector code. No sum here can pass 32 bits. */
static inline void zrj_line_transform(const int *in, int *out, int step, int shift) {
  int round = 1 << (shift - 1);
  int a = (short)(in[0] + in[4]) * 8192, b = (short)(in[0] - in[4]) * 8192;
  int c = in[2] * 10703 + in[6] * 4433, d = in[2] * 4433 - in[6] * 10704;
  int e = (short)(in[7] + in[3]), f = (short)(in[5] + in[1]);
  int g = f * 9633 - e * 6436, h = e * 9633 + f * 6437;
  int even[4] = {a + c, b + d, b - d, a - c};
  int odd[4] = {in[1] * 4926 - in[7] * 7373 + h, in[3] * 4177 - in[5] * 20995 + g,
                in[5] * -4176 - in[3] * 20995 + h, in[7] * -4927 - in[1] * 7373 + g};
  for (int i = 0; i < 4; i++) {
    out[i * step] = zrj_clip16((even[i] + odd[i] + round) >> shift);
    out[(7 - i) * step] = zrj_clip16((even[i] - odd[i] + round) >> shift);
  }
}

static inline void zrj_transform(const ZrJChannel *c, const short *coef,
                                 unsigned char *dst) {
  int in[64], tmp[64];
  int flat = 1;
  for (int k = 0; k < 64; k++) {
    int at = zrj_order[k];
    in[(at & 7) * 8 + (at >> 3)] = coef[at] ? (short)(coef[at] * c->quant[k]) : 0;
    flat &= !coef[at] || at < 8;
  }
  for (int x = 0; x < 8; x++) {
    int *p = in + x * 8;
    if (!(p[1] | p[2] | p[3] | p[4] | p[5] | p[6] | p[7])) {
      int v = flat ? (short)(p[0] * 4) : zrj_clip16(p[0] * 4);
      for (int y = 0; y < 8; y++) {
        tmp[y * 8 + x] = v;
      }
    } else {
      zrj_line_transform(p, tmp + x, 8, 11);
    }
  }
  for (int y = 0; y < 8; y++) {
    int *p = tmp + y * 8;
    unsigned char *q = dst + y * c->stride;
    if (!(p[1] | p[2] | p[3] | p[4] | p[5] | p[6] | p[7])) {
      memset(q, zrj_clip(128 + ((p[0] + 16) >> 5)), 8);
    } else {
      int out[8];
      zrj_line_transform(p, out, 1, 18);
      for (int x = 0; x < 8; x++) {
        q[x] = zrj_clip(128 + out[x]);
      }
    }
  }
}

/* While a progressive file is incomplete, low coefficients are estimated
   from the DC values of 5x5 blocks (T.81 K.8 uses 3x3). The first nine rows
   and the DC row apply while no AC value is known, the last five after. */
static const short zrj_near[15][25] = {
    {-1,  -1, 0,  1,  1, -3,  13, 0,  -13, 3, -3, 38, 0,
     -38, 3,  -3, 13, 0, -13, 3,  -1, -1,  0, 1,  1},
    {-1, -3, -3, -3,  -1,  -1,  13, 38, 13, -1, 0, 0, 0,
     0,  0,  1,  -13, -38, -13, 1,  1,  3,  3,  3, 1},
    {0, 0, 1, 0, 0, 0, 2, 7, 2, 0, 0, -5, -14, -5, 0, 0, 2, 7, 2, 0, 0, 0, 1, 0, 0},
    {-1, 0, 0, 0, 1, 0, 9, 0, -9, 0, 0, 0, 0, 0, 0, 0, -9, 0, 9, 0, 1, 0, 0, 0, -1},
    {0, 0, 0, 0, 0, 0, 2, -5, 2, 0, 1, 7, -14, 7, 1, 0, 2, -5, 2, 0, 0, 0, 0, 0, 0},
    {0, 0, 0, 0, 0, 0, 1, 0, -1, 0, 0, 2, 0, -2, 0, 0, 1, 0, -1, 0, 0, 0, 0, 0, 0},
    {0, 0, 0, 0, 0, 0, 1, -3, 1, 0, 0, 0, 0, 0, 0, 0, -1, 3, -1, 0, 0, 0, 0, 0, 0},
    {0, 0, 0, 0, 0, 0, 1, 0, -1, 0, 0, -3, 0, 3, 0, 0, 1, 0, -1, 0, 0, 0, 0, 0, 0},
    {0, 0, 0, 0, 0, 0, 1, 2, 1, 0, 0, 0, 0, 0, 0, 0, -1, -2, -1, 0, 0, 0, 0, 0, 0},
    {-2, -6, -8, -6, -2, -6, 6,  42, 6,  -6, -8, 42, 152,
     42, -8, -6, 6,  42, 6,  -6, -2, -6, -8, -6, -2},
    {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, -7, 50, 0, -50, 7, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
    {0, 0, -7, 0, 0, 0, 0, 50, 0, 0, 0, 0, 0, 0, 0, 0, 0, -50, 0, 0, 0, 0, 7, 0, 0},
    {0, 0, -1, 0, 0, 0, 0, 13, 0, 0, 0, 0, -24, 0, 0, 0, 0, 13, 0, 0, 0, 0, -1, 0, 0},
    {0, -1, 0, 1,   0, -1, 10, 0, -10, 1, 0,  0, 0,
     0, 0,  1, -10, 0, 10, -1, 0, 1,   0, -1, 0},
    {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 13, -24, 13, -1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
};

/* Every component needs a DC scan and nonzero divisors. */
static inline int zrj_smoothing(ZrJReader *j) {
  int useful = 0;
  for (int i = 0; i < j->n; i++) {
    ZrJChannel *c = &j->channel[i];
    if (!j->progressive || !c->latched || j->known[i][0] < 0 || !c->quant[0]) {
      return 0;
    }
    for (int k = 1; k < 10; k++) {
      if (!c->quant[k]) {
        return 0;
      }
      if (j->scans < 2) {
        j->known[i + 10][k] = -1;
      }
      useful |= j->known[i][k];
    }
  }
  return useful != 0;
}

static inline int zrj_estimate(const short *weight, const int *dc,
                               const unsigned short *quant, int k, int low) {
  int64_t sum = 0, q = quant[k];
  for (int i = 0; i < 25; i++) {
    sum += (int64_t)weight[i] * dc[i];
  }
  sum *= quant[0];
  int x = (int)((q * 128 + (sum < 0 ? -sum : sum)) / (q * 256));
  if (low > 0 && x >= 1 << low) {
    x = (1 << low) - 1;
  }
  return sum < 0 ? -x : x;
}

static inline void zrj_smooth_line(ZrJReader *j, int i, int group, int v,
                                   unsigned char *dst) {
  ZrJChannel *c = &j->channel[i];
  const signed char *known = j->known[group > j->good ? i + 10 : i];
  int end = group + 1 < j->groups ? c->v : c->down - group * c->v;
  int none = 1, dc[25];
  for (int k = 1; k < 10; k++) {
    none &= known[k] == -1;
  }
  /* Rows of blocks around this one. Those past an edge repeat the last. */
  const short *line[5];
  size_t size = (size_t)c->store * 64;
  line[2] = c->coef + (group * c->v + v) * size;
  line[1] = v > 0 || group > 0 ? line[2] - size : line[2];
  line[0] = v > 1 || group > 1 ? line[2] - 2 * size : line[1];
  line[3] = v + 1 < end || group + 1 < j->groups ? line[2] + size : line[2];
  line[4] = v + 2 < end || group + 2 < j->groups ? line[2] + 2 * size : line[3];
  for (int k = 0; k < 25; k++) {
    dc[k] = line[k / 5][0];
  }
  for (int x = 0; x < c->across; x++) {
    short block[64];
    memcpy(block, line[2] + x * 64, sizeof(block));
    for (int k = 0; k < 5; k++) {
      if (!x && c->across > 1) {
        dc[k * 5 + 3] = line[k][64];
      }
      if (x + 2 < c->across) {
        dc[k * 5 + 4] = line[k][(x + 2) * 64];
      }
    }
    for (int k = 1; k < (none ? 10 : 6); k++) {
      if (known[k] && !block[zrj_order[k]]) {
        block[zrj_order[k]] = (short)zrj_estimate(zrj_near[none ? k - 1 : k + 9], dc,
                                                  c->quant, k, known[k]);
      }
    }
    if (none) {
      block[0] = (short)zrj_estimate(zrj_near[9], dc, c->quant, 0, 0);
    }
    zrj_transform(c, block, dst + x * 8);
    for (int k = 0; k < 24; k++) {
      dc[k] = k % 5 < 4 ? dc[k + 1] : dc[k];
    }
  }
}

/* Turn one row of MCUs from stored coefficients into samples. */
static inline void zrj_show(ZrJReader *j, int group) {
  for (int i = 0; i < j->n; i++) {
    ZrJChannel *c = &j->channel[i];
    for (int v = 0; v < c->v && group * c->v + v < c->down; v++) {
      unsigned char *dst = c->plane + (size_t)((group % 2) * c->v + v) * 8 * c->stride;
      if (j->smooth) {
        zrj_smooth_line(j, i, group, v, dst);
        continue;
      }
      const short *coef = c->coef + (size_t)(group * c->v + v) * c->store * 64;
      for (int x = 0; x < c->across; x++) {
        zrj_transform(c, coef + x * 64, dst + x * 8);
      }
    }
  }
}

static inline unsigned char *zrj_samples(ZrJChannel *c, int row) {
  return c->plane + (size_t)(row % (16 * c->v)) * c->stride;
}

/* Halved components wider than two samples blend 3:1 with the nearer
   neighbor, other sizes repeat samples. */
static inline const unsigned char *zrj_enlarge(ZrJChannel *c, int y, int width) {
  const unsigned char *p = zrj_samples(c, y / c->fy), *q = p;
  unsigned char *out = c->line;
  int blend = c->fx == 2 && c->columns > 2, last = c->columns - 1;
  if (c->fy == 2 && (c->fx == 1 || blend)) {
    int row = y / 2 + (y & 1 ? 1 : -1);
    q = row < 0 || row >= c->rows ? p : zrj_samples(c, row);
    if (c->fx == 1) {
      for (int x = 0; x < width; x++) {
        out[x] = (3 * p[x] + q[x] + (y & 1 ? 2 : 1)) >> 2;
      }
      return out;
    }
  } else if (c->fx == 1) {
    return p;
  } else if (!blend || c->fy > 1) {
    for (int x = 0; x < width; x++) {
      out[x] = p[x / c->fx];
    }
    return out;
  }
  for (int x = 0; x < width; x++) {
    int u = x >> 1, a = x & 1 ? (u < last ? u + 1 : u) : (u ? u - 1 : u);
    out[x] = c->fy == 2 ? (9 * p[u] + 3 * p[a] + 3 * q[u] + q[a] + (x & 1 ? 7 : 8)) >> 4
                        : (3 * p[u] + p[a] + (x & 1 ? 2 : 1)) >> 2;
  }
  return out;
}

/* Write one line. Gray fills every color and a missing alpha is opaque. */
static inline void zrj_row(ZrJReader *j, int y, unsigned char *out, int components,
                           int convert) {
  const unsigned char *in[10];
  for (int i = 0; i < j->n; i++) {
    in[i] = zrj_enlarge(&j->channel[i], y, j->width);
  }
  for (int x = 0; x < j->width; x++) {
    int v[4] = {0, 0, 0, 255};
    for (int i = 0; i < j->n && i < 4; i++) {
      v[i] = in[i][x];
    }
    if (j->n == 1) {
      v[1] = v[2] = v[0];
    } else if (convert) {
      int l = v[0], b = v[1] - 128, r = v[2] - 128;
      v[0] = zrj_clip(l + ((91881 * r + 32768) >> 16));
      v[1] = zrj_clip(l + ((-22554 * b - 46802 * r + 32768) >> 16));
      v[2] = zrj_clip(l + ((116130 * b + 32768) >> 16));
      if (j->n == 4) {
        for (int i = 0; i < 3; i++) {
          v[i] = 255 - v[i];
        }
      }
    }
    for (int i = 0; i < components; i++) {
      *out++ = i < 4 ? v[i] : in[i][x];
    }
  }
}
#endif
