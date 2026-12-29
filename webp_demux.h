/* Find the frames and the other chunks of a WebP file, which stays with the
 * caller. Chunks are kept as offsets into it. */
#ifndef ZIRAN_RASTER_WEBP_DEMUX_H
#define ZIRAN_RASTER_WEBP_DEMUX_H
#include "webp_core.h"

typedef enum {
  ZRW_DEMUX_ERROR = -1,
  ZRW_DEMUX_HEADER,
  ZRW_DEMUX_PARSED_HEADER,
  ZRW_DEMUX_DONE
} ZrwDemuxState;

typedef struct {
  size_t at, size;
} ZrwSpan;

typedef struct ZrwFrame {
  int x, y, width, height, has_alpha, duration, background, no_blend;
  int number, complete;
  ZrwSpan image, alpha;
  struct ZrwFrame *next;
} ZrwFrame;

typedef struct ZrwChunk {
  ZrwSpan span;
  struct ZrwChunk *next;
} ZrwChunk;

typedef struct {
  const uint8_t *bytes;
  size_t at, end, riff_end; /* riff_end can lie after end */
  ZrwDemuxState state;
  int extended, width, height, loops, frames;
  uint32_t flags, background;
  ZrwFrame *first, *last;
  ZrwChunk *chunks, *last_chunk;
} ZrwDemux;

typedef enum { ZRW_PARSED, ZRW_MORE, ZRW_BROKEN } ZrwParsed;

static inline size_t zrw_left(const ZrwDemux *d) {
  return d->end - d->at;
}

static inline size_t zrw_riff_left(const ZrwDemux *d) {
  return d->riff_end - d->at;
}

static void zrw_close_demux(ZrwDemux *d) {
  while (d->first) {
    ZrwFrame *f = d->first;
    d->first = f->next;
    free(f);
  }
  while (d->chunks) {
    ZrwChunk *c = d->chunks;
    d->chunks = c->next;
    free(c);
  }
  free(d);
}

static int zrw_add_frame(ZrwDemux *d, ZrwFrame *f) {
  if (d->last && !d->last->complete) {
    return 0;
  }
  *(d->last ? &d->last->next : &d->first) = f;
  d->last = f;
  d->frames++;
  return 1;
}

/* Read an ALPH chunk and an image chunk, or as much of them as is there. */
static ZrwParsed zrw_read_frame(ZrwDemux *d, size_t least, ZrwFrame *f) {
  if (zrw_left(d) < 8 || zrw_left(d) < least) {
    return ZRW_MORE;
  }
  for (;;) {
    const uint8_t *p = d->bytes + d->at;
    size_t start = d->at, size = zrw_u32(p + 4);
    if (size > ZRW_MAX_PAYLOAD) {
      return ZRW_BROKEN;
    }
    size += size & 1;
    d->at += 8;
    if (size > zrw_riff_left(d)) {
      return ZRW_BROKEN;
    }
    int complete = size <= zrw_left(d);
    if (!complete) {
      size = zrw_left(d);
    }
    int lossless = !memcmp(p, "VP8L", 4);
    if (!memcmp(p, "ALPH", 4) && !f->alpha.size) {
      f->alpha = (ZrwSpan){start, size + 8};
      f->has_alpha = 1;
      f->number = d->frames + 1;
    } else if (lossless && f->alpha.size) {
      return ZRW_BROKEN; /* Lossless images have their own alpha. */
    } else if ((lossless || !memcmp(p, "VP8 ", 4)) && !f->image.size) {
      ZrwFeatures features;
      ZrwStatus status = zrw_parse((ZrwData){p, size + 8}, &features, 0);
      if (status) {
        return !complete && status == ZRW_NOT_ENOUGH_DATA ? ZRW_MORE : ZRW_BROKEN;
      }
      f->image = (ZrwSpan){start, size + 8};
      f->width = features.width;
      f->height = features.height;
      f->has_alpha |= features.has_alpha;
      f->number = d->frames + 1;
      f->complete = complete;
    } else {
      d->at = start;
      return complete ? ZRW_PARSED : ZRW_MORE;
    }
    d->at += size;
    if (!complete) {
      return ZRW_MORE;
    }
    if (d->at == d->riff_end) {
      return ZRW_PARSED;
    }
    if (zrw_left(d) < 8) {
      return ZRW_MORE;
    }
  }
}

static ZrwParsed zrw_read_animation_frame(ZrwDemux *d, size_t size) {
  if (zrw_riff_left(d) < 16 || size < 16) {
    return ZRW_BROKEN;
  }
  if (zrw_left(d) < 16) {
    return ZRW_MORE;
  }
  ZrwFrame *f = calloc(1, sizeof *f);
  if (!f) {
    return ZRW_BROKEN;
  }
  const uint8_t *p = d->bytes + d->at;
  f->x = 2 * zrw_u24(p);
  f->y = 2 * zrw_u24(p + 3);
  f->width = 1 + zrw_u24(p + 6);
  f->height = 1 + zrw_u24(p + 9);
  f->duration = zrw_u24(p + 12);
  f->background = p[15] & 1;
  f->no_blend = p[15] >> 1 & 1;
  d->at += 16;
  size -= 16;
  size_t start = d->at;
  ZrwParsed parsed =
      zrw_too_large(f->width, f->height) ? ZRW_BROKEN : zrw_read_frame(d, size, f);
  if (parsed != ZRW_BROKEN && d->at - start > size) {
    parsed = ZRW_BROKEN;
  }
  if (parsed != ZRW_BROKEN && (d->flags & ZRW_ANIMATION) && f->number) {
    if (zrw_add_frame(d, f)) {
      return parsed;
    }
    parsed = ZRW_BROKEN;
  }
  free(f);
  return parsed;
}

static ZrwParsed zrw_read_still(ZrwDemux *d) {
  if (d->first || zrw_riff_left(d) < 8) {
    return ZRW_BROKEN;
  }
  if (zrw_left(d) < 8) {
    return ZRW_MORE;
  }
  ZrwFrame *f = calloc(1, sizeof *f);
  if (!f) {
    return ZRW_BROKEN;
  }
  ZrwParsed parsed = zrw_read_frame(d, 0, f);
  if (parsed == ZRW_BROKEN) {
    free(f);
    return parsed;
  }
  /* Without the flag in the extended header the alpha plane is ignored. */
  if (!(d->flags & ZRW_ALPHA) && f->alpha.size) {
    f->alpha = (ZrwSpan){0};
    f->has_alpha = 0;
  }
  if (!d->extended && f->width > 0 && f->height > 0) {
    d->state = ZRW_DEMUX_PARSED_HEADER;
    d->width = f->width;
    d->height = f->height;
    if (f->has_alpha) {
      d->flags |= ZRW_ALPHA;
    }
  }
  zrw_add_frame(d, f);
  return parsed;
}

static int zrw_keep_chunk(ZrwDemux *d, size_t start, size_t size) {
  ZrwChunk *c = calloc(1, sizeof *c);
  if (!c) {
    return 0;
  }
  c->span = (ZrwSpan){start, size};
  *(d->last_chunk ? &d->last_chunk->next : &d->chunks) = c;
  d->last_chunk = c;
  return 1;
}

static ZrwParsed zrw_read_chunks(ZrwDemux *d) {
  int animated = d->flags & ZRW_ANIMATION, started = 0;
  for (;;) {
    const uint8_t *p = d->bytes + d->at;
    size_t start = d->at, stored = zrw_u32(p + 4);
    ZrwParsed parsed = ZRW_PARSED;
    if (stored > ZRW_MAX_PAYLOAD) {
      return ZRW_BROKEN;
    }
    size_t size = stored + (stored & 1);
    d->at += 8;
    if (size > zrw_riff_left(d) || !memcmp(p, "VP8X", 4)) {
      return ZRW_BROKEN;
    }
    if (!memcmp(p, "ALPH", 4) || !memcmp(p, "VP8 ", 4) || !memcmp(p, "VP8L", 4)) {
      if (started || animated) {
        return ZRW_BROKEN;
      }
      d->at = start;
      parsed = zrw_read_still(d);
    } else if (!memcmp(p, "ANMF", 4)) {
      if (!started) {
        return ZRW_BROKEN;
      }
      parsed = zrw_read_animation_frame(d, size);
    } else if (!memcmp(p, "ANIM", 4) && size < 6) {
      return ZRW_BROKEN;
    } else if (zrw_left(d) < size) {
      parsed = ZRW_MORE;
    } else {
      int keep = !memcmp(p, "ICCP", 4)   ? d->flags & ZRW_ICC
                 : !memcmp(p, "EXIF", 4) ? d->flags & ZRW_EXIF
                 : !memcmp(p, "XMP ", 4) ? d->flags & ZRW_XMP
                                         : 1;
      if (!memcmp(p, "ANIM", 4)) {
        keep = 0;
        if (!started) {
          started = 1;
          d->background = zrw_u32(p + 8);
          d->loops = zrw_u16(p + 12);
        }
      }
      if (keep && !zrw_keep_chunk(d, start, 8 + stored)) {
        return ZRW_BROKEN;
      }
      d->at += size;
    }
    if (d->at == d->riff_end) {
      return parsed;
    }
    if (zrw_left(d) < 8) {
      parsed = ZRW_MORE;
    }
    if (parsed != ZRW_PARSED) {
      return parsed;
    }
  }
}

static ZrwParsed zrw_read_extended(ZrwDemux *d) {
  if (zrw_left(d) < 8) {
    return ZRW_MORE;
  }
  const uint8_t *p = d->bytes + d->at;
  size_t size = zrw_u32(p + 4);
  d->extended = 1;
  if (size > ZRW_MAX_PAYLOAD || size < 10) {
    return ZRW_BROKEN;
  }
  size += size & 1;
  d->at += 8;
  if (size > zrw_riff_left(d)) {
    return ZRW_BROKEN;
  }
  if (zrw_left(d) < size) {
    return ZRW_MORE;
  }
  d->flags = p[8];
  d->width = 1 + zrw_u24(p + 12);
  d->height = 1 + zrw_u24(p + 15);
  if (zrw_too_large(d->width, d->height)) {
    return ZRW_BROKEN;
  }
  d->at += size;
  d->state = ZRW_DEMUX_PARSED_HEADER;
  if (zrw_riff_left(d) < 8) {
    return ZRW_BROKEN;
  }
  if (zrw_left(d) < 8) {
    return ZRW_MORE;
  }
  return zrw_read_chunks(d);
}

static int zrw_valid_demux(const ZrwDemux *d) {
  int done = d->state == ZRW_DEMUX_DONE;
  if (d->state == ZRW_DEMUX_HEADER) {
    return 1;
  }
  if (d->width <= 0 || d->height <= 0 || (done && !d->first)) {
    return 0;
  }
  if (!d->extended) {
    return d->first && d->first->width > 0 && d->first->height > 0;
  }
  if (d->flags & ~(uint32_t)ZRW_ALL_FLAGS) {
    return 0;
  }
  int animated = d->flags & ZRW_ANIMATION;
  for (const ZrwFrame *f = d->first; f; f = f->next) {
    if (!animated && f->number > 1) {
      return 0;
    }
    if (!f->complete && (done || f->next)) {
      return 0;
    }
    if (f->complete && !f->image.size) {
      return 0;
    }
    if (f->alpha.size && (f->complete || f->image.size) && f->alpha.at > f->image.at) {
      return 0;
    }
    if (f->width <= 0 || f->height <= 0) {
      if (f->complete) {
        return 0;
      }
      continue;
    }
    if (animated ? f->x + f->width > d->width || f->y + f->height > d->height
                 : f->x || f->y || f->width != d->width || f->height != d->height) {
      return 0;
    }
  }
  return 1;
}

/* A bare VP8 or VP8L image without a container. */
static ZrwParsed zrw_read_raw(ZrwDemux *d) {
  ZrwFeatures features;
  ZrwStatus status = zrw_parse((ZrwData){d->bytes, d->end}, &features, 0);
  ZrwFrame *f = 0;
  if (status || !(f = calloc(1, sizeof *f))) {
    return status == ZRW_NOT_ENOUGH_DATA ? ZRW_MORE : ZRW_BROKEN;
  }
  f->image.size = d->end;
  f->width = d->width = features.width;
  f->height = d->height = features.height;
  f->has_alpha = features.has_alpha;
  f->number = f->complete = 1;
  if (f->has_alpha) {
    d->flags |= ZRW_ALPHA;
  }
  d->state = ZRW_DEMUX_DONE;
  zrw_add_frame(d, f);
  return ZRW_PARSED;
}

static ZrwDemux *zrw_open_demux(ZrwData data, int allow_partial, ZrwDemuxState *state) {
  *state = ZRW_DEMUX_ERROR;
  if (!data.bytes || !data.size) {
    return 0;
  }
  if (data.size < 20) {
    *state = ZRW_DEMUX_HEADER;
    return 0;
  }
  ZrwDemux *d = calloc(1, sizeof *d);
  if (!d) {
    return 0;
  }
  *d = (ZrwDemux){.bytes = data.bytes,
                  .end = data.size,
                  .loops = 1,
                  .background = 0xffffffff,
                  .width = -1,
                  .height = -1};
  uint32_t riff = zrw_u32(data.bytes + 4);
  ZrwParsed parsed = ZRW_BROKEN;
  if (memcmp(data.bytes, "RIFF", 4) || memcmp(data.bytes + 8, "WEBP", 4) || riff < 8 ||
      riff > ZRW_MAX_PAYLOAD) {
    parsed = zrw_read_raw(d);
    *state = parsed == ZRW_PARSED ? ZRW_DEMUX_DONE
             : parsed == ZRW_MORE ? ZRW_DEMUX_HEADER
                                  : ZRW_DEMUX_ERROR;
    if (parsed == ZRW_PARSED) {
      return d;
    }
    zrw_close_demux(d);
    return 0;
  }
  d->riff_end = (size_t)riff + 8;
  if (d->end > d->riff_end) {
    d->end = d->riff_end;
  }
  d->at = 12;
  int partial = d->end < d->riff_end;
  if (partial && !allow_partial) {
    zrw_close_demux(d);
    return 0;
  }
  const uint8_t *tag = data.bytes + 12;
  if (!memcmp(tag, "VP8X", 4)) {
    parsed = zrw_read_extended(d);
  } else if (!memcmp(tag, "VP8 ", 4) || !memcmp(tag, "VP8L", 4)) {
    parsed = zrw_read_still(d);
  } else {
    *state = ZRW_DEMUX_HEADER; /* what libwebp reports for other chunks */
  }
  if (parsed == ZRW_PARSED) {
    d->state = ZRW_DEMUX_DONE;
  }
  if (parsed == ZRW_BROKEN || (parsed == ZRW_MORE && !partial) || !zrw_valid_demux(d)) {
    zrw_close_demux(d);
    return 0;
  }
  *state = d->state;
  return d;
}

/* The bytes of one frame: the alpha chunk, if any, up to the image's end. */
static ZrwData zrw_frame_data(const ZrwDemux *d, const ZrwFrame *f) {
  size_t start = f->image.at, end = f->image.at + f->image.size;
  if (f->alpha.size) {
    start = f->alpha.at;
    if (!f->image.size) {
      end = start + f->alpha.size;
    }
  }
  return (ZrwData){d->bytes + start, end - start};
}

/* The chunk with a tag, counted from 1; `*count` becomes how many there are. */
static const ZrwChunk *zrw_find_chunk(const ZrwDemux *d, const void *tag, int number,
                                      int *count) {
  const ZrwChunk *found = 0, *last = 0;
  *count = 0;
  for (const ZrwChunk *c = d->chunks; c; c = c->next) {
    if (!memcmp(d->bytes + c->span.at, tag, 4)) {
      last = c;
      if (++*count == number) {
        found = c;
      }
    }
  }
  return number ? found : last;
}
#endif
