#ifndef ZR_JPEG_H
#define ZR_JPEG_H
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
/* T.81 zigzag order and fixed point inverse transform. Each matrix row
   combines the rounded constants of the slow integer Loeffler transform. */
static const unsigned char zrj_order[64] = {
    0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};
static const int zrj_basis[64] = {
    8192,  11363,  10703,  9633,   8192,   6437,  4433,  2260,  8192,   9633,   4433,
    -2259, -8192,  -11362, -10704, -6436,  8192,  6437,  -4433, -11362, -8192,  2261,
    10704, 9633,   8192,   2260,   -10703, -6436, 8192,  9633,  -4433,  -11363, 8192,
    -2260, -10703, 6436,   8192,   -9633,  -4433, 11363, 8192,  -6437,  -4433,  11362,
    -8192, -2261,  10704,  -9633,  8192,   -9633, 4433,  2259,  -8192,  11362,  -10704,
    6436,  8192,   -11363, 10703,  -9633,  8192,  -6437, 4433,  -2260,
};

typedef struct {
  int count[17];
  unsigned char value[256];
} ZrJTable;

typedef struct {
  int id, h, v, q, dc, ac, pred, stride;
  unsigned char *plane;
} ZrJChannel;

typedef struct {
  const unsigned char *p;
  size_t left;
  int width, height, n, h, v, adobe, transform, restart, byte, bits;
  int groups, restart_index;
  int quant[256];
  ZrJTable table[8];
  ZrJChannel channel[4];
} ZrJReader;

static inline int zrj_word(const unsigned char *p) {
  return p[0] * 256 + p[1];
}

static inline int zrj_clip(int x) {
  return x < 0 ? 0 : x > 255 ? 255 : x;
}

static inline int zrj_take(ZrJReader *j, int n) {
  if (n < 0 || (size_t)n > j->left) {
    return 0;
  }
  j->p += n;
  j->left -= n;
  return 1;
}

static inline int zrj_marker(ZrJReader *j) {
  if (!j->left || *j->p != 255) {
    return -1;
  }
  while (j->left && *j->p == 255) {
    zrj_take(j, 1);
  }
  if (!j->left) {
    return -1;
  }
  int m = *j->p;
  zrj_take(j, 1);
  return m;
}

static inline int zrj_segment(ZrJReader *j, int m, const unsigned char *p, int len) {
  if (m == 238 && len >= 12 && !memcmp(p, "Adobe", 5)) {
    j->adobe = 1;
    j->transform = p[11];
  }
  if (m >= 224 && m <= 239) {
    return 1;
  }
  if (m == 254) {
    return 1;
  }
  if (m == 221 && len == 2) {
    j->restart = zrj_word(p);
    return 1;
  }
  if (m == 219 || m == 196) {
    while (len) {
      int t = *p++;
      len--;
      if (m == 219) {
        if (t > 3 || len < 64) {
          return 0;
        }
        for (int i = 0; i < 64; i++) {
          if (!p[i]) {
            return 0;
          }
          j->quant[t * 64 + i] = p[i];
        }
        p += 64;
        len -= 64;
      } else {
        if ((t & ~19) || len < 16) {
          return 0;
        }
        ZrJTable *tab = &j->table[(t & 3) + (t >> 4) * 4];
        int sum = 0, space = 1;
        for (int k = 1; k <= 16; k++) {
          int num = *p++;
          tab->count[k] = num;
          sum += num;
          space = space * 2 - num;
          if (space <= 0) {
            return 0;
          }
        }
        len -= 16;
        if (sum > 256 || sum > len) {
          return 0;
        }
        memcpy(tab->value, p, sum);
        len -= sum;
        p += sum;
      }
    }
    return 1;
  }
  if (m == 192 || m == 193) {
    if (j->n || len < 6 || p[0] != 8) {
      return 0;
    }
    j->height = zrj_word(p + 1);
    j->width = zrj_word(p + 3);
    j->n = p[5];
    if (!j->width || !j->height || (j->n != 1 && j->n != 3 && j->n != 4) ||
        len != 6 + 3 * j->n) {
      return 0;
    }
    for (int i = 0; i < j->n; i++) {
      ZrJChannel *c = &j->channel[i];
      c->id = p[6 + i * 3];
      c->h = p[7 + i * 3] >> 4;
      c->v = p[7 + i * 3] & 15;
      c->q = p[8 + i * 3];
      if (!c->h || !c->v || c->h > 2 || c->v > 2 || c->q > 3) {
        return 0;
      }
      if (c->h > j->h) {
        j->h = c->h;
      }
      if (c->v > j->v) {
        j->v = c->v;
      }
    }
    if (j->n == 1) {
      j->h = j->v = j->channel[0].h = j->channel[0].v = 1;
    }
    return 1;
  }
  if (m != 218 || !j->n || len != 4 + 2 * j->n || *p != j->n || p[len - 3] ||
      p[len - 2] != 63 || p[len - 1]) {
    return 0;
  }
  for (int i = 0; i < j->n; i++) {
    ZrJChannel *c = &j->channel[i];
    if (p[1 + 2 * i] != c->id) {
      return 0;
    }
    int t = p[2 + 2 * i];
    if (t & ~51) {
      return 0;
    }
    c->dc = t >> 4;
    c->ac = 4 + (t & 3);
  }
  return 1;
}

static inline int zrj_bits(ZrJReader *j, int n) {
  int val = 0;
  while (n--) {
    if (!j->bits) {
      if (!j->left) {
        return -1;
      }
      j->byte = *j->p;
      zrj_take(j, 1);
      if (j->byte == 255) {
        if (!j->left || *j->p) {
          return -1;
        }
        zrj_take(j, 1);
      }
      j->bits = 8;
    }
    j->bits--;
    val = val * 2 + ((j->byte >> j->bits) & 1);
  }
  return val;
}

static inline int zrj_symbol(ZrJReader *j, int t) {
  ZrJTable *tab = &j->table[t];
  int code = 0, base = 0;
  for (int k = 1; k <= 16; k++) {
    int b = zrj_bits(j, 1);
    if (b < 0) {
      return -1;
    }
    code = 2 * code + b;
    int count = tab->count[k];
    if (code < count) {
      return tab->value[base + code];
    }
    code -= count;
    base += count;
  }
  return -1;
}

static inline int zrj_block(ZrJReader *j, ZrJChannel *c, unsigned char *dst) {
  int coef[64] = {0};
  int tmp[64];
  int *q = j->quant + 64 * c->q;
  if (!q[0]) {
    return 0;
  }
  for (int k = 0; k < 64; k++) {
    int s = zrj_symbol(j, k ? c->ac : c->dc);
    if (s < 0 || (!k && s > 11)) {
      return 0;
    }
    if (k) {
      if (!s) {
        break;
      }
      k += s >> 4;
      if (k >= 64) {
        return 0;
      }
      s &= 15;
      if (s > 10) {
        return 0;
      }
    }
    int val = zrj_bits(j, s);
    if (val < 0) {
      return 0;
    }
    if (s && val < (1 << (s - 1))) {
      val -= (1 << s) - 1;
    }
    if (!k) {
      val += c->pred;
      if (val < -2048 || val > 2047) {
        return 0;
      }
      c->pred = val;
    }
    coef[zrj_order[k]] = val * q[k];
  }
  for (int pass = 0; pass < 2; pass++) {
    for (int x = 0; x < 8; x++) {
      for (int y = 0; y < 8; y++) {
        int64_t sum = 0;
        for (int i = 0; i < 8; i++) {
          int a = pass ? tmp[8 * x + i] : coef[8 * i + x];
          sum += (int64_t)a * zrj_basis[8 * y + i];
        }
        if (pass) {
          dst[x * c->stride + y] = zrj_clip(128 + ((sum + 131072) >> 18));
        } else {
          tmp[8 * y + x] = (sum + 1024) >> 11;
        }
      }
    }
  }
  return 1;
}

/* Keep two MCU rows. At the last line of a vertically subsampled group
   the next chroma sample is needed, and the previous group can be reused. */
static inline int zrj_prepare(ZrJReader *j) {
  int nx = (j->width + 8 * j->h - 1) / (8 * j->h);
  for (int i = 0; i < j->n; i++) {
    ZrJChannel *c = &j->channel[i];
    if (!j->quant[64 * c->q]) {
      return 0;
    }
    int dc = 0, ac = 0;
    for (int k = 1; k <= 16; k++) {
      dc += j->table[c->dc].count[k];
      ac += j->table[c->ac].count[k];
    }
    if (!dc || !ac) {
      return 0;
    }
    c->stride = nx * 8 * c->h;
    c->plane = malloc(16 * c->v * c->stride);
    if (!c->plane) {
      return 0;
    }
  }
  return 1;
}

static inline int zrj_decode_until(ZrJReader *j, int line) {
  int nx = (j->width + 8 * j->h - 1) / (8 * j->h);
  if (j->v == 2 && line + 1 < j->height) {
    line++;
  }
  while (j->groups <= line / (8 * j->v)) {
    int y = j->groups++;
    int index = y * nx;
    for (int x = 0; x < nx; x++) {
      if (j->restart && index && index % j->restart == 0) {
        j->bits = 0;
        if (zrj_marker(j) != 208 + (j->restart_index++ & 7)) {
          return 0;
        }
        for (int i = 0; i < j->n; i++) {
          j->channel[i].pred = 0;
        }
      }
      index++;
      for (int i = 0; i < j->n; i++) {
        ZrJChannel *c = &j->channel[i];
        for (int v = 0; v < c->v; v++) {
          for (int h = 0; h < c->h; h++) {
            if (!zrj_block(j, c,
                           c->plane + (size_t)((y % 2) * c->v + v) * 8 * c->stride +
                               8 * (x * c->h + h))) {
              return 0;
            }
          }
        }
      }
    }
  }
  return 1;
}

static inline int zrj_sample(ZrJReader *j, ZrJChannel *c, int x, int y) {
  int hx = c->h < j->h, hy = c->v < j->v;
  int u = x >> hx, v = y >> hy;
  int a = u, b = v;
  if (hx && j->width > 4) {
    a += x & 1 ? 1 : -1;
  }
  if (hy) {
    b += y & 1 ? 1 : -1;
  }
  if (a < 0 || a * 2 >= j->width) {
    a = u;
  }
  if (b < 0 || b * 2 >= j->height) {
    b = v;
  }
  unsigned char *p = c->plane + (size_t)(v % (16 * c->v)) * c->stride,
                *q = c->plane + (size_t)(b % (16 * c->v)) * c->stride;
  if (hx && hy && j->width > 4) {
    return (9 * p[u] + 3 * p[a] + 3 * q[u] + q[a] + (x & 1 ? 7 : 8)) >> 4;
  }
  if (hx && hy) {
    return p[u];
  }
  if (hx) {
    return (3 * p[u] + p[a] + (x & 1 ? 2 : 1)) >> 2;
  }
  if (hy) {
    return (3 * p[u] + q[u] + (y & 1 ? 2 : 1)) >> 2;
  }
  return p[u];
}

static inline void zrj_row(ZrJReader *j, int y, unsigned char *out, int components,
                           int convert) {
  for (int x = 0; x < j->width; x++) {
    int v[4] = {0, 0, 0, 255};
    for (int i = 0; i < j->n; i++) {
      v[i] = zrj_sample(j, &j->channel[i], x, y);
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
      *out++ = v[i];
    }
  }
}
#endif
