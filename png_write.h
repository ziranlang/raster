#ifndef ZIRAN_RASTER_PNG_WRITE_H
#define ZIRAN_RASTER_PNG_WRITE_H
#include "png_core.h"

/* A PNG writer for lines in order. It filters each line as libpng does by
 * default and sends the compressed image in chunks of one block. */
static inline void zrp_chunk_start(ZrPng *p, uint32_t name, uint32_t size) {
  uint8_t head[8];
  zrp_put32(head, size);
  zrp_put32(head + 4, name);
  p->transfer(p->host, head, 8);
  p->name = name;
  p->crc = (uint32_t)crc32(0, head + 4, 4);
}

static inline void zrp_write_chunk(ZrPng *p, uint32_t name, const uint8_t *bytes,
                                   size_t size) {
  if (size > INT32_MAX) {
    p->fail(p->host, "length exceeds PNG maximum");
  }
  zrp_chunk_start(p, name, (uint32_t)size);
  if (bytes && size) {
    p->transfer(p->host, (uint8_t *)bytes, size);
    p->crc = (uint32_t)crc32(p->crc, bytes, (uInt)size);
  }
  uint8_t sum[4];
  zrp_put32(sum, p->crc);
  p->transfer(p->host, sum, 4);
}

/* The filtered size of the image, or a number above 16384 when it is large. */
static inline uint32_t zrp_raw_size(const ZrPng *p) {
  size_t line = zrp_bytes(p->bits, p->width);
  if (line >= 32768 || p->height >= 32768) {
    return UINT32_MAX;
  }
  if (!p->interlaced) {
    return (uint32_t)(line + 1) * p->height;
  }
  uint32_t total = 0;
  for (int i = 0; i < 7; i++) {
    uint32_t columns = zrp_span(p->width, zrp_left[i], zrp_dx[i]);
    if (columns) {
      total += (uint32_t)(zrp_bytes(p->bits, columns) + 1) *
               zrp_span(p->height, zrp_top[i], zrp_dy[i]);
    }
  }
  return total;
}

static inline void zrp_write_header(ZrPng *p) {
  uint8_t b[13] = {0};
  p->transfer(p->host, (uint8_t *)zrp_signature, 8);
  zrp_put32(b, p->width);
  zrp_put32(b + 4, p->height);
  b[8] = (uint8_t)p->depth;
  b[9] = (uint8_t)p->color;
  b[12] = (uint8_t)p->interlaced;
  zrp_write_chunk(p, ZRP_NAME('I', 'H', 'D', 'R'), b, 13);
  p->mode = ZRP_HAVE_IHDR;
}

static inline void zrp_send_image(ZrPng *p, size_t size) {
  /* Announce the smallest window that holds the whole image. */
  uint32_t raw = zrp_raw_size(p);
  if (!(p->mode & ZRP_HAVE_IDAT) && raw <= 16384) {
    unsigned window = p->block[0] >> 4;
    while (window && raw <= 1u << (window + 7)) {
      window--;
    }
    p->block[0] = (uint8_t)(window << 4 | 8);
    p->block[1] &= 0xe0;
    p->block[1] += 31 - (p->block[0] << 8 | p->block[1]) % 31;
  }
  if (size) {
    zrp_write_chunk(p, ZRP_NAME('I', 'D', 'A', 'T'), p->block, size);
  }
  p->mode |= ZRP_HAVE_IDAT;
  p->stream.next_out = p->block;
  p->stream.avail_out = ZRP_BLOCK;
}

static inline void zrp_compress(ZrPng *p, const uint8_t *bytes, size_t size,
                                int flush) {
  p->stream.next_in = (uint8_t *)bytes;
  p->stream.avail_in = (uInt)size;
  for (;;) {
    int status = deflate(&p->stream, flush);
    if (!p->stream.avail_out) {
      zrp_send_image(p, ZRP_BLOCK);
      if (status == Z_OK && flush != Z_NO_FLUSH) {
        continue;
      }
    }
    if (status == Z_STREAM_END && flush == Z_FINISH) {
      zrp_send_image(p, ZRP_BLOCK - p->stream.avail_out);
      p->mode |= ZRP_AFTER_IDAT;
      return;
    }
    if (status != Z_OK) {
      p->fail(p->host, zrp_reason(p, status));
    }
    if (!p->stream.avail_in) {
      if (flush == Z_FINISH) {
        p->fail(p->host, "Z_OK on Z_FINISH with output space");
      }
      return;
    }
  }
}

static inline void zrp_start_writer(ZrPng *p) {
  size_t size = zrp_bytes(p->bits, p->width) + 1;
  p->filters = p->color == 3 || p->depth < 8 ? 1 : 31;
  int strategy = p->filters == 1 ? Z_DEFAULT_STRATEGY : Z_FILTERED;
  if (p->height == 1) {
    p->filters &= 1 | 2;
  }
  if (p->width == 1) {
    p->filters &= 1 | 4;
  }
  p->row = malloc(size);
  p->prior = calloc(1, size);
  p->trial = malloc(size);
  p->best = malloc(size);
  if (!p->row || !p->prior || !p->trial || !p->best) {
    p->fail(p->host, "Out of memory");
  }
  uint32_t raw = zrp_raw_size(p);
  int window = 15;
  if (raw <= 16384) {
    while (raw + 262 <= 1u << (window - 1)) {
      window--;
    }
  }
  int status = deflateInit2(&p->stream, p->level, Z_DEFLATED, window, 8, strategy);
  if (status != Z_OK) {
    p->fail(p->host, zrp_reason(p, status));
  }
  p->stream_open = 1;
  p->stream.next_out = p->block;
  p->stream.avail_out = ZRP_BLOCK;
  zrp_enter_pass(p, 0);
  p->ready = 1;
}

/* Filter the line and return the sum of its distances from zero, which guides
 * the choice. Stop once the sum exceeds BOUND. */
static inline size_t zrp_filter(const ZrPng *p, uint8_t *out, size_t size,
                                unsigned filter, size_t bound) {
  const uint8_t *row = p->row + 1, *above = p->prior + 1;
  size_t step = p->bits < 8 ? 1 : p->bits >> 3, sum = 0;
  *out++ = (uint8_t)filter;
  for (size_t i = 0; i < size && sum <= bound; i++) {
    int left = i < step ? 0 : row[i - step], value = row[i];
    if (filter == 1) {
      value -= left;
    } else if (filter == 2) {
      value -= above[i];
    } else if (filter == 3) {
      value -= (left + above[i]) >> 1;
    } else if (filter == 4) {
      value -= (int)zrp_paeth(left, above[i], i < step ? 0 : above[i - step]);
    }
    value &= 255;
    out[i] = (uint8_t)value;
    sum += value < 128 ? value : 256 - value;
  }
  return sum;
}

static inline void zrp_write_row(ZrPng *p, const uint8_t *in) {
  if (!(p->mode & ZRP_HAVE_IHDR)) {
    p->fail(p->host, "png_write_info was never called before png_write_row");
  }
  if (p->mode & ZRP_AFTER_IDAT) {
    p->fail(p->host, "Too many rows");
  }
  if (!p->ready) {
    zrp_start_writer(p);
  }
  if (!zrp_skipped(p)) {
    size_t size = zrp_bytes(p->bits, p->columns);
    if (p->interlaced && p->deinterlace && p->pass < 6) {
      unsigned bytes = p->bits >> 3;
      uint32_t x = zrp_left[p->pass];
      p->row[size] = 0;
      for (uint32_t i = 0; i < p->columns; i++, x += zrp_dx[p->pass]) {
        if (p->bits < 8) {
          zrp_set_sample(p->row + 1, p->bits, i, zrp_sample(in, p->bits, x));
        } else {
          memcpy(p->row + 1 + (size_t)i * bytes, in + (size_t)x * bytes, bytes);
        }
      }
    } else {
      memcpy(p->row + 1, in, size);
    }
    if (p->filters == 1) {
      p->row[0] = 0;
      zrp_compress(p, p->row, size + 1, Z_NO_FLUSH);
    } else {
      size_t least = SIZE_MAX;
      for (unsigned i = 0; i < 5; i++) {
        size_t sum =
            p->filters >> i & 1 ? zrp_filter(p, p->trial, size, i, least) : SIZE_MAX;
        if (sum < least) {
          uint8_t *better = p->trial;
          p->trial = p->best;
          p->best = better;
          least = sum;
        }
      }
      zrp_compress(p, p->best, size + 1, Z_NO_FLUSH);
    }
    uint8_t *used = p->prior;
    p->prior = p->row;
    p->row = used;
  }
  if (zrp_next_line(p)) {
    zrp_compress(p, NULL, 0, Z_FINISH);
  }
}

static inline void zrp_write_end(ZrPng *p) {
  if (!(p->mode & ZRP_HAVE_IDAT)) {
    p->fail(p->host, "No IDATs written into file");
  }
  p->mode |= ZRP_AFTER_IDAT | ZRP_HAVE_IEND;
  zrp_write_chunk(p, ZRP_NAME('I', 'E', 'N', 'D'), NULL, 0);
}

static inline void zrp_close_writer(ZrPng *p) {
  if (p->stream_open) {
    deflateEnd(&p->stream);
    p->stream_open = 0;
  }
  zrp_close(p);
}
#endif
