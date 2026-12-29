#ifndef ZR_JPEG_SEGMENTS_H
#define ZR_JPEG_SEGMENTS_H
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "jpeg_tables.h"

/* What a reader reports. The numbers are libjpeg's message codes. An error
   (below ZRJ_WARNING) must not return; decoding goes on after a warning. */
enum {
  ZRJ_ARITHMETIC = 1,
  ZRJ_COMPONENT_ID = 5,
  ZRJ_COEFFICIENT = 6,
  ZRJ_HUFFMAN_TABLE = 8,
  ZRJ_LENGTH = 11,
  ZRJ_MCU_SIZE = 13,
  ZRJ_PRECISION = 15,
  ZRJ_PROGRESSION = 16,
  ZRJ_SAMPLING = 18,
  ZRJ_STATE = 20,
  ZRJ_COMPONENTS = 26,
  ZRJ_COLORS = 27,
  ZRJ_HUFFMAN_INDEX = 30,
  ZRJ_QUANT_INDEX = 31,
  ZRJ_EMPTY = 32,
  ZRJ_END_EXPECTED = 35,
  ZRJ_FRACTION = 38,
  ZRJ_TOO_BIG = 41,
  ZRJ_NO_DATA = 42,
  ZRJ_NO_HUFFMAN = 50,
  ZRJ_NO_IMAGE = 51,
  ZRJ_NO_QUANT = 52,
  ZRJ_NO_START = 53,
  ZRJ_MEMORY = 54,
  ZRJ_SECOND_FRAME = 58,
  ZRJ_NO_SCAN = 59,
  ZRJ_FRAME_KIND = 60,
  ZRJ_SECOND_START = 61,
  ZRJ_NO_FRAME = 62,
  ZRJ_LINES_LEFT = 67,
  ZRJ_MARKER = 68,
  ZRJ_WARNING = 114,
  ZRJ_ADOBE = 114,
  ZRJ_SCAN_ORDER = 115,
  ZRJ_EXTRA_BYTES = 116,
  ZRJ_SCAN_SHORT = 117,
  ZRJ_BAD_CODE = 118,
  ZRJ_JFIF_VERSION = 119,
  ZRJ_END_OF_FILE = 120,
  ZRJ_RESTART = 121,
  ZRJ_NOT_SEQUENTIAL = 122,
  ZRJ_NO_LINES_LEFT = 123,
  ZRJ_PROFILE = 127
};

typedef struct {
  int set;
  unsigned char count[17], value[256];
} ZrJTable;

/* A Huffman table made ready for one scan. lookup holds the length and the
   symbol for every start of 8 bits, and length 9 for longer codes. */
typedef struct {
  int max[18], offset[18];
  unsigned short lookup[256];
  const unsigned char *value;
} ZrJCode;

typedef struct {
  int id, h, v, q, dc, ac;
  int across, down;         /* blocks */
  int store;                /* blocks of storage in a row */
  int columns, rows;        /* samples */
  int fx, fy, stride;       /* enlargement and bytes in a row */
  int latched;              /* quant holds the table of the first scan */
  unsigned short quant[64]; /* zigzag order */
  short *coef;
  unsigned char *plane, *line;
} ZrJChannel;

typedef struct {
  const unsigned char *p;
  size_t left;
  void (*report)(void *context, int code);
  /* Returns room for the first `kept` bytes of an APPn or COM segment. */
  unsigned char *(*save)(void *context, int marker, unsigned size, unsigned kept);
  void *context;
  unsigned limits[17];
  int marker, discarded; /* a marker read ahead, bytes passed over */
  int started, framed, ended;
  int precision, width, height, n, h, v;
  int progressive, arithmetic, jfif, adobe, transform, restart;
  int multiple, groups; /* several scans, rows of whole MCUs */
  unsigned short quant[256];
  int quant_set[4];
  ZrJTable table[8];
  ZrJCode code[8];
  ZrJChannel channel[10];

  /* The current scan. */
  int scans, scan_n, scan[4], first, last, high, low;
  int wide, tall, blocks, member[10], group, good;
  int pred[4], run, restarts, next_restart, empty, fast, hit;
  uint64_t buffer;
  int bits;
  short *block[10], mcu[640];

  /* Known bits of every coefficient, now and before the latest scan. */
  signed char known[20][64];
  int smooth, context_rows, shown;
} ZrJReader;

/* T.81 zigzag order. Damaged data can reach 15 places past the end. */
static const unsigned char zrj_order[80] = {
    0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33,
    40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36,
    29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54,
    47, 55, 62, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63};
static const unsigned char zrj_end_of_image[2] = {255, 217};

static inline void zrj_report(ZrJReader *j, int code) {
  j->report(j->context, code);
}

/* The data ends in as many end markers as the reader asks for. */
static inline void zrj_refill(ZrJReader *j) {
  zrj_report(j, ZRJ_END_OF_FILE);
  j->p = zrj_end_of_image;
  j->left = 2;
}

static inline int zrj_byte(ZrJReader *j) {
  if (!j->left) {
    zrj_refill(j);
  }
  j->left--;
  return *j->p++;
}

static inline int zrj_word(ZrJReader *j) {
  int high = zrj_byte(j);
  return high * 256 + zrj_byte(j);
}

static inline void zrj_skip(ZrJReader *j, int size) {
  if (size <= 0) {
    return;
  }
  while ((size_t)size > j->left) {
    size -= j->left;
    zrj_refill(j);
  }
  j->p += size;
  j->left -= size;
}

static inline void zrj_next_marker(ZrJReader *j) {
  int c;
  for (;;) {
    while (zrj_byte(j) != 255) {
      j->discarded++;
    }
    do {
      c = zrj_byte(j);
    } while (c == 255);
    if (c) {
      break;
    }
    j->discarded += 2;
  }
  if (j->discarded) {
    zrj_report(j, ZRJ_EXTRA_BYTES);
    j->discarded = 0;
  }
  j->marker = c;
}

static inline void zrj_start(ZrJReader *j) {
  if (j->started) {
    zrj_report(j, ZRJ_SECOND_START);
  }
  j->restart = j->jfif = j->adobe = j->transform = 0;
  j->started = 1;
}

static inline void zrj_frame(ZrJReader *j, int progressive, int arithmetic) {
  j->progressive = progressive;
  j->arithmetic = arithmetic;
  int size = zrj_word(j);
  j->precision = zrj_byte(j);
  j->height = zrj_word(j);
  j->width = zrj_word(j);
  j->n = zrj_byte(j);
  if (j->framed) {
    zrj_report(j, ZRJ_SECOND_FRAME);
  }
  if (!j->height || !j->width || !j->n) {
    zrj_report(j, ZRJ_EMPTY);
  }
  if (size != 8 + 3 * j->n) {
    zrj_report(j, ZRJ_LENGTH);
  }
  for (int i = 0; i < j->n; i++) {
    int id = zrj_byte(j), sampling = zrj_byte(j), q = zrj_byte(j);
    if (i < 10) {
      ZrJChannel *c = &j->channel[i];
      c->id = id;
      c->h = sampling >> 4;
      c->v = sampling & 15;
      c->q = q;
    }
  }
  j->framed = 1;
}

static inline void zrj_scan(ZrJReader *j) {
  if (!j->framed) {
    zrj_report(j, ZRJ_NO_FRAME);
  }
  int size = zrj_word(j), n = zrj_byte(j);
  if (size != n * 2 + 6 || n < 1 || n > 4) {
    zrj_report(j, ZRJ_LENGTH);
  }
  j->scan_n = n;
  for (int i = 0; i < 4; i++) {
    j->scan[i] = -1;
  }
  for (int i = 0; i < n; i++) {
    int id = zrj_byte(j), tables = zrj_byte(j), k = 0;
    while (k < j->n && k < 4 && (id != j->channel[k].id || j->scan[k] >= 0)) {
      k++;
    }
    for (int m = 0; m < i; m++) {
      if (j->scan[m] == k) {
        k = 4;
      }
    }
    if (k == j->n || k == 4) {
      zrj_report(j, ZRJ_COMPONENT_ID);
    }
    j->scan[i] = k;
    j->channel[k].dc = tables >> 4;
    j->channel[k].ac = tables & 15;
  }
  j->first = zrj_byte(j);
  j->last = zrj_byte(j);
  int bits = zrj_byte(j);
  j->high = bits >> 4;
  j->low = bits & 15;
  j->next_restart = 0;
  j->scans++;
}

static inline void zrj_huffman(ZrJReader *j) {
  int size = zrj_word(j) - 2;
  while (size > 16) {
    ZrJTable t = {0};
    int index = zrj_byte(j), sum = 0;
    for (int i = 1; i <= 16; i++) {
      t.count[i] = zrj_byte(j);
      sum += t.count[i];
    }
    size -= 17;
    if (sum > 256 || sum > size) {
      zrj_report(j, ZRJ_HUFFMAN_TABLE);
    }
    for (int i = 0; i < sum; i++) {
      t.value[i] = zrj_byte(j);
    }
    size -= sum;
    if (index & ~19) {
      zrj_report(j, ZRJ_HUFFMAN_INDEX);
    }
    t.set = 1;
    j->table[(index & 3) + (index >> 4) * 4] = t;
  }
  if (size) {
    zrj_report(j, ZRJ_LENGTH);
  }
}

static inline void zrj_quantizer(ZrJReader *j) {
  int size = zrj_word(j) - 2;
  while (size > 0) {
    int index = zrj_byte(j), wide = index >> 4;
    index &= 15;
    if (index > 3) {
      zrj_report(j, ZRJ_QUANT_INDEX);
    }
    j->quant_set[index] = 1;
    for (int i = 0; i < 64; i++) {
      j->quant[index * 64 + i] = wide ? zrj_word(j) : zrj_byte(j);
    }
    size -= wide ? 129 : 65;
  }
  if (size) {
    zrj_report(j, ZRJ_LENGTH);
  }
}

/* APPn and COM: keep what the program asked for, and read JFIF and Adobe. */
static inline void zrj_extra(ZrJReader *j) {
  int m = j->marker, size = zrj_word(j) - 2;
  unsigned limit = j->limits[m == 254 ? 16 : m - 224];
  unsigned char start[14], *out = start;
  int kept = size < 0 ? 0 : size;
  if (limit && size >= 0) {
    kept = limit < (unsigned)size ? (int)limit : size;
    out = j->save(j->context, m, size, kept);
  } else if (limit || (m != 224 && m != 238)) {
    kept = 0;
  } else if (kept > 14) {
    kept = 14;
  }
  for (int i = 0; i < kept; i++) {
    out[i] = zrj_byte(j);
  }
  if (m == 224 && kept >= 14 && !memcmp(out, "JFIF", 5)) {
    j->jfif = 1;
    if (out[5] != 1) {
      zrj_report(j, ZRJ_JFIF_VERSION);
    }
  }
  if (m == 238 && kept >= 12 && !memcmp(out, "Adobe", 5)) {
    j->adobe = 1;
    j->transform = out[11];
  }
  zrj_skip(j, size - kept);
}

/* Read segments up to the next scan (1) or the end of the image (0). */
static inline int zrj_segments(ZrJReader *j) {
  for (;;) {
    if (!j->marker) {
      if (j->started) {
        zrj_next_marker(j);
      } else {
        int a = zrj_byte(j), b = zrj_byte(j);
        if (a != 255 || b != 216) {
          zrj_report(j, ZRJ_NO_START);
        }
        j->marker = 216;
      }
    }
    int m = j->marker;
    if (m == 216) {
      zrj_start(j);
    } else if (m == 192 || m == 193) {
      zrj_frame(j, 0, 0);
    } else if (m == 194 || m == 201 || m == 202) {
      zrj_frame(j, m != 201, m != 194);
    } else if (m == 218) {
      zrj_scan(j);
      j->marker = 0;
      return 1;
    } else if (m == 217) {
      j->marker = 0;
      return 0;
    } else if (m == 196) {
      zrj_huffman(j);
    } else if (m == 219) {
      zrj_quantizer(j);
    } else if (m == 221) {
      if (zrj_word(j) != 4) {
        zrj_report(j, ZRJ_LENGTH);
      }
      j->restart = zrj_word(j);
    } else if (m == 254 || (m >= 224 && m <= 239)) {
      zrj_extra(j);
    } else if (m == 204 || m == 220) {
      zrj_skip(j, zrj_word(j) - 2);
    } else if (m >= 192 && m <= 207) {
      zrj_report(j, ZRJ_FRAME_KIND);
    } else if (m != 1 && (m < 208 || m > 215)) {
      zrj_report(j, ZRJ_MARKER);
    }
    j->marker = 0;
  }
}

/* Read the restart marker that is due. If another marker is there, either
   pass over it, look further, or leave it and treat this part as empty. */
static inline void zrj_restart_marker(ZrJReader *j) {
  if (!j->marker) {
    zrj_next_marker(j);
  }
  if (j->marker == 208 + j->next_restart) {
    j->marker = 0;
  } else {
    zrj_report(j, ZRJ_RESTART);
    for (;;) {
      int ahead = (j->marker - 208 - j->next_restart) & 7;
      if (j->marker >= 192 &&
          (j->marker < 208 || j->marker > 215 || ahead == 1 || ahead == 2)) {
        break;
      }
      if (j->marker >= 192 && ahead < 6) {
        j->marker = 0;
        break;
      }
      zrj_next_marker(j);
    }
  }
  j->next_restart = (j->next_restart + 1) & 7;
}
#endif
