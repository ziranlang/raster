#ifndef ZIRAN_BITMAP_FONT_H
#define ZIRAN_BITMAP_FONT_H
/* RGBA glyphs own their pixels. The source page may be discarded at load. */
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  int code, advance, x, y, width, height;
  size_t length;
  int rgba;
  unsigned char pixels[];
} ZrGlyph;

typedef struct {
  ZrGlyph **glyphs;
  unsigned count, capacity;
  int height, baseline, advance;
} ZrBitmapFont;

static inline void zr_bitmap_free(ZrBitmapFont *f) {
  for (unsigned i = 0; i < f->count; i++) {
    free(f->glyphs[i]);
  }
  free(f->glyphs);
  *f = (ZrBitmapFont){0};
}

static inline unsigned zr_bitmap_find(const ZrBitmapFont *f, unsigned code) {
  unsigned lo = 0, hi = f->count;
  while (lo < hi) {
    unsigned m = lo + (hi - lo) / 2;
    if ((unsigned)f->glyphs[m]->code < code) {
      lo = m + 1;
    } else {
      hi = m;
    }
  }
  return lo < f->count && (unsigned)f->glyphs[lo]->code == code ? lo + 1 : 0;
}

static inline int zr_bitmap_compare(const void *a, const void *b) {
  return (*(ZrGlyph *const *)a)->code - (*(ZrGlyph *const *)b)->code;
}

static inline int zr_bitmap_finish(ZrBitmapFont *f) {
  if (!f->count || f->height <= 0) {
    return 0;
  }
  qsort(f->glyphs, f->count, sizeof *f->glyphs, zr_bitmap_compare);
  for (unsigned i = 1; i < f->count; i++) {
    if (f->glyphs[i - 1]->code == f->glyphs[i]->code) {
      return 0;
    }
  }
  return 1;
}

typedef struct {
  const unsigned char *pixels;
  int width, height;
} ZrFontPage;

static inline int zr_bitmap_add(ZrBitmapFont *f, ZrFontPage page, int code, int x,
                                int y, int w, int h, int left, int top, int advance,
                                const unsigned char *key) {
  if (!page.pixels || code < 0 || code > 0x10ffff || w < 0 || h < 0 || x < 0 || y < 0 ||
      w > page.width - x || h > page.height - y ||
      (h && (size_t)w > (SIZE_MAX - sizeof(ZrGlyph)) / 4 / (size_t)h)) {
    return 0;
  }
  if (f->count == f->capacity) {
    if (f->capacity >= 1u << 21) {
      return 0;
    }
    unsigned cap = f->capacity ? f->capacity * 2 : 32;
    ZrGlyph **g = realloc(f->glyphs, cap * sizeof *g);
    if (!g) {
      return 0;
    }
    f->glyphs = g;
    f->capacity = cap;
  }
  size_t size = (size_t)w * h * 4;
  ZrGlyph *g = malloc(sizeof *g + size);
  if (!g) {
    return 0;
  }
  *g = (ZrGlyph){code, advance, left, top, w, h, size, 1};
  for (int row = 0; row < h; row++) {
    unsigned char *p = g->pixels + (size_t)row * w * 4;
    memcpy(p, page.pixels + ((size_t)(row + y) * page.width + x) * 4, (size_t)w * 4);
    if (key) {
      for (int i = 0; i < w; i++, p += 4) {
        if (!memcmp(p, key, 4)) {
          memset(p, 0, 4);
        }
      }
    }
  }
  f->glyphs[f->count++] = g;
  if (advance > f->advance) {
    f->advance = advance;
  }
  return 1;
}

static inline int zr_bitmap_strip(ZrBitmapFont *f, ZrFontPage page,
                                  const uint32_t *codes, size_t count, int spacing) {
  int x = 1;
  f->height = f->baseline = page.height;
  for (size_t i = 0; i < count; i++) {
    while (x < page.width && !memcmp(page.pixels, page.pixels + (size_t)x * 4, 4)) {
      x++;
    }
    int start = x;
    while (x < page.width && memcmp(page.pixels, page.pixels + (size_t)x * 4, 4)) {
      x++;
    }
    if (x == start || spacing > INT_MAX - (x - start) ||
        !zr_bitmap_add(f, page, codes[i], start, 0, x - start, page.height, 0,
                       page.height, x - start + spacing, page.pixels)) {
      return 0;
    }
  }
  return zr_bitmap_finish(f);
}

/* Parse AngelCode BMFont text records in any field order. */
static inline int zr_bitmap_field(const char *line, const char *name, int absent) {
  size_t n = strlen(name);
  while ((line = strchr(line, ' '))) {
    ++line;
    if (!strncmp(line, name, n) && line[n] == '=') {
      char *end;
      long v = strtol(line + n + 1, &end, 10);
      return end != line + n + 1 && v >= -0x1fffff && v <= 0x1fffff ? (int)v : absent;
    }
  }
  return absent;
}

static inline int zr_bitmap_bmfont(ZrBitmapFont *f, char *text, const ZrFontPage *pages,
                                   size_t count) {
  while (text && *text) {
    char *line = text;
    text = strchr(line, '\n');
    if (text) {
      *text++ = 0;
    }
    if (!strncmp(line, "common ", 7)) {
      f->height = zr_bitmap_field(line, "lineHeight", 0);
      f->baseline = zr_bitmap_field(line, "base", f->height);
    } else if (!strncmp(line, "char ", 5)) {
      unsigned page = zr_bitmap_field(line, "page", 0);
      if (page >= count ||
          !zr_bitmap_add(f, pages[page], zr_bitmap_field(line, "id", -1),
                         zr_bitmap_field(line, "x", -1), zr_bitmap_field(line, "y", -1),
                         zr_bitmap_field(line, "width", -1),
                         zr_bitmap_field(line, "height", -1),
                         zr_bitmap_field(line, "xoffset", 0),
                         f->baseline - zr_bitmap_field(line, "yoffset", 0),
                         zr_bitmap_field(line, "xadvance", 0), NULL)) {
        return 0;
      }
    }
  }
  return zr_bitmap_finish(f);
}
#endif
