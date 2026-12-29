#ifndef ZIRAN_RASTER_PNG_CORE_H
#define ZIRAN_RASTER_PNG_CORE_H
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

/* State shared by the reader and the writer: chunk framing with CRC, scan line
 * geometry and the callbacks of the embedding API. */
enum {
  ZRP_HAVE_IHDR = 1,
  ZRP_HAVE_PLTE = 2,
  ZRP_HAVE_IDAT = 4,
  ZRP_AFTER_IDAT = 8,
  ZRP_HAVE_IEND = 16,
  ZRP_TEXT = 200,
  ZRP_BLOCK = 8192
};

typedef struct {
  uint8_t name[5];
  uint8_t *data;
  size_t size;
  uint8_t location;
} ZrPngChunk;

typedef struct {
  ZrPngChunk *items;
  int count;
} ZrPngChunks;

typedef struct {
  void *host;
  void (*transfer)(void *host, uint8_t *bytes, size_t size);
  void (*fail)(void *host, const char *message); /* never returns */
  void (*warn)(void *host, const char *message);
  z_stream stream;
  int stream_open, stream_busy, stream_ended, level;
  uint32_t name, crc;
  uint32_t width, height;
  unsigned depth, color, interlaced, channels, bits; /* bits of a whole pixel */
  int mode, ready;
  /* The current pass, its size and the next line in it. */
  int pass;
  uint32_t y, lines, columns;
  uint8_t *row, *prior, *trial, *best, *wide;
  uint8_t block[ZRP_BLOCK];
  /* Reading */
  uint32_t left; /* bytes of the open IDAT chunk */
  size_t limit;
  unsigned cache, seen, colors, clear_count, highest;
  uint8_t palette[768], clear[256];
  unsigned key[3];
  int expand, swap, deinterlace, keep_default, rule_count;
  uint8_t *rules; /* a name and its handling in every five bytes */
  uint8_t *data;
  ZrPngChunks *chunks;
  /* Writing */
  unsigned filters;
} ZrPng;

static const uint8_t zrp_signature[8] = {137, 80, 78, 71, 13, 10, 26, 10};
/* The first pixel and the step of every Adam7 pass. */
static const uint8_t zrp_left[7] = {0, 4, 0, 2, 0, 1, 0};
static const uint8_t zrp_dx[7] = {8, 8, 4, 4, 2, 2, 1};
static const uint8_t zrp_top[7] = {0, 0, 4, 0, 2, 0, 1};
static const uint8_t zrp_dy[7] = {8, 8, 8, 4, 4, 2, 2};

static inline uint32_t zrp_span(uint32_t size, unsigned first, unsigned step) {
  return (size + step - 1 - first) / step;
}

static inline uint32_t zrp_be16(const uint8_t *p) {
  return (uint32_t)p[0] << 8 | p[1];
}

static inline uint32_t zrp_be32(const uint8_t *p) {
  return zrp_be16(p) << 16 | zrp_be16(p + 2);
}

static inline void zrp_put32(uint8_t *p, uint32_t word) {
  p[0] = word >> 24;
  p[1] = word >> 16;
  p[2] = word >> 8;
  p[3] = word;
}

#define ZRP_NAME(a, b, c, d)                                                           \
  ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))

static inline size_t zrp_bytes(unsigned bits, uint32_t width) {
  return bits >= 8 ? (size_t)width * (bits >> 3) : ((size_t)width * bits + 7) >> 3;
}

/* Prefix a message with the chunk it is about. */
static inline void zrp_text(const ZrPng *p, const char *message, char *out) {
  static const char digits[] = "0123456789ABCDEF";
  for (int shift = 24; shift >= 0; shift -= 8) {
    unsigned c = p->name >> shift & 255;
    if (c < 65 || c > 122 || (c > 90 && c < 97)) {
      *out++ = '[';
      *out++ = digits[c >> 4];
      *out++ = digits[c & 15];
      *out++ = ']';
    } else {
      *out++ = (char)c;
    }
  }
  *out++ = ':';
  *out++ = ' ';
  size_t n = strlen(message);
  n = n < ZRP_TEXT - 5 ? n : ZRP_TEXT - 5;
  memcpy(out, message, n);
  out[n] = 0;
}

static inline void zrp_chunk_fail(ZrPng *p, const char *message) {
  char text[ZRP_TEXT + 18];
  zrp_text(p, message, text);
  p->fail(p->host, text);
}

static inline void zrp_chunk_warn(ZrPng *p, const char *message) {
  char text[ZRP_TEXT + 18];
  zrp_text(p, message, text);
  p->warn(p->host, text);
}

/* The compressor explains most failures; name the others. */
static inline const char *zrp_reason(const ZrPng *p, int status) {
  if (p->stream.msg) {
    return p->stream.msg;
  }
  switch (status) {
  case Z_STREAM_END:
    return "unexpected end of LZ stream";
  case Z_NEED_DICT:
    return "missing LZ dictionary";
  case Z_ERRNO:
    return "zlib IO error";
  case Z_STREAM_ERROR:
    return "bad parameters to zlib";
  case Z_DATA_ERROR:
    return "damaged LZ stream";
  case Z_MEM_ERROR:
    return "insufficient memory";
  case Z_BUF_ERROR:
    return "truncated";
  case Z_VERSION_ERROR:
    return "unsupported zlib version";
  default:
    return "unexpected zlib return code";
  }
}

static inline unsigned zrp_channels(unsigned color) {
  return color == 3 ? 1 : (color & 2 ? 3 : 1) + (color >> 2 & 1);
}

/* Report every problem of the header before failing. */
static inline void zrp_check_header(ZrPng *p, uint32_t width, uint32_t height,
                                    int depth, int color, int interlace,
                                    int compression, int filter) {
  const char *wrong[12];
  int count = 0;
  if (!width) {
    wrong[count++] = "Image width is zero in IHDR";
  }
  if (width > INT32_MAX) {
    wrong[count++] = "Invalid image width in IHDR";
  }
  if (width > 1000000) {
    wrong[count++] = "Image width exceeds user limit in IHDR";
  }
  if (!height) {
    wrong[count++] = "Image height is zero in IHDR";
  }
  if (height > INT32_MAX) {
    wrong[count++] = "Invalid image height in IHDR";
  }
  if (height > 1000000) {
    wrong[count++] = "Image height exceeds user limit in IHDR";
  }
  if (depth != 1 && depth != 2 && depth != 4 && depth != 8 && depth != 16) {
    wrong[count++] = "Invalid bit depth in IHDR";
  }
  if (color < 0 || color == 1 || color == 5 || color > 6) {
    wrong[count++] = "Invalid color type in IHDR";
  }
  if ((color == 3 && depth > 8) ||
      ((color == 2 || color == 4 || color == 6) && depth < 8)) {
    wrong[count++] = "Invalid color type/bit depth combination in IHDR";
  }
  if (interlace >= 2) {
    wrong[count++] = "Unknown interlace method in IHDR";
  }
  if (compression) {
    wrong[count++] = "Unknown compression method in IHDR";
  }
  if (filter) {
    wrong[count++] = "Unknown filter method in IHDR";
  }
  for (int i = 0; i < count; i++) {
    p->warn(p->host, wrong[i]);
  }
  if (filter && p->mode & ZRP_HAVE_IHDR) {
    p->warn(p->host, "Invalid filter method in IHDR");
  }
  if (count) {
    p->fail(p->host, "Invalid IHDR data");
  }
}

/* Move to the next pass with pixels. A caller that lets the codec interlace
 * goes through all lines of the image in each pass. */
static inline void zrp_enter_pass(ZrPng *p, int pass) {
  p->y = 0;
  for (p->pass = pass; p->pass < 7; p->pass++) {
    p->columns = p->width;
    p->lines = p->height;
    if (!p->interlaced) {
      return;
    }
    p->columns = zrp_span(p->width, zrp_left[p->pass], zrp_dx[p->pass]);
    if (p->deinterlace) {
      return;
    }
    p->lines = zrp_span(p->height, zrp_top[p->pass], zrp_dy[p->pass]);
    if (p->columns && p->lines) {
      return;
    }
  }
}

/* Count a line. Returns 1 after the last one of the image. */
static inline int zrp_next_line(ZrPng *p) {
  if (++p->y < p->lines) {
    return 0;
  }
  if (p->interlaced) {
    zrp_enter_pass(p, p->pass + 1);
    if (p->pass < 7) {
      if (p->prior) {
        memset(p->prior, 0, zrp_bytes(p->bits, p->width) + 1);
      }
      return 0;
    }
  }
  return 1;
}

/* A pass handled by the codec leaves out some lines of the image. */
static inline int zrp_skipped(const ZrPng *p) {
  return p->interlaced && p->deinterlace &&
         (!p->columns || p->y % zrp_dy[p->pass] != zrp_top[p->pass]);
}

static inline unsigned zrp_sample(const uint8_t *row, unsigned depth, uint32_t x) {
  uint32_t bit = x * depth;
  return row[bit >> 3] >> (8 - depth - (bit & 7)) & ((1u << depth) - 1);
}

static inline void zrp_set_sample(uint8_t *row, unsigned depth, uint32_t x,
                                  unsigned value) {
  uint32_t bit = x * depth;
  unsigned shift = 8 - depth - (bit & 7), mask = ((1u << depth) - 1) << shift;
  row[bit >> 3] = (uint8_t)((row[bit >> 3] & ~mask) | value << shift);
}

static inline unsigned zrp_paeth(int a, int b, int c) {
  int pa = b - c, pb = a - c, pc = pa + pb;
  pa = pa < 0 ? -pa : pa;
  pb = pb < 0 ? -pb : pb;
  pc = pc < 0 ? -pc : pc;
  return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

static inline void zrp_close(ZrPng *p) {
  free(p->row);
  free(p->prior);
  free(p->trial);
  free(p->best);
  free(p->wide);
  free(p->rules);
  free(p->data);
  p->row = p->prior = p->trial = p->best = p->wide = p->rules = p->data = NULL;
}
#endif
