#ifndef ZR_JPEG_WRITE_H
#define ZR_JPEG_WRITE_H
#include "jpeg.h"
#include "jpeg_tables.h"

/* Baseline interleaved 4:4:4. The caller supplies eight packed rows, with
   the last real row repeated at the bottom edge. */
typedef struct {
  void (*put)(void *, int);
  void *context;
  int quant[128], code[1024], length[1024], pred[3], byte, bits;
} ZrJWriter;

static inline void zrj_put(ZrJWriter *w, int b) {
  w->put(w->context, b & 255);
}

static inline void zrj_short(ZrJWriter *w, int n) {
  zrj_put(w, n >> 8);
  zrj_put(w, n);
}

static inline void zrj_begin(ZrJWriter *w, int m, int n) {
  zrj_put(w, 255);
  zrj_put(w, m);
  zrj_short(w, n + 2);
}

static inline void zrj_jfif(ZrJWriter *w) {
  static const unsigned char jfif[14] = {74, 70, 73, 70, 0, 1, 1, 0, 0, 1, 0, 1, 0, 0};
  zrj_short(w, 65496);
  zrj_begin(w, 224, 14);
  for (int i = 0; i < 14; i++) {
    zrj_put(w, jfif[i]);
  }
}

static inline void zrj_codes(ZrJWriter *w, int index, int id,
                             const unsigned char *table) {
  int n = 0;
  for (int i = 0; i < 16; i++) {
    n += table[i];
  }
  zrj_begin(w, 196, 17 + n);
  zrj_put(w, id);
  for (int i = 0; i < n + 16; i++) {
    zrj_put(w, table[i]);
  }
  int code = 0, k = 16;
  for (int len = 1; len <= 16; len++) {
    for (int i = 0; i < table[len - 1]; i++) {
      int slot = index * 256 + table[k++];
      w->code[slot] = code++;
      w->length[slot] = len;
    }
    code *= 2;
  }
}

static inline void zrj_headers(ZrJWriter *w, int width, int height, int quality) {
  int scale = quality < 50 ? 5000 / quality : 200 - 2 * quality;
  for (int i = 0; i < 2; i++) {
    zrj_begin(w, 219, 65);
    zrj_put(w, i);
    for (int k = 0; k < 64; k++) {
      int q = ((i ? zrj_quant1[k] : zrj_quant0[k]) * scale + 50) / 100;
      q = q < 1 ? 1 : q > 255 ? 255 : q;
      w->quant[i * 64 + k] = q;
      zrj_put(w, q);
    }
  }
  zrj_begin(w, 192, 15);
  zrj_put(w, 8);
  zrj_short(w, height);
  zrj_short(w, width);
  zrj_put(w, 3);
  for (int i = 1; i <= 3; i++) {
    zrj_put(w, i);
    zrj_put(w, 17);
    zrj_put(w, i == 1 ? 0 : 1);
  }
  zrj_codes(w, 0, 0, zrj_huff0);
  zrj_codes(w, 1, 16, zrj_huff16);
  zrj_codes(w, 2, 1, zrj_huff1);
  zrj_codes(w, 3, 17, zrj_huff17);
  zrj_begin(w, 218, 10);
  zrj_put(w, 3);
  for (int i = 1; i <= 3; i++) {
    zrj_put(w, i);
    zrj_put(w, i == 1 ? 0 : 17);
  }
  zrj_put(w, 0);
  zrj_put(w, 63);
  zrj_put(w, 0);
}

static inline void zrj_send(ZrJWriter *w, int val, int n) {
  while (n) {
    n--;
    w->byte = 2 * w->byte + ((val >> n) & 1);
    w->bits++;
    if (w->bits == 8) {
      zrj_put(w, w->byte);
      if (w->byte == 255) {
        zrj_put(w, 0);
      }
      w->byte = 0;
      w->bits = 0;
    }
  }
}

static inline void zrj_emit(ZrJWriter *w, int table, int zeros, int value) {
  int a = value < 0 ? -value : value, n = 0;
  while (a) {
    n++;
    a >>= 1;
  }
  int slot = table * 256 + zeros * 16 + n;
  zrj_send(w, w->code[slot], w->length[slot]);
  zrj_send(w, value < 0 ? value - 1 : value, n);
}

static inline void zrj_encode_block(ZrJWriter *w, int *samples, int channel) {
  int tmp[64], coef[64];
  /* Transpose of the inverse basis. Keep two fractional bits between passes. */
  for (int pass = 0; pass < 2; pass++) {
    for (int x = 0; x < 8; x++) {
      for (int y = 0; y < 8; y++) {
        int sum = 0;
        for (int k = 0; k < 8; k++) {
          sum += (pass ? tmp[k * 8 + x] : samples[x * 8 + k]) * zrj_basis[k * 8 + y];
        }
        if (pass) {
          coef[y * 8 + x] = (sum + 16384) >> 15;
        } else {
          tmp[x * 8 + y] = (sum + 1024) >> 11;
        }
      }
    }
  }
  int table = channel ? 2 : 0, zeros = 0;
  for (int k = 0; k < 64; k++) {
    int v = coef[zrj_order[k]], q = w->quant[(channel ? 64 : 0) + k] * 8;
    v = v < 0 ? -((-v + q / 2) / q) : (v + q / 2) / q;
    if (!k) {
      zrj_emit(w, table, 0, v - w->pred[channel]);
      w->pred[channel] = v;
    } else if (!v) {
      zeros++;
    } else {
      while (zeros >= 16) {
        zrj_emit(w, table + 1, 15, 0);
        zeros -= 16;
      }
      zrj_emit(w, table + 1, zeros, v);
      zeros = 0;
    }
  }
  if (zeros) {
    zrj_emit(w, table + 1, 0, 0);
  }
}

static inline void zrj_encode_rows(ZrJWriter *w, const unsigned char *rows, int width,
                                   int components) {
  for (int left = 0; left < width; left += 8) {
    int samples[192];
    for (int k = 0; k < 64; k++) {
      int x = left + k % 8;
      if (x >= width) {
        x = width - 1;
      }
      const unsigned char *p = rows + ((k / 8) * width + x) * components;
      int r = p[0], g = p[1], b = p[2];
      samples[k] = ((19595 * r + 38470 * g + 7471 * b + 32768) >> 16) - 128;
      samples[64 + k] = (-11059 * r - 21709 * g + 32768 * b + 32767) >> 16;
      samples[128 + k] = (32768 * r - 27439 * g - 5329 * b + 32767) >> 16;
    }
    for (int i = 0; i < 3; i++) {
      zrj_encode_block(w, samples + 64 * i, i);
    }
  }
}

static inline void zrj_end(ZrJWriter *w) {
  if (w->bits) {
    zrj_send(w, 255, 8 - w->bits);
  }
  zrj_short(w, 65497);
}
#endif
