#ifndef ZIRAN_RASTER_PNG_READ_H
#define ZIRAN_RASTER_PNG_READ_H
#include "png_core.h"

/* A PNG reader for lines in order. It keeps two lines and one compressed block,
 * besides the metadata the caller asks for. */
enum { ZRP_KEEP_DEFAULT, ZRP_KEEP_NEVER, ZRP_KEEP_SAFE, ZRP_KEEP_ALWAYS };

enum { ZRP_ANY = 65535, ZRP_LIMITED = 65534 };

/* Where the chunks of the standard may stand and how long they may be. */
static const struct {
  char name[5];
  uint8_t before, after, repeats;
  uint16_t shortest, longest;
} zrp_known[] = {
    {"IHDR", 1, 0, 0, 13, 13},
    {"PLTE", 0, 1, 1, 0, ZRP_ANY},
    {"IEND", 0, 8, 0, 0, ZRP_ANY},
    {"tRNS", 4, 1, 0, 0, 256},
    {"cHRM", 6, 1, 0, 32, 32},
    {"gAMA", 6, 1, 0, 4, 4},
    {"iCCP", 6, 1, 0, 14, ZRP_ANY},
    {"sBIT", 6, 1, 0, 1, 4},
    {"sRGB", 6, 1, 0, 1, 1},
    {"cICP", 6, 1, 0, 4, 4},
    {"mDCV", 6, 1, 0, 24, 24},
    {"eXIf", 0, 1, 0, 4, ZRP_LIMITED},
    {"cLLI", 6, 1, 0, 8, 8},
    {"tEXt", 0, 1, 1, 2, ZRP_ANY},
    {"zTXt", 0, 1, 1, 14, ZRP_LIMITED},
    {"iTXt", 0, 1, 1, 6, ZRP_ANY},
    {"bKGD", 4, 1, 0, 1, 6},
    {"hIST", 2, 1, 0, 0, 1024},
    {"pHYs", 4, 1, 0, 9, 9},
    {"sPLT", 4, 1, 1, 3, ZRP_ANY},
    {"tIME", 0, 1, 0, 7, 7},
    {"oFFs", 4, 1, 0, 9, 9},
    {"pCAL", 4, 1, 0, 14, ZRP_ANY},
    {"sCAL", 4, 1, 0, 4, ZRP_LIMITED},
};

enum { ZRP_KNOWN = sizeof zrp_known / sizeof *zrp_known };

static inline int zrp_find(uint32_t name) {
  for (int i = 0; i < ZRP_KNOWN; i++) {
    if (zrp_be32((const uint8_t *)zrp_known[i].name) == name) {
      return i;
    }
  }
  return -1;
}

static inline int zrp_has(const ZrPng *p, uint32_t name) {
  return p->seen >> zrp_find(name) & 1;
}

static inline int zrp_ancillary(const ZrPng *p) {
  return p->name >> 29 & 1;
}

static inline void zrp_take(ZrPng *p, uint8_t *bytes, size_t size) {
  if (size) {
    p->transfer(p->host, bytes, size);
    p->crc = (uint32_t)crc32(p->crc, bytes, (uInt)size);
  }
}

/* Leave the chunk. A wrong sum is fatal in a chunk that the image needs. */
static inline int zrp_leave(ZrPng *p, uint32_t skip, int optional) {
  uint8_t rest[1024];
  while (skip) {
    uint32_t n = skip < sizeof rest ? skip : sizeof rest;
    zrp_take(p, rest, n);
    skip -= n;
  }
  p->transfer(p->host, rest, 4);
  if (zrp_be32(rest) == p->crc) {
    return 1;
  }
  if (!optional && !zrp_ancillary(p)) {
    zrp_chunk_fail(p, "CRC error");
  }
  zrp_chunk_warn(p, "CRC error");
  return 0;
}

static inline uint32_t zrp_enter(ZrPng *p) {
  uint8_t head[8];
  p->transfer(p->host, head, 8);
  uint32_t size = zrp_be32(head);
  p->name = zrp_be32(head + 4);
  if (size > INT32_MAX) {
    p->fail(p->host, "PNG unsigned integer out of range");
  }
  p->crc = (uint32_t)crc32(0, head + 4, 4);
  for (int i = 4; i < 8; i++) {
    unsigned letter = head[i] & ~32u;
    if (letter < 65 || letter > 90 || (i == 6 && head[i] & 32)) {
      zrp_chunk_fail(p, "bad header (invalid type)");
    }
  }
  return size;
}

static inline void zrp_open_stream(ZrPng *p) {
  p->stream.next_in = NULL;
  p->stream.avail_in = 0;
  int status =
      p->stream_open ? inflateReset2(&p->stream, 0) : inflateInit2(&p->stream, 0);
  if (status != Z_OK) {
    p->fail(p->host, zrp_reason(p, status));
  }
  p->stream_open = 1;
  p->stream_busy = 0;
}

static inline int zrp_inflate(ZrPng *p, int flush) {
  if (!p->stream_busy && p->stream.avail_in) {
    if (*p->stream.next_in >> 4 > 7) {
      p->stream.msg = (char *)"invalid window size (libpng)";
      return Z_DATA_ERROR;
    }
    p->stream_busy = 1;
  }
  return inflate(&p->stream, flush);
}

/* Compressed text is checked and dropped. */
static inline const char *zrp_check_text(ZrPng *p, uint8_t *bytes, uint32_t size,
                                         uint32_t prefix) {
  if (p->limit < (size_t)prefix + 1) {
    return "insufficient memory";
  }
  size_t room = p->limit - prefix - 1;
  zrp_open_stream(p);
  p->stream.next_in = bytes + prefix;
  p->stream.avail_in = size - prefix;
  int status;
  do {
    uint8_t text[1024];
    size_t n = room < sizeof text ? room : sizeof text;
    p->stream.next_out = text;
    p->stream.avail_out = (uInt)n;
    status = zrp_inflate(p, room > n ? Z_NO_FLUSH : Z_FINISH);
    room -= n - p->stream.avail_out;
  } while (status == Z_OK);
  p->stream.next_out = NULL;
  if (status != Z_STREAM_END) {
    return zrp_reason(p, status);
  }
  if (p->stream.avail_in) {
    zrp_chunk_warn(p, "extra compressed data");
  }
  return NULL;
}

static inline uint32_t zrp_string(const uint8_t *bytes, uint32_t at, uint32_t size) {
  while (at < size && bytes[at]) {
    at++;
  }
  return at;
}

/* What the length alone shows to be wrong. */
static inline const char *zrp_wrong_size(const ZrPng *p, uint32_t size) {
  switch (p->name) {
  case ZRP_NAME('s', 'B', 'I', 'T'):
    return size != (p->color == 3 ? 3 : p->channels) ? "bad length" : NULL;
  case ZRP_NAME('t', 'R', 'N', 'S'):
    if (p->color & 4) {
      return "invalid with alpha channel";
    }
    if (p->color == 3 && !(p->mode & ZRP_HAVE_PLTE)) {
      return "out of place";
    }
    return (p->color == 3 ? !size || size > p->colors : size != (p->color ? 6 : 2))
               ? "invalid"
               : NULL;
  case ZRP_NAME('b', 'K', 'G', 'D'):
    if (p->color == 3 && !(p->mode & ZRP_HAVE_PLTE)) {
      return "out of place";
    }
    return size != (p->color == 3 ? 1 : p->color & 2 ? 6 : 2) ? "invalid" : NULL;
  case ZRP_NAME('h', 'I', 'S', 'T'):
    return size != p->colors * 2 ? "invalid" : NULL;
  default:
    return NULL;
  }
}

/* What the bytes show to be wrong. The transparent colors are the only ones that
 * change the image. */
static inline const char *zrp_wrong_data(ZrPng *p, uint8_t *b, uint32_t size) {
  unsigned top = (1u << p->depth) - 1;
  uint32_t at;
  switch (p->name) {
  case ZRP_NAME('t', 'R', 'N', 'S'):
    if (p->color == 3) {
      memcpy(p->clear, b, size);
      p->clear_count = size;
      return NULL;
    }
    p->clear_count = 1;
    for (unsigned i = 0; i < size / 2; i++) {
      p->key[i] = zrp_be16(b + 2 * i);
    }
    if (p->key[0] > top || (p->color && (p->key[1] > top || p->key[2] > top))) {
      p->warn(p->host, "tRNS chunk has out-of-range samples for bit_depth");
    }
    return NULL;
  case ZRP_NAME('g', 'A', 'M', 'A'):
    return b[0] > 127 ? "invalid" : NULL;
  case ZRP_NAME('c', 'H', 'R', 'M'):
    for (at = 0; at < 32; at += 4) {
      if (zrp_be32(b + at) == 0x80000000u) {
        return "invalid";
      }
    }
    return NULL;
  case ZRP_NAME('s', 'B', 'I', 'T'):
    for (at = 0; at < size; at++) {
      if (!b[at] || b[at] > (p->color == 3 ? 8 : p->depth)) {
        return "invalid";
      }
    }
    return NULL;
  case ZRP_NAME('s', 'R', 'G', 'B'):
    return b[0] > 3 ? "invalid" : NULL;
  case ZRP_NAME('c', 'I', 'C', 'P'):
    if (b[2]) {
      p->warn(p->host, "Invalid cICP matrix coefficients");
    }
    return NULL;
  case ZRP_NAME('c', 'L', 'L', 'I'):
    if (b[0] > 127 || b[4] > 127) {
      zrp_chunk_warn(p, "cLLI light level exceeds PNG limit");
    }
    return NULL;
  case ZRP_NAME('m', 'D', 'C', 'V'):
    if (b[16] > 127 || b[20] > 127) {
      zrp_chunk_warn(p, "mDCV display light level exceeds PNG limit");
    }
    return NULL;
  case ZRP_NAME('e', 'X', 'I', 'f'):
    return zrp_be32(b) != 0x49492A00 && zrp_be32(b) != 0x4D4D002A ? "invalid" : NULL;
  case ZRP_NAME('b', 'K', 'G', 'D'):
    if (p->color == 3) {
      return b[0] >= p->colors ? "invalid index" : NULL;
    }
    if (p->depth > 8) {
      return NULL;
    }
    if (p->color & 2) {
      return b[0] || b[2] || b[4] ? "invalid color" : NULL;
    }
    return b[0] || b[1] > top ? "invalid gray level" : NULL;
  case ZRP_NAME('h', 'I', 'S', 'T'):
    if (!p->colors) {
      p->warn(p->host, "Invalid palette size, hIST allocation skipped");
    }
    return NULL;
  case ZRP_NAME('t', 'I', 'M', 'E'):
    if (!b[2] || b[2] > 12 || !b[3] || b[3] > 31 || b[4] > 23 || b[5] > 59 ||
        b[6] > 60) {
      p->warn(p->host, "Ignoring invalid time value");
    }
    return NULL;
  case ZRP_NAME('z', 'T', 'X', 't'):
    at = zrp_string(b, 0, size);
    return at < 1 || at > 79 ? "bad keyword"
           : at + 3 > size   ? "truncated"
           : b[at + 1]       ? "unknown compression type"
                             : zrp_check_text(p, b, size, at + 2);
  case ZRP_NAME('i', 'T', 'X', 't'): {
    at = zrp_string(b, 0, size);
    if (at < 1 || at > 79) {
      return "bad keyword";
    }
    if (at + 5 > size) {
      return "truncated";
    }
    int packed = b[at + 1];
    if (packed > 1 || (packed && b[at + 2])) {
      return "bad compression info";
    }
    at = zrp_string(b, at + 3, size) + 1;
    at = zrp_string(b, at, size) + 1;
    if (packed ? at >= size : at > size) {
      return "truncated";
    }
    return packed ? zrp_check_text(p, b, size, at) : NULL;
  }
  default:
    return NULL;
  }
}

/* Returns whether the chunk counts as seen. */
static inline int zrp_metadata(ZrPng *p, int index, uint32_t size) {
  int palette = p->name == ZRP_NAME('s', 'P', 'L', 'T');
  int text = !palette && (p->name & 0xffffff) == ZRP_NAME(0, 'T', 'X', 't');
  text |= p->name == ZRP_NAME('t', 'E', 'X', 't');
  if (text || palette) {
    if (p->cache == 1) {
      zrp_leave(p, size, 0);
      return 0;
    }
    if (p->cache && --p->cache == 1) {
      if (palette) {
        p->warn(p->host, "No space in chunk cache for sPLT");
      }
      zrp_leave(p, size, 0);
      if (text) {
        zrp_chunk_warn(p, "no space in chunk cache");
      }
      return 0;
    }
  }
  const char *wrong = zrp_wrong_size(p, size);
  if (!wrong && zrp_known[index].longest == ZRP_ANY && size >= p->limit) {
    wrong = "out of memory";
  }
  if (!wrong && !(p->data = malloc((size_t)size + 1))) {
    wrong = "out of memory";
  }
  if (wrong) {
    zrp_leave(p, size, 0);
  } else {
    zrp_take(p, p->data, size);
    if (!zrp_leave(p, 0, 0)) {
      free(p->data);
      p->data = NULL;
      return 0;
    }
    if (palette) {
      uint32_t at = zrp_string(p->data, 0, size) + 1;
      if (at > size - 2) {
        p->warn(p->host, "malformed sPLT chunk");
      } else if ((size - at - 1) % (p->data[at] == 8 ? 6 : 10)) {
        p->warn(p->host, "sPLT chunk has bad length");
      }
    } else {
      wrong = zrp_wrong_data(p, p->data, size);
    }
    free(p->data);
    p->data = NULL;
  }
  if (wrong) {
    zrp_chunk_warn(p, wrong);
  }
  return !wrong;
}

static inline void zrp_header(ZrPng *p) {
  uint8_t b[13];
  p->mode |= ZRP_HAVE_IHDR;
  zrp_take(p, b, 13);
  zrp_leave(p, 0, 0);
  if (b[0] > 127 || b[4] > 127) {
    p->fail(p->host, "PNG unsigned integer out of range");
  }
  p->width = zrp_be32(b);
  p->height = zrp_be32(b + 4);
  p->depth = b[8];
  p->color = b[9];
  p->interlaced = b[12];
  zrp_check_header(p, p->width, p->height, b[8], b[9], b[12], b[10], b[11]);
  p->channels = zrp_channels(p->color);
  p->bits = p->channels * p->depth;
}

static inline void zrp_palette(ZrPng *p, uint32_t size) {
  int needed = p->color == 3;
  const char *wrong = NULL;
  if (p->mode & ZRP_HAVE_PLTE) {
    wrong = "duplicate";
  } else if (p->mode & ZRP_HAVE_IDAT) {
    wrong = "out of place";
  } else if (!(p->color & 2)) {
    wrong = "ignored in grayscale PNG";
  } else if (size > 768 || size % 3) {
    wrong = "invalid";
  } else if (!needed && (zrp_has(p, ZRP_NAME('t', 'R', 'N', 'S')) ||
                         zrp_has(p, ZRP_NAME('b', 'K', 'G', 'D')))) {
    wrong = "out of place";
  }
  if (wrong) {
    zrp_leave(p, size, !needed);
    if (needed) {
      zrp_chunk_fail(p, wrong);
    }
    zrp_chunk_warn(p, wrong);
    return;
  }
  uint32_t most = 3u << (needed ? p->depth : 8), used = size < most ? size : most;
  zrp_take(p, p->palette, used);
  zrp_leave(p, size - used, !needed);
  p->mode |= ZRP_HAVE_PLTE;
  if (!size) {
    p->fail(p->host, "Invalid palette");
  }
  p->colors = used / 3;
}

/* Skip a chunk or hand it to the caller as it stands. */
static inline void zrp_unknown(ZrPng *p, uint32_t size, int keep) {
  if (!keep) {
    keep = p->keep_default;
  }
  if (keep == ZRP_KEEP_ALWAYS || (keep == ZRP_KEEP_SAFE && zrp_ancillary(p))) {
    p->data = size && size <= p->limit ? malloc(size) : NULL;
    if (size && !p->data) {
      zrp_leave(p, size, 0);
      zrp_chunk_warn(p, "unknown chunk exceeds memory limits");
    } else {
      zrp_take(p, p->data, size);
      zrp_leave(p, 0, 0); /* a wrong sum only warns */
      if (p->cache == 2) {
        p->cache = 1;
        zrp_chunk_warn(p, "no space in chunk cache");
      } else if (p->cache != 1) {
        if (p->cache) {
          p->cache--;
        }
        int location = p->mode & (ZRP_HAVE_IHDR | ZRP_HAVE_PLTE | ZRP_AFTER_IDAT);
        if (!location) {
          p->fail(p->host, "invalid location in png_set_unknown_chunks");
        }
        ZrPngChunks *list = p->chunks;
        ZrPngChunk *grown = realloc(list->items, (list->count + 1) * sizeof *grown);
        if (grown) {
          list->items = grown;
          ZrPngChunk *chunk = grown + list->count++;
          zrp_put32(chunk->name, p->name);
          chunk->name[4] = 0;
          chunk->data = p->data;
          chunk->size = size;
          chunk->location = location & 8 ? 8 : location & 2 ? 2 : 1;
          p->data = NULL;
          return;
        }
        zrp_chunk_warn(p, "too many unknown chunks");
      }
      free(p->data);
      p->data = NULL;
    }
  } else {
    zrp_leave(p, size, 0);
  }
  if (!zrp_ancillary(p)) {
    zrp_chunk_fail(p, "unhandled critical chunk");
  }
}

static inline int zrp_rule(const ZrPng *p, uint32_t name) {
  for (int i = p->rule_count; i-- > 0;) {
    if (zrp_be32(p->rules + 5 * i) == name) {
      return p->rules[5 * i + 4];
    }
  }
  return ZRP_KEEP_DEFAULT;
}

static inline void zrp_chunk(ZrPng *p, uint32_t size) {
  int index = zrp_find(p->name);
  int framing = index == 0 || index == 2;
  int keep = framing ? 0 : zrp_rule(p, p->name);
  if (index < 0 || keep) {
    zrp_unknown(p, size, keep);
    if (index == 1) {
      p->mode |= ZRP_HAVE_PLTE;
    }
    return;
  }
  const char *wrong = NULL;
  if (index && !(p->mode & ZRP_HAVE_IHDR)) {
    zrp_chunk_fail(p, "missing IHDR");
  }
  if (p->mode & zrp_known[index].before ||
      (p->mode & zrp_known[index].after) != zrp_known[index].after) {
    wrong = "out of place";
  } else if (!zrp_known[index].repeats && p->seen >> index & 1) {
    wrong = "duplicate";
  } else if (size < zrp_known[index].shortest) {
    wrong = "too short";
  } else if (zrp_known[index].longest == ZRP_LIMITED ? size > p->limit : 0) {
    wrong = "length exceeds libpng limit";
  } else if (zrp_known[index].longest < ZRP_LIMITED &&
             size > zrp_known[index].longest) {
    wrong = "too long";
  }
  if (wrong) {
    if (!zrp_ancillary(p)) {
      zrp_chunk_fail(p, wrong);
    }
    zrp_leave(p, size, 0);
    zrp_chunk_warn(p, wrong);
    return;
  }
  if (!index) {
    zrp_header(p);
  } else if (index == 1) {
    zrp_palette(p, size);
  } else if (index == 2) {
    p->mode |= ZRP_AFTER_IDAT | ZRP_HAVE_IEND;
    if (size) {
      zrp_chunk_warn(p, "invalid");
    }
    zrp_leave(p, size, 1);
  } else if (!zrp_metadata(p, index, size)) {
    return;
  }
  p->seen |= 1u << index;
}

/* Read up to the image data. */
static inline void zrp_read_info(ZrPng *p, ZrPngChunks *chunks) {
  uint8_t head[8];
  p->chunks = chunks;
  p->transfer(p->host, head, 8);
  if (memcmp(head, zrp_signature, 8)) {
    p->fail(p->host, memcmp(head, zrp_signature, 4)
                         ? "Not a PNG file"
                         : "PNG file corrupted by ASCII conversion");
  }
  for (;;) {
    uint32_t size = zrp_enter(p);
    if (p->name != ZRP_NAME('I', 'D', 'A', 'T')) {
      zrp_chunk(p, size);
      continue;
    }
    if (!(p->mode & ZRP_HAVE_IHDR)) {
      zrp_chunk_fail(p, "Missing IHDR before IDAT");
    }
    if (p->color == 3 && !(p->mode & ZRP_HAVE_PLTE)) {
      zrp_chunk_fail(p, "Missing PLTE before IDAT");
    }
    p->mode |= ZRP_HAVE_IDAT;
    p->left = size;
    return;
  }
}

/* The pixel format after the transformations. */
static inline void zrp_output_format(const ZrPng *p, unsigned *color, unsigned *depth) {
  *color = p->color;
  *depth = p->depth;
  if (p->expand) {
    *color = p->color == 3 ? 2 : p->color;
    *color |= p->clear_count ? 4 : 0;
    *depth = p->depth < 8 ? 8 : p->depth;
  }
}

static inline unsigned zrp_output_bits(const ZrPng *p) {
  unsigned color, depth;
  zrp_output_format(p, &color, &depth);
  return zrp_channels(color) * depth;
}

static inline void zrp_start(ZrPng *p) {
  size_t size = zrp_bytes(p->bits, p->width) + 1;
  p->row = malloc(size);
  p->prior = calloc(1, size);
  if (p->interlaced && p->deinterlace) {
    p->wide = malloc(zrp_bytes(zrp_output_bits(p), p->width));
  }
  if (!p->row || !p->prior || (p->interlaced && p->deinterlace && !p->wide)) {
    p->fail(p->host, "Out of memory");
  }
  zrp_enter_pass(p, 0);
  zrp_open_stream(p);
  p->ready = 1;
}

/* Inflate SIZE bytes, or without OUT whatever is left after the last line. */
static inline void zrp_image_data(ZrPng *p, uint8_t *out, size_t size) {
  uint8_t extra[1024];
  size_t surplus = 0;
  p->stream.next_out = out;
  p->stream.avail_out = (uInt)size;
  for (;;) {
    if (!p->stream.avail_in) {
      while (!p->left) {
        zrp_leave(p, 0, 0);
        p->left = zrp_enter(p);
        if (p->name != ZRP_NAME('I', 'D', 'A', 'T')) {
          p->fail(p->host, "Not enough image data");
        }
      }
      uint32_t n = p->left < ZRP_BLOCK ? p->left : ZRP_BLOCK;
      n = n < p->limit ? n : (uint32_t)p->limit;
      zrp_take(p, p->block, n);
      p->left -= n;
      p->stream.next_in = p->block;
      p->stream.avail_in = n;
    }
    if (!out) {
      p->stream.next_out = extra;
      p->stream.avail_out = sizeof extra;
    }
    int status = zrp_inflate(p, Z_NO_FLUSH);
    if (!out) {
      surplus += sizeof extra - p->stream.avail_out;
    }
    if (status == Z_STREAM_END) {
      p->mode |= ZRP_AFTER_IDAT;
      p->stream_ended = 1;
      if (p->stream.avail_in || p->left) {
        zrp_chunk_warn(p, "Extra compressed data");
      }
      break;
    }
    if (status != Z_OK) {
      if (out) {
        zrp_chunk_fail(p, zrp_reason(p, status));
      }
      zrp_chunk_warn(p, zrp_reason(p, status));
      return;
    }
    if (out ? !p->stream.avail_out : !surplus) {
      break;
    }
  }
  if (out && p->stream.avail_out) {
    p->fail(p->host, "Not enough image data");
  }
  if (surplus) {
    zrp_chunk_warn(p, "Too much image data");
  }
}

/* Pass over what is left of the image, all of it when no line was read. */
static inline void zrp_finish_image(ZrPng *p) {
  if (p->ready && !p->stream_ended) {
    zrp_image_data(p, NULL, 0);
  }
  p->mode |= ZRP_AFTER_IDAT;
  p->stream_ended = 1;
  if (p->ready != 2) {
    p->ready = 2;
    p->stream.next_in = NULL;
    p->stream.avail_in = 0;
    zrp_leave(p, p->left, 0);
    p->left = 0;
  }
}

static inline void zrp_unfilter(ZrPng *p, size_t size, unsigned filter) {
  uint8_t *row = p->row + 1;
  const uint8_t *above = p->prior + 1;
  size_t step = p->bits < 8 ? 1 : p->bits >> 3, i;
  switch (filter) {
  case 1:
    for (i = step; i < size; i++) {
      row[i] = (uint8_t)(row[i] + row[i - step]);
    }
    break;
  case 2:
    for (i = 0; i < size; i++) {
      row[i] = (uint8_t)(row[i] + above[i]);
    }
    break;
  case 3:
    for (i = 0; i < step && i < size; i++) {
      row[i] = (uint8_t)(row[i] + (above[i] >> 1));
    }
    for (; i < size; i++) {
      row[i] = (uint8_t)(row[i] + ((above[i] + row[i - step]) >> 1));
    }
    break;
  case 4:
    for (i = 0; i < step && i < size; i++) {
      row[i] = (uint8_t)(row[i] + above[i]);
    }
    for (; i < size; i++) {
      row[i] = (uint8_t)(row[i] + zrp_paeth(row[i - step], above[i], above[i - step]));
    }
    break;
  }
}

/* Turn a stored line into the format of zrp_output_format. */
static inline void zrp_transform(const ZrPng *p, const uint8_t *in, uint32_t width,
                                 uint8_t *out) {
  size_t size = zrp_bytes(zrp_output_bits(p), width);
  uint8_t *next = out;
  if (!p->expand || (p->depth >= 8 && p->color != 3 && !p->clear_count)) {
    /* Bits after the last pixel stay as they are in OUT. */
    unsigned rest = p->bits < 8 ? (p->bits * width) & 7 : 0;
    unsigned keep = rest ? out[size - 1] & (255u >> rest) : 0;
    memcpy(out, in, size);
    if (rest) {
      out[size - 1] = (uint8_t)((out[size - 1] & ~(255u >> rest)) | keep);
    }
  } else if (p->color == 3) {
    for (uint32_t x = 0; x < width; x++) {
      unsigned index = p->depth == 8 ? in[x] : zrp_sample(in, p->depth, x);
      const uint8_t *color = p->palette + 3 * index;
      *next++ = color[0];
      *next++ = color[1];
      *next++ = color[2];
      if (p->clear_count) {
        *next++ = index < p->clear_count ? p->clear[index] : 255;
      }
    }
  } else if (p->depth == 16) {
    size_t bytes = p->bits >> 3;
    for (uint32_t x = 0; x < width; x++) {
      int clear = 1;
      for (size_t i = 0; i < bytes; i += 2, in += 2) {
        clear &= zrp_be16(in) == p->key[i >> 1];
        *next++ = in[0];
        *next++ = in[1];
      }
      *next++ = clear ? 0 : 255;
      *next++ = clear ? 0 : 255;
    }
  } else if (p->color == 2) {
    for (uint32_t x = 0; x < width; x++, in += 3, next += 4) {
      next[0] = in[0];
      next[1] = in[1];
      next[2] = in[2];
      next[3] = in[0] == (p->key[0] & 255) && in[1] == (p->key[1] & 255) &&
                        in[2] == (p->key[2] & 255)
                    ? 0
                    : 255;
    }
  } else {
    unsigned top = (1u << p->depth) - 1, scale = 255 / top, key = p->key[0] & top;
    for (uint32_t x = 0; x < width; x++) {
      unsigned value = p->depth == 8 ? in[x] : zrp_sample(in, p->depth, x);
      *next++ = (uint8_t)(value * scale);
      if (p->clear_count) {
        *next++ = value == key ? 0 : 255;
      }
    }
  }
  if (p->swap && p->depth == 16) {
    for (size_t i = 0; i < size; i += 2) {
      uint8_t high = out[i];
      out[i] = out[i + 1];
      out[i + 1] = high;
    }
  }
}

/* Read a line. OUT may be NULL. In a pass of a deinterlaced image only the
 * pixels of the pass change. */
static inline void zrp_read_row(ZrPng *p, uint8_t *out) {
  if (!p->ready) {
    zrp_start(p);
  }
  if (!zrp_skipped(p)) {
    if (!(p->mode & ZRP_HAVE_IDAT)) {
      p->fail(p->host, "Invalid attempt to read row data");
    }
    if (p->ready == 2) {
      p->fail(p->host, "Not enough image data");
    }
    size_t size = zrp_bytes(p->bits, p->columns);
    zrp_image_data(p, p->row, size + 1);
    if (p->row[0] > 4) {
      p->fail(p->host, "bad adaptive filter value");
    }
    zrp_unfilter(p, size, p->row[0]);
    if (p->color == 3 && !p->expand && p->colors < 1u << p->depth) {
      for (uint32_t x = 0; x < p->columns; x++) {
        unsigned index = zrp_sample(p->row + 1, p->depth, x);
        p->highest = index > p->highest ? index : p->highest;
      }
    }
    if (out && !p->wide) {
      zrp_transform(p, p->row + 1, p->columns, out);
    } else if (out) {
      unsigned bits = zrp_output_bits(p), bytes = bits >> 3;
      unsigned x = zrp_left[p->pass], step = zrp_dx[p->pass];
      zrp_transform(p, p->row + 1, p->columns, p->wide);
      for (uint32_t i = 0; i < p->columns; i++, x += step) {
        if (bits < 8) {
          zrp_set_sample(out, bits, x, zrp_sample(p->wide, bits, i));
        } else {
          memcpy(out + (size_t)x * bytes, p->wide + (size_t)i * bytes, bytes);
        }
      }
    }
    uint8_t *used = p->prior;
    p->prior = p->row;
    p->row = used;
  }
  if (zrp_next_line(p)) {
    zrp_finish_image(p);
  }
}

/* Read the chunks after the image. Without CHUNKS they are skipped. */
static inline void zrp_read_end(ZrPng *p, ZrPngChunks *chunks) {
  int other = 0;
  p->chunks = chunks;
  zrp_finish_image(p);
  if (p->color == 3 && p->highest >= p->colors) {
    zrp_chunk_warn(p, "Read palette index exceeding num_palette");
  }
  while (!(p->mode & ZRP_HAVE_IEND)) {
    uint32_t size = zrp_enter(p);
    if (p->name == ZRP_NAME('I', 'D', 'A', 'T')) {
      if ((size && !p->stream_ended) || other) {
        zrp_chunk_warn(p, "..Too many IDATs found");
      }
      zrp_leave(p, size, 0);
      continue;
    }
    other = 1;
    if (!chunks && p->name != ZRP_NAME('I', 'E', 'N', 'D') &&
        p->name != ZRP_NAME('I', 'H', 'D', 'R')) {
      zrp_leave(p, size, 0);
    } else {
      zrp_chunk(p, size);
    }
  }
}

/* Choose what to do with chunks by name; COUNT 0 sets the default for the
 * chunks the reader does not know. Returns 0 without memory. */
static inline int zrp_keep(ZrPng *p, int keep, const uint8_t *names, int count) {
  if (!count) {
    p->keep_default = keep;
    return 1;
  }
  uint8_t *rules = realloc(p->rules, 5 * ((size_t)p->rule_count + count));
  if (!rules) {
    return 0;
  }
  p->rules = rules;
  rules += 5 * p->rule_count;
  p->rule_count += count;
  for (; count--; rules += 5, names += 5) {
    memcpy(rules, names, 4);
    rules[4] = (uint8_t)keep;
  }
  return 1;
}

static inline void zrp_close_reader(ZrPng *p) {
  if (p->stream_open) {
    inflateEnd(&p->stream);
    p->stream_open = 0;
  }
  zrp_close(p);
}
#endif
