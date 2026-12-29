#ifndef ZR_JPEG_ENTROPY_H
#define ZR_JPEG_ENTROPY_H
#include "jpeg_segments.h"

/* T.81 Annex C and F: turn code lengths into a table for decoding. */
static inline ZrJCode *zrj_ready(ZrJReader *j, int ac, int index) {
  ZrJTable *t = &j->table[(index & 3) + 4 * ac];
  ZrJCode *c = &j->code[(index & 3) + 4 * ac];
  if (index > 3 || !t->set) {
    zrj_report(j, ZRJ_NO_HUFFMAN);
  }
  int next = 0, place = 0;
  for (int i = 0; i < 256; i++) {
    c->lookup[i] = 9 << 8;
  }
  for (int i = 1; i <= 16; i++) {
    int n = t->count[i];
    c->max[i] = n ? next + n - 1 : -1;
    c->offset[i] = place - next;
    if (next + n >= 1 << i) {
      zrj_report(j, ZRJ_HUFFMAN_TABLE); /* no code may have only one bits */
    }
    for (int k = 0; k < n && i <= 8; k++) {
      for (int m = 0; m < 1 << (8 - i); m++) {
        c->lookup[((next + k) << (8 - i)) + m] = i << 8 | t->value[place + k];
      }
    }
    place += n;
    next = (next + n) * 2;
  }
  c->max[17] = 0xfffff;
  c->offset[17] = 0;
  c->value = t->value;
  for (int i = 0; i < place && !ac; i++) {
    if (t->value[i] > 15) {
      zrj_report(j, ZRJ_HUFFMAN_TABLE);
    }
  }
  return c;
}

/* Load as many bytes as libjpeg does: what is loaded when a scan ends is
   not counted as extra data. A marker ends the data. After it come zeros,
   with one warning for each part of the scan. */
static inline void zrj_fill(ZrJReader *j, int need) {
  while (!j->marker && j->bits < 57) {
    int c = zrj_byte(j);
    if (c == 255) {
      do {
        c = zrj_byte(j);
      } while (c == 255);
      if (c) {
        j->marker = c;
        break;
      }
      c = 255;
    }
    j->buffer = j->buffer << 8 | (unsigned)c;
    j->bits += 8;
  }
  if (j->marker && need > j->bits) {
    if (!j->empty) {
      zrj_report(j, ZRJ_SCAN_SHORT);
      j->empty = 1;
    }
    j->buffer <<= 57 - j->bits;
    j->bits = 57;
  }
}

/* Far from the end of the data six bytes are loaded at a time. After a
   marker the block is read again with zrj_fill. */
static inline void zrj_fill_fast(ZrJReader *j) {
  for (int i = 0; i < 6; i++) {
    int c = *j->p;
    if (c == 255 && j->p[1]) {
      j->hit = 1;
      c = 0;
    } else {
      int size = c == 255 ? 2 : 1;
      j->p += size;
      j->left -= size;
    }
    j->buffer = j->buffer << 8 | (unsigned)c;
    j->bits += 8;
  }
}

static inline int zrj_take(ZrJReader *j, int n) {
  j->bits -= n;
  return (int)(j->buffer >> j->bits) & ((1 << n) - 1);
}

static inline int zrj_bits(ZrJReader *j, int n) {
  if (j->fast) {
    if (j->bits <= 16) {
      zrj_fill_fast(j);
    }
  } else if (j->bits < n) {
    zrj_fill(j, n);
  }
  return zrj_take(j, n);
}

static inline int zrj_symbol(ZrJReader *j, const ZrJCode *c) {
  int n = 9;
  if (j->fast) {
    if (j->bits <= 16) {
      zrj_fill_fast(j);
    }
  } else if (j->bits < 8) {
    zrj_fill(j, 0);
    n = j->bits < 8 ? 1 : 9;
  }
  if (n == 9) {
    int found = c->lookup[(int)(j->buffer >> (j->bits - 8)) & 255];
    if (found >> 8 < 9) {
      j->bits -= found >> 8;
      return found & 255;
    }
  }
  if (!j->fast && j->bits < n) {
    zrj_fill(j, n);
  }
  int code = zrj_take(j, n);
  while (code > c->max[n]) {
    if (!j->fast && !j->bits) {
      zrj_fill(j, 1);
    }
    code = code * 2 + zrj_take(j, 1);
    n++;
  }
  if (n > 16) {
    if (!j->fast) {
      zrj_report(j, ZRJ_BAD_CODE);
    }
    return 0;
  }
  return c->value[code + c->offset[n]];
}

/* Read the n bits of a value and restore its sign. */
static inline int zrj_value(ZrJReader *j, int n) {
  if (!n) {
    return 0;
  }
  int x = zrj_bits(j, n);
  return x < 1 << (n - 1) ? x - (1 << n) + 1 : x;
}

static inline void zrj_sequential(ZrJReader *j) {
  for (int b = 0; b < j->blocks; b++) {
    int at = j->member[b];
    const ZrJChannel *c = &j->channel[j->scan[at]];
    const ZrJCode *ac = &j->code[4 + c->ac];
    short *block = j->block[b];
    int dc = zrj_value(j, zrj_symbol(j, &j->code[c->dc]));
    j->pred[at] = (int)((unsigned)j->pred[at] + (unsigned)dc);
    block[0] = (short)j->pred[at];
    for (int k = 1; k < 64; k++) {
      int s = zrj_symbol(j, ac), skip = s >> 4;
      s &= 15;
      if (s) {
        k += skip;
        block[zrj_order[k]] = (short)zrj_value(j, s);
      } else if (skip == 15) {
        k += 15;
      } else {
        break;
      }
    }
  }
}

static inline void zrj_dc_first(ZrJReader *j) {
  for (int b = 0; b < j->blocks; b++) {
    int at = j->member[b];
    int dc = zrj_value(j, zrj_symbol(j, &j->code[j->channel[j->scan[at]].dc]));
    int64_t sum = (int64_t)j->pred[at] + dc;
    if (sum != (int)sum) {
      zrj_report(j, ZRJ_COEFFICIENT);
    }
    j->pred[at] = (int)sum;
    j->block[b][0] = (short)((unsigned)j->pred[at] << j->low);
  }
}

/* The band is empty in this block and in 2^n + extra - 1 blocks after it. */
static inline int zrj_run(ZrJReader *j, int n) {
  return (1 << n) + (n ? zrj_bits(j, n) : 0);
}

static inline void zrj_ac_first(ZrJReader *j) {
  if (j->run) {
    j->run--;
    return;
  }
  const ZrJCode *ac = &j->code[4 + j->channel[j->scan[0]].ac];
  for (int k = j->first; k <= j->last; k++) {
    int s = zrj_symbol(j, ac), skip = s >> 4;
    s &= 15;
    if (s) {
      k += skip;
      j->block[0][zrj_order[k]] = (short)((unsigned)zrj_value(j, s) << j->low);
    } else if (skip == 15) {
      k += 15;
    } else {
      j->run = zrj_run(j, skip) - 1;
      break;
    }
  }
}

/* A known coefficient gets one more bit away from zero. */
static inline void zrj_refine(ZrJReader *j, short *x) {
  if (zrj_bits(j, 1) && !(*x & (1 << j->low))) {
    *x = (short)(*x + (*x >= 0 ? 1 << j->low : -(1 << j->low)));
  }
}

static inline void zrj_ac_refine(ZrJReader *j) {
  const ZrJCode *ac = &j->code[4 + j->channel[j->scan[0]].ac];
  short *block = j->block[0];
  int k = j->first;
  for (; k <= j->last && !j->run; k++) {
    int s = zrj_symbol(j, ac), skip = s >> 4, fresh = 0;
    s &= 15;
    if (s) {
      if (s != 1) {
        zrj_report(j, ZRJ_BAD_CODE);
      }
      fresh = zrj_bits(j, 1) ? 1 << j->low : -(1 << j->low);
    } else if (skip != 15) {
      j->run = zrj_run(j, skip);
      break;
    }
    do {
      short *x = &block[zrj_order[k]];
      if (*x) {
        zrj_refine(j, x);
      } else if (--skip < 0) {
        break;
      }
      k++;
    } while (k <= j->last);
    if (fresh) {
      block[zrj_order[k]] = (short)fresh;
    }
  }
  if (j->run) {
    for (; k <= j->last; k++) {
      if (block[zrj_order[k]]) {
        zrj_refine(j, &block[zrj_order[k]]);
      }
    }
    j->run--;
  }
}

static inline void zrj_restart(ZrJReader *j) {
  j->discarded += j->bits / 8;
  j->bits = 0;
  zrj_restart_marker(j);
  memset(j->pred, 0, sizeof(j->pred));
  j->run = 0;
  j->restarts = j->restart;
  if (!j->marker) {
    j->empty = 0;
  }
}

/* Decode the blocks of one MCU into j->block. */
static inline void zrj_mcu(ZrJReader *j) {
  if (j->restart && !j->restarts) {
    zrj_restart(j);
  }
  j->restarts--;
  if (j->progressive && !j->first && j->high) {
    for (int b = 0; b < j->blocks; b++) {
      if (zrj_bits(j, 1)) {
        j->block[b][0] |= (short)(1 << j->low);
      }
    }
    return;
  }
  if (j->empty) {
    return;
  }
  if (j->progressive) {
    if (!j->first) {
      zrj_dc_first(j);
    } else if (j->high) {
      zrj_ac_refine(j);
    } else {
      zrj_ac_first(j);
    }
    return;
  }
  if (!j->restart && !j->marker && j->left >= (size_t)512 * j->blocks) {
    const unsigned char *p = j->p;
    size_t left = j->left;
    uint64_t buffer = j->buffer;
    int bits = j->bits, pred[4];
    memcpy(pred, j->pred, sizeof(pred));
    j->fast = 1;
    j->hit = 0;
    zrj_sequential(j);
    j->fast = 0;
    if (!j->hit) {
      return;
    }
    j->p = p;
    j->left = left;
    j->buffer = buffer;
    j->bits = bits;
    memcpy(j->pred, pred, sizeof(pred));
  }
  zrj_sequential(j);
}

/* T.81 allows only some orders of progressive scans. A wrong order is a
   warning, and impossible limits are an error. */
static inline void zrj_progress(ZrJReader *j) {
  int first = j->first, last = j->last;
  if ((first ? first > last || last > 63 || j->scan_n != 1 : last) ||
      (j->high && j->low != j->high - 1) || j->low > 13) {
    zrj_report(j, ZRJ_PROGRESSION);
  }
  for (int i = 0; i < j->scan_n; i++) {
    signed char *known = j->known[j->scan[i]], *before = j->known[j->scan[i] + 10];
    if (first && known[0] < 0) {
      zrj_report(j, ZRJ_SCAN_ORDER);
    }
    for (int k = first ? 1 : 0; k <= (last > 9 ? last : 9); k++) {
      before[k] = j->scans > 1 ? known[k] : 0;
    }
    for (int k = first; k <= last; k++) {
      if (j->high != (known[k] < 0 ? 0 : known[k])) {
        zrj_report(j, ZRJ_SCAN_ORDER);
      }
      known[k] = j->low;
    }
  }
}

/* Lay out the scan and make its tables ready. */
static inline void zrj_begin_scan(ZrJReader *j) {
  j->group = 0;
  j->blocks = 1;
  j->member[0] = 0;
  j->wide = j->channel[j->scan[0]].across;
  if (j->scan_n > 1) {
    j->wide = (j->width + 8 * j->h - 1) / (8 * j->h);
    j->blocks = 0;
    for (int i = 0; i < j->scan_n; i++) {
      ZrJChannel *c = &j->channel[j->scan[i]];
      if (j->blocks + c->h * c->v > 10) {
        zrj_report(j, ZRJ_MCU_SIZE);
      }
      for (int k = 0; k < c->h * c->v; k++) {
        j->member[j->blocks++] = i;
      }
    }
  }
  for (int i = 0; i < j->scan_n; i++) {
    ZrJChannel *c = &j->channel[j->scan[i]];
    if (!c->latched) {
      if (c->q > 3 || !j->quant_set[c->q]) {
        zrj_report(j, ZRJ_NO_QUANT);
      }
      memcpy(c->quant, j->quant + 64 * c->q, sizeof(c->quant));
      c->latched = 1;
    }
  }
  if (j->progressive) {
    zrj_progress(j);
  } else if (j->first || j->last != 63 || j->high || j->low) {
    zrj_report(j, ZRJ_NOT_SEQUENTIAL);
  }
  for (int i = 0; i < j->scan_n; i++) {
    ZrJChannel *c = &j->channel[j->scan[i]];
    if (!j->progressive || (!j->first && !j->high)) {
      zrj_ready(j, 0, c->dc);
    }
    if (!j->progressive || j->first) {
      zrj_ready(j, 1, c->ac);
    }
  }
  memset(j->pred, 0, sizeof(j->pred));
  j->bits = j->empty = j->run = 0;
  j->buffer = 0;
  j->restarts = j->restart;
}
#endif
