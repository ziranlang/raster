/* Edit the chunks of a WebP file. Data stays with the caller unless it asks
 * for copies. */
#ifndef ZIRAN_RASTER_WEBP_MUX_H
#define ZIRAN_RASTER_WEBP_MUX_H
#include "webp_core.h"

typedef enum {
  ZRW_MUX_OK = 1,
  ZRW_MUX_NOT_FOUND = 0,
  ZRW_MUX_INVALID = -1,
  ZRW_MUX_BAD_DATA = -2,
  ZRW_MUX_NO_MEMORY = -3,
  ZRW_MUX_NOT_ENOUGH = -4
} ZrwMuxError;

/* The order is that of the chunk ids in webp/mux_types.h. */
typedef enum {
  ZRW_ID_VP8X,
  ZRW_ID_ICCP,
  ZRW_ID_ANIM,
  ZRW_ID_ANMF,
  ZRW_ID_ALPH = 5,
  ZRW_ID_IMAGE,
  ZRW_ID_EXIF,
  ZRW_ID_XMP,
  ZRW_ID_UNKNOWN,
  ZRW_ID_COUNT
} ZrwId;

typedef struct ZrwPart {
  uint32_t tag;
  ZrwData data;
  int owned;
  struct ZrwPart *next;
} ZrwPart;

/* A frame or the still image. `parts` holds ANMF, ALPH, the image and the
 * unknown chunks of a frame under their ids. */
typedef struct ZrwPicture {
  ZrwPart *parts[ZRW_ID_COUNT];
  int width, height, has_alpha;
  struct ZrwPicture *next;
} ZrwPicture;

typedef struct {
  ZrwPart *parts[ZRW_ID_COUNT];
  ZrwPicture *pictures;
  int width, height;
} ZrwMux;

static ZrwId zrw_id(uint32_t tag) {
  switch (tag) {
  case ZRW_TAG('V', 'P', '8', 'X'):
    return ZRW_ID_VP8X;
  case ZRW_TAG('I', 'C', 'C', 'P'):
    return ZRW_ID_ICCP;
  case ZRW_TAG('A', 'N', 'I', 'M'):
    return ZRW_ID_ANIM;
  case ZRW_TAG('A', 'N', 'M', 'F'):
    return ZRW_ID_ANMF;
  case ZRW_TAG('A', 'L', 'P', 'H'):
    return ZRW_ID_ALPH;
  case ZRW_TAG('V', 'P', '8', ' '):
  case ZRW_TAG('V', 'P', '8', 'L'):
    return ZRW_ID_IMAGE;
  case ZRW_TAG('E', 'X', 'I', 'F'):
    return ZRW_ID_EXIF;
  case ZRW_TAG('X', 'M', 'P', ' '):
    return ZRW_ID_XMP;
  }
  return ZRW_ID_UNKNOWN;
}

static inline int zrw_in_picture(int id) {
  return id == ZRW_ID_ANMF || id == ZRW_ID_ALPH || id == ZRW_ID_IMAGE;
}

/* Remove the chunks with a tag, or all of them for tag 0. */
static int zrw_drop_parts(ZrwPart **list, uint32_t tag) {
  int dropped = 0;
  while (*list) {
    ZrwPart *p = *list;
    if (tag && p->tag != tag) {
      list = &p->next;
      continue;
    }
    *list = p->next;
    if (p->owned) {
      free((void *)p->data.bytes);
    }
    free(p);
    dropped = 1;
  }
  return dropped;
}

static ZrwMuxError zrw_add_part(ZrwPart **list, uint32_t tag, ZrwData data, int copy) {
  while (*list) {
    list = &(*list)->next;
  }
  ZrwPart *p = calloc(1, sizeof *p);
  if (!p) {
    return ZRW_MUX_NO_MEMORY;
  }
  *p = (ZrwPart){.tag = tag, .data = data, .owned = copy};
  if (copy) {
    /* Like in libwebp, the copy of an empty chunk has no address. */
    uint8_t *bytes = data.size ? malloc(data.size) : 0;
    if (data.size && !bytes) {
      free(p);
      return ZRW_MUX_NO_MEMORY;
    }
    if (data.size) {
      memcpy(bytes, data.bytes, data.size);
    }
    p->data.bytes = bytes;
  }
  *list = p;
  return ZRW_MUX_OK;
}

static void zrw_drop_picture(ZrwPicture *p) {
  for (int k = 0; k < ZRW_ID_COUNT; k++) {
    zrw_drop_parts(&p->parts[k], 0);
  }
  free(p);
}

static void zrw_drop_pictures(ZrwMux *m) {
  while (m->pictures) {
    ZrwPicture *p = m->pictures;
    m->pictures = p->next;
    zrw_drop_picture(p);
  }
}

static void zrw_close_mux(ZrwMux *m) {
  zrw_drop_pictures(m);
  for (int k = 0; k < ZRW_ID_COUNT; k++) {
    zrw_drop_parts(&m->parts[k], 0);
  }
  free(m);
}

static int zrw_count_parts(const ZrwMux *m, int id) {
  int count = 0;
  if (!zrw_in_picture(id)) {
    for (const ZrwPart *p = m->parts[id]; p; p = p->next) {
      count++;
    }
  }
  for (const ZrwPicture *p = m->pictures; p; p = p->next) {
    count += zrw_in_picture(id) && p->parts[id];
  }
  return count;
}

/* Take the size from the image itself. Lossless images need no ALPH chunk. */
static int zrw_measure(ZrwPicture *p) {
  const ZrwPart *image = p->parts[ZRW_ID_IMAGE];
  ZrwData d = image->data;
  int alpha = 0;
  if (image->tag == ZRW_TAG('V', 'P', '8', 'L')) {
    if (!zrw_lossless_info(d.bytes, d.size, &p->width, &p->height, &alpha)) {
      return 0;
    }
    zrw_drop_parts(&p->parts[ZRW_ID_ALPH], 0);
  } else if (!zrw_lossy_info(d.bytes, d.size, d.size, &p->width, &p->height)) {
    return 0;
  }
  p->has_alpha = alpha || p->parts[ZRW_ID_ALPH];
  return 1;
}

static void zrw_push_picture(ZrwMux *m, ZrwPicture *p) {
  ZrwPicture **list = &m->pictures;
  while (*list) {
    list = &(*list)->next;
  }
  *list = p;
}

/* Split off the first chunk. Returns 0 if it does not fit. */
static int zrw_take_chunk(ZrwData *d, uint32_t *tag, ZrwData *chunk) {
  if (d->size < 8) {
    return 0;
  }
  uint32_t size = zrw_u32(d->bytes + 4);
  if (size > ZRW_MAX_PAYLOAD || 8 + size + (size & 1) > d->size) {
    return 0;
  }
  *tag = zrw_u32(d->bytes);
  *chunk = (ZrwData){d->bytes + 8, size};
  size += 8 + (size & 1);
  d->bytes += size;
  d->size -= size;
  return 1;
}

static int zrw_read_anmf(ZrwPicture *p, ZrwData d, int copy) {
  if (d.size < 16 || zrw_add_part(&p->parts[ZRW_ID_ANMF], ZRW_TAG('A', 'N', 'M', 'F'),
                                  (ZrwData){d.bytes, 16}, copy) != ZRW_MUX_OK) {
    return 0;
  }
  d.bytes += 16;
  d.size -= 16;
  while (d.size) {
    uint32_t tag;
    ZrwData chunk;
    if (!zrw_take_chunk(&d, &tag, &chunk)) {
      return 0;
    }
    /* An optional alpha plane, the image, then only unknown chunks. */
    int id = zrw_id(tag), done = p->parts[ZRW_ID_IMAGE] != 0;
    if (id == ZRW_ID_UNKNOWN ? !done : !zrw_in_picture(id) || p->parts[id] || done) {
      return 0;
    }
    if (zrw_add_part(&p->parts[id], tag, chunk, copy) != ZRW_MUX_OK ||
        (id == ZRW_ID_IMAGE && !zrw_measure(p))) {
      return 0;
    }
  }
  return p->parts[ZRW_ID_IMAGE] != 0;
}

/* The canvas and the feature flags, stored or implied by a single image. */
static ZrwMuxError zrw_canvas(const ZrwMux *m, int *width, int *height,
                              uint32_t *flags) {
  const ZrwPart *header = m->parts[ZRW_ID_VP8X];
  *width = m->width;
  *height = m->height;
  *flags = 0;
  if (header) {
    if (header->data.size < 10) {
      return ZRW_MUX_BAD_DATA;
    }
    *flags = zrw_u32(header->data.bytes);
    *width = zrw_u24(header->data.bytes + 4) + 1;
    *height = zrw_u24(header->data.bytes + 7) + 1;
  } else if (m->pictures) {
    if (!*width && !*height && !m->pictures->next && !m->pictures->parts[ZRW_ID_ANMF]) {
      *width = m->pictures->width;
      *height = m->pictures->height;
    }
    if (m->pictures->has_alpha) {
      *flags = ZRW_ALPHA;
    }
  }
  return zrw_too_large(*width, *height) ? ZRW_MUX_BAD_DATA : ZRW_MUX_OK;
}

static int zrw_mux_has_alpha(const ZrwMux *m) {
  for (const ZrwPicture *p = m->pictures; p; p = p->next) {
    if (p->has_alpha) {
      return 1;
    }
  }
  return 0;
}

static ZrwMuxError zrw_check_mux(const ZrwMux *m) {
  static const struct {
    ZrwId id;
    uint32_t flag;
  } single[] = {{ZRW_ID_ICCP, ZRW_ICC},
                {ZRW_ID_EXIF, ZRW_EXIF},
                {ZRW_ID_XMP, ZRW_XMP},
                {ZRW_ID_ANIM, 0},
                {ZRW_ID_VP8X, 0}};

  int width, height;
  uint32_t flags;
  if (!m->pictures) {
    return ZRW_MUX_INVALID;
  }
  ZrwMuxError error = zrw_canvas(m, &width, &height, &flags);
  if (error != ZRW_MUX_OK) {
    return error;
  }
  for (int k = 0; k < 5; k++) {
    int count = zrw_count_parts(m, single[k].id);
    if (count > 1 || (single[k].flag && !(flags & single[k].flag) != !count)) {
      return ZRW_MUX_INVALID;
    }
  }
  int settings = zrw_count_parts(m, ZRW_ID_ANIM);
  int frames = zrw_count_parts(m, ZRW_ID_ANMF);
  if (flags & ZRW_ANIMATION) {
    if (!settings || !frames) {
      return ZRW_MUX_INVALID;
    }
  } else if (settings || frames || m->pictures->next ||
             (m->width > 0 &&
              (m->pictures->width != m->width || m->pictures->height != m->height))) {
    return ZRW_MUX_INVALID;
  }
  int extended = m->parts[ZRW_ID_VP8X] != 0;
  if (!extended && zrw_count_parts(m, ZRW_ID_IMAGE) != 1) {
    return ZRW_MUX_INVALID;
  }
  if (zrw_mux_has_alpha(m) &&
      (extended ? !(flags & ZRW_ALPHA) : zrw_count_parts(m, ZRW_ID_ALPH) > 0)) {
    return ZRW_MUX_INVALID;
  }
  return ZRW_MUX_OK;
}

static int zrw_read_mux(ZrwMux *m, ZrwData d, int copy) {
  ZrwPicture *p = 0;
  uint32_t size = zrw_u32(d.bytes + 4), tag;
  if (zrw_id(zrw_u32(d.bytes + 12)) != ZRW_ID_VP8X &&
      zrw_id(zrw_u32(d.bytes + 12)) != ZRW_ID_IMAGE) {
    return 0;
  }
  if (size > ZRW_MAX_PAYLOAD) {
    return 0;
  }
  size += 8 + (size & 1);
  if (size < 12 || size > d.size) {
    return 0;
  }
  d = (ZrwData){d.bytes + 12, size - 12};
  int ok = 1;
  while (ok && d.size) {
    ZrwData chunk;
    if (!zrw_take_chunk(&d, &tag, &chunk)) {
      ok = 0;
      break;
    }
    int id = zrw_id(tag);
    if (!zrw_in_picture(id)) {
      /* The extended header and ANIM are small, and copied like in libwebp. */
      int own = copy || id == ZRW_ID_VP8X || id == ZRW_ID_ANIM;
      ok = !p && zrw_add_part(&m->parts[id], tag, chunk, own) == ZRW_MUX_OK &&
           (id != ZRW_ID_VP8X || chunk.size >= 10);
      if (ok && id == ZRW_ID_VP8X) {
        m->width = zrw_u24(chunk.bytes + 4) + 1;
        m->height = zrw_u24(chunk.bytes + 7) + 1;
      }
      continue;
    }
    /* `p` is a picture whose alpha is there but whose image is not. */
    if (p && id != ZRW_ID_IMAGE) {
      ok = 0;
      break;
    }
    if (!p && !(p = calloc(1, sizeof *p))) {
      ok = 0;
      break;
    }
    ok = id == ZRW_ID_ANMF
             ? zrw_read_anmf(p, chunk, copy)
             : zrw_add_part(&p->parts[id], tag, chunk, copy) == ZRW_MUX_OK &&
                   (id == ZRW_ID_ALPH || zrw_measure(p));
    if (ok && id != ZRW_ID_ALPH) {
      zrw_push_picture(m, p);
      p = 0;
    }
  }
  if (p) {
    zrw_drop_picture(p);
  }
  return ok && !p && zrw_check_mux(m) == ZRW_MUX_OK;
}

static ZrwMux *zrw_open_mux(ZrwData d, int copy) {
  if (!d.bytes || d.size < 20 || memcmp(d.bytes, "RIFF", 4) ||
      memcmp(d.bytes + 8, "WEBP", 4)) {
    return 0;
  }
  ZrwMux *m = calloc(1, sizeof *m);
  if (!m || zrw_read_mux(m, d, copy)) {
    return m;
  }
  zrw_close_mux(m);
  return 0;
}

static ZrwMuxError zrw_delete_chunk(ZrwMux *m, uint32_t tag) {
  int id = zrw_id(tag);
  if (zrw_in_picture(id)) {
    return ZRW_MUX_INVALID;
  }
  return zrw_drop_parts(&m->parts[id], tag) ? ZRW_MUX_OK : ZRW_MUX_NOT_FOUND;
}

static ZrwMuxError zrw_set_chunk(ZrwMux *m, uint32_t tag, ZrwData data, int copy) {
  int id = zrw_id(tag);
  if (!data.bytes || data.size > ZRW_MAX_PAYLOAD ||
      zrw_delete_chunk(m, tag) == ZRW_MUX_INVALID) {
    return ZRW_MUX_INVALID;
  }
  /* libwebp holds one unknown chunk at a time when it is set this way. */
  if (id == ZRW_ID_UNKNOWN && m->parts[id]) {
    return ZRW_MUX_NOT_FOUND;
  }
  return zrw_add_part(&m->parts[id], tag, data,
                      copy || id == ZRW_ID_VP8X || id == ZRW_ID_ANIM);
}

static ZrwMuxError zrw_get_chunk(const ZrwMux *m, uint32_t tag, ZrwData *out) {
  int id = zrw_id(tag);
  if (zrw_in_picture(id)) {
    return ZRW_MUX_INVALID;
  }
  for (const ZrwPart *p = m->parts[id]; p; p = p->next) {
    if (p->tag == tag) {
      *out = p->data;
      return ZRW_MUX_OK;
    }
  }
  return ZRW_MUX_NOT_FOUND;
}

/* Replace all pictures with one image: a whole file or a bare bitstream. */
static ZrwMuxError zrw_set_image(ZrwMux *m, ZrwData d, int copy) {
  ZrwData image = d, alpha = {0};
  if (!d.bytes || d.size > ZRW_MAX_PAYLOAD) {
    return ZRW_MUX_INVALID;
  }
  zrw_drop_pictures(m);
  if (d.size >= 4 && !memcmp(d.bytes, "RIFF", 4)) {
    ZrwMux *file = zrw_open_mux(d, 0);
    if (!file) {
      return ZRW_MUX_BAD_DATA;
    }
    image = file->pictures->parts[ZRW_ID_IMAGE]->data;
    if (file->pictures->parts[ZRW_ID_ALPH]) {
      alpha = file->pictures->parts[ZRW_ID_ALPH]->data;
    }
    zrw_close_mux(file);
  }
  ZrwPicture *p = calloc(1, sizeof *p);
  if (!p) {
    return ZRW_MUX_NO_MEMORY;
  }
  uint32_t tag = zrw_is_lossless(image.bytes, image.size) ? ZRW_TAG('V', 'P', '8', 'L')
                                                          : ZRW_TAG('V', 'P', '8', ' ');
  ZrwMuxError error = ZRW_MUX_OK;
  if (alpha.bytes) {
    error =
        zrw_add_part(&p->parts[ZRW_ID_ALPH], ZRW_TAG('A', 'L', 'P', 'H'), alpha, copy);
  }
  if (error == ZRW_MUX_OK) {
    error = zrw_add_part(&p->parts[ZRW_ID_IMAGE], tag, image, copy);
  }
  if (error == ZRW_MUX_OK && !zrw_measure(p)) {
    error = ZRW_MUX_INVALID;
  }
  if (error == ZRW_MUX_OK) {
    zrw_push_picture(m, p);
  } else {
    zrw_drop_picture(p);
  }
  return error;
}

/* An animation with one frame that covers the canvas is a still image. */
static void zrw_simplify(ZrwMux *m) {
  int frames = zrw_count_parts(m, ZRW_ID_ANMF);
  ZrwPicture *p = m->pictures;
  if (frames == 1 && p->parts[ZRW_ID_ANMF] &&
      ((!m->width && !m->height) || (p->width == m->width && p->height == m->height))) {
    zrw_drop_parts(&p->parts[ZRW_ID_ANMF], 0);
    frames = 0;
  }
  if (!frames) {
    zrw_drop_parts(&m->parts[ZRW_ID_ANIM], 0);
  }
}

static inline int zrw_has_data(const ZrwPart *p) {
  return p && p->data.bytes;
}

/* Write the extended header anew if the file needs one. */
static ZrwMuxError zrw_set_header(ZrwMux *m) {
  const ZrwPicture *p = m->pictures;
  uint32_t flags = 0;
  int width = p ? p->width : 0, height = p ? p->height : 0;
  if (!p || !p->parts[ZRW_ID_IMAGE]) {
    return ZRW_MUX_INVALID;
  }
  zrw_drop_parts(&m->parts[ZRW_ID_VP8X], 0);
  flags |= zrw_has_data(m->parts[ZRW_ID_ICCP]) ? ZRW_ICC : 0;
  flags |= zrw_has_data(m->parts[ZRW_ID_EXIF]) ? ZRW_EXIF : 0;
  flags |= zrw_has_data(m->parts[ZRW_ID_XMP]) ? ZRW_XMP : 0;
  flags |= p->parts[ZRW_ID_ANMF] ? ZRW_ANIMATION : 0;
  flags |= zrw_count_parts(m, ZRW_ID_ALPH) ? ZRW_ALPHA : 0;
  if (p->next) {
    for (width = height = 0; p; p = p->next) {
      if (!p->parts[ZRW_ID_ANMF]) {
        return ZRW_MUX_INVALID;
      }
      const uint8_t *at = p->parts[ZRW_ID_ANMF]->data.bytes;
      int right = 2 * zrw_u24(at) + p->width;
      int bottom = 2 * zrw_u24(at + 3) + p->height;
      width = right > width ? right : width;
      height = bottom > height ? bottom : height;
    }
  }
  if (width > 1 << 24 || height > 1 << 24) {
    return ZRW_MUX_INVALID;
  }
  if (m->width || m->height) {
    if (width > m->width || height > m->height) {
      return ZRW_MUX_INVALID;
    }
    width = m->width;
    height = m->height;
  }
  if (!flags && !m->parts[ZRW_ID_UNKNOWN]) {
    return ZRW_MUX_OK; /* The simple format is enough. */
  }
  if (zrw_mux_has_alpha(m)) {
    flags |= ZRW_ALPHA;
  }
  uint8_t header[10];
  zrw_put32(header, flags);
  zrw_put24(header + 4, width - 1);
  zrw_put24(header + 7, height - 1);
  return zrw_add_part(&m->parts[ZRW_ID_VP8X], ZRW_TAG('V', 'P', '8', 'X'),
                      (ZrwData){header, 10}, 1);
}

/* Append chunks to `out`, or only measure them if it is NULL. */
static size_t zrw_emit(const ZrwPart *p, uint8_t *out, size_t at) {
  for (; p; p = p->next) {
    size_t size = p->data.size;
    if (out) {
      zrw_put32(out + at, p->tag);
      zrw_put32(out + at + 4, size);
      if (size) {
        memcpy(out + at + 8, p->data.bytes, size);
      }
      if (size & 1) {
        out[at + 8 + size] = 0;
      }
    }
    at += 8 + size + (size & 1);
  }
  return at;
}

static size_t zrw_emit_picture(const ZrwPicture *p, uint8_t *out, size_t at) {
  size_t start = at;
  at = zrw_emit(p->parts[ZRW_ID_ANMF], out, at);
  at = zrw_emit(p->parts[ZRW_ID_ALPH], out, at);
  at = zrw_emit(p->parts[ZRW_ID_IMAGE], out, at);
  at = zrw_emit(p->parts[ZRW_ID_UNKNOWN], out, at);
  if (out && p->parts[ZRW_ID_ANMF]) {
    zrw_put32(out + start + 4, at - start - 8);
  }
  return at;
}

static size_t zrw_emit_file(const ZrwMux *m, uint8_t *out) {
  size_t at = 12;
  at = zrw_emit(m->parts[ZRW_ID_VP8X], out, at);
  at = zrw_emit(m->parts[ZRW_ID_ICCP], out, at);
  at = zrw_emit(m->parts[ZRW_ID_ANIM], out, at);
  for (const ZrwPicture *p = m->pictures; p; p = p->next) {
    at = zrw_emit_picture(p, out, at);
  }
  at = zrw_emit(m->parts[ZRW_ID_EXIF], out, at);
  at = zrw_emit(m->parts[ZRW_ID_XMP], out, at);
  at = zrw_emit(m->parts[ZRW_ID_UNKNOWN], out, at);
  if (out) {
    memcpy(out, "RIFF", 4);
    zrw_put32(out + 4, at - 8);
    memcpy(out + 8, "WEBP", 4);
  }
  return at;
}

static ZrwMuxError zrw_assemble(ZrwMux *m, ZrwData *out) {
  *out = (ZrwData){0};
  zrw_simplify(m);
  ZrwMuxError error = zrw_set_header(m);
  if (error == ZRW_MUX_OK) {
    error = zrw_check_mux(m);
  }
  if (error != ZRW_MUX_OK) {
    return error;
  }
  size_t size = zrw_emit_file(m, 0);
  uint8_t *bytes = malloc(size);
  if (!bytes) {
    return ZRW_MUX_NO_MEMORY;
  }
  zrw_emit_file(m, bytes);
  *out = (ZrwData){bytes, size};
  return ZRW_MUX_OK;
}
#endif
