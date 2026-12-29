#ifndef ZR_JPEG_H
#define ZR_JPEG_H
#include "jpeg_segments.h"
#include "jpeg_entropy.h"
#include "jpeg_samples.h"

/* Free the image. The source, the tables and the limits stay. */
static inline void zrj_release(ZrJReader *j) {
  for (int i = 0; i < 10; i++) {
    free(j->channel[i].plane);
    free(j->channel[i].coef);
    j->channel[i].plane = NULL;
    j->channel[i].coef = NULL;
  }
  j->started = j->framed = j->ended = j->scans = j->marker = j->discarded = j->n = 0;
}

/* Check the image and measure it when its first scan begins. */
static inline void zrj_measure(ZrJReader *j) {
  if (j->height > 65500 || j->width > 65500) {
    zrj_report(j, ZRJ_TOO_BIG);
  }
  if (j->precision != 8) {
    zrj_report(j, ZRJ_PRECISION);
  }
  if (j->n > 10) {
    zrj_report(j, ZRJ_COMPONENTS);
  }
  j->h = j->v = 1;
  for (int i = 0; i < j->n; i++) {
    ZrJChannel *c = &j->channel[i];
    if (!c->h || !c->v || c->h > 4 || c->v > 4) {
      zrj_report(j, ZRJ_SAMPLING);
    }
    j->h = c->h > j->h ? c->h : j->h;
    j->v = c->v > j->v ? c->v : j->v;
  }
  j->groups = (j->height + 8 * j->v - 1) / (8 * j->v);
  j->multiple = j->progressive || j->scan_n < j->n;
  j->context_rows = 0;
  for (int i = 0; i < j->n; i++) {
    ZrJChannel *c = &j->channel[i];
    c->across = (j->width * c->h + 8 * j->h - 1) / (8 * j->h);
    c->down = (j->height * c->v + 8 * j->v - 1) / (8 * j->v);
    c->columns = (j->width * c->h + j->h - 1) / j->h;
    c->rows = (j->height * c->v + j->v - 1) / j->v;
    c->store = (c->across + c->h - 1) / c->h * c->h;
    c->stride = c->store * 8;
    c->fx = j->h / c->h;
    c->fy = j->v / c->v;
    c->latched = 0;
    memset(c->quant, 0, sizeof(c->quant));
    if (c->fy == 2 && (c->fx == 1 || (c->fx == 2 && c->columns > 2))) {
      j->context_rows = 1;
    }
  }
}

/* Read up to the first scan. Without an image the result is 0. */
static inline int zrj_header(ZrJReader *j) {
  if (zrj_segments(j)) {
    zrj_measure(j);
    return 1;
  }
  if (j->framed) {
    zrj_report(j, ZRJ_NO_SCAN);
  }
  return 0;
}

/* Decode one row of whole MCUs. Files with one scan go straight to samples
   and never keep more than one MCU of coefficients. */
static inline void zrj_group(ZrJReader *j) {
  int alone = j->scan_n == 1, lines = 1;
  if (alone) {
    ZrJChannel *c = &j->channel[j->scan[0]];
    int left = c->down - j->group * c->v;
    lines = left < c->v ? left : c->v;
  }
  for (int y = 0; y < lines; y++) {
    for (int x = 0; x < j->wide; x++) {
      int b = 0;
      for (int i = 0; i < j->scan_n; i++) {
        ZrJChannel *c = &j->channel[j->scan[i]];
        int h = alone ? 1 : c->h, v = alone ? 1 : c->v;
        for (int k = 0; k < h * v; k++, b++) {
          j->block[b] = j->mcu + 64 * b;
          if (j->multiple) {
            j->block[b] =
                c->coef +
                ((size_t)(j->group * c->v + y + k / h) * c->store + x * h + k % h) * 64;
          }
        }
      }
      if (!j->multiple) {
        memset(j->mcu, 0, sizeof(short) * 64 * b);
      }
      if (!j->empty) {
        j->good = j->group;
      }
      zrj_mcu(j);
      b = 0;
      for (int i = 0; i < j->scan_n && !j->multiple; i++) {
        ZrJChannel *c = &j->channel[j->scan[i]];
        int h = alone ? 1 : c->h, v = alone ? 1 : c->v;
        for (int k = 0; k < h * v; k++, b++) {
          int column = x * h + k % h, row = y + k / h;
          if (column < c->across && j->group * c->v + row < c->down) {
            zrj_transform(c, j->block[b],
                          c->plane +
                              (size_t)((j->group % 2) * c->v + row) * 8 * c->stride +
                              column * 8);
          }
        }
      }
    }
  }
  j->group++;
}

/* Read the segments after a scan, and begin the next one if there is one. */
static inline void zrj_next_scan(ZrJReader *j) {
  if (!zrj_segments(j)) {
    j->ended = 1;
    return;
  }
  if (!j->multiple) {
    zrj_report(j, ZRJ_END_EXPECTED);
  }
  zrj_begin_scan(j);
}

static inline void zrj_default_table(ZrJReader *j, int index, const unsigned char *p) {
  ZrJTable *t = &j->table[index];
  if (t->set) {
    return;
  }
  int sum = 0;
  t->set = 1;
  for (int i = 1; i <= 16; i++) {
    t->count[i] = p[i - 1];
    sum += p[i - 1];
  }
  memset(t->value, 0, sizeof(t->value));
  memcpy(t->value, p + 16, sum);
}

/* Two rows of MCUs hold every sample that enlarging needs. Files with
   several scans also store all coefficients and are read to their end. */
static inline void zrj_prepare(ZrJReader *j) {
  for (int i = 0; i < j->n; i++) {
    ZrJChannel *c = &j->channel[i];
    if (j->h % c->h || j->v % c->v) {
      zrj_report(j, ZRJ_FRACTION);
    }
  }
  if (j->arithmetic) {
    zrj_report(j, ZRJ_ARITHMETIC);
  }
  if (!j->progressive) {
    zrj_default_table(j, 0, zrj_huff0);
    zrj_default_table(j, 4, zrj_huff16);
    zrj_default_table(j, 1, zrj_huff1);
    zrj_default_table(j, 5, zrj_huff17);
  }
  for (int i = 0; i < j->n; i++) {
    ZrJChannel *c = &j->channel[i];
    size_t size = (size_t)16 * c->v * c->stride;
    c->plane = malloc(size + j->width);
    c->line = c->plane + size;
    if (c->plane && j->multiple) {
      uint64_t blocks = (uint64_t)c->store * ((c->down + c->v - 1) / c->v * c->v);
      if (blocks < SIZE_MAX / 128) {
        c->coef = calloc((size_t)blocks, 128);
      }
    }
    if (!c->plane || (j->multiple && !c->coef)) {
      zrj_report(j, ZRJ_MEMORY);
    }
  }
  memset(j->known, -1, sizeof(j->known));
  j->shown = j->good = j->smooth = 0;
  zrj_begin_scan(j);
  if (j->multiple) {
    while (!j->ended) {
      if (j->group < j->groups) {
        zrj_group(j);
      } else {
        zrj_next_scan(j);
      }
    }
    j->smooth = zrj_smoothing(j);
  }
}

/* Make the samples for a line. Enlarging the last lines of a row of MCUs
   needs the next row. */
static inline void zrj_decode_until(ZrJReader *j, int line) {
  int group = (line + (j->context_rows ? j->v : 0)) / (8 * j->v);
  while (j->shown <= group && j->shown < j->groups) {
    if (j->multiple) {
      zrj_show(j, j->shown);
    } else {
      zrj_group(j);
    }
    j->shown++;
  }
}

static inline void zrj_finish(ZrJReader *j) {
  while (!j->ended) {
    zrj_next_scan(j);
  }
}
#endif
