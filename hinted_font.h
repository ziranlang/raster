#ifndef ZIRAN_HINTED_FONT_H
#define ZIRAN_HINTED_FONT_H
#include "bitmap_font.h"
#include <ft2build.h>
#include FT_FREETYPE_H

typedef struct {
  FT_Library library;
  FT_Face face;
  FT_Int32 flags;
} ZrHintedFont;

static inline void zr_hinted_free(ZrHintedFont *f) {
  if (f->face) {
    FT_Done_Face(f->face);
  }
  if (f->library) {
    FT_Done_FreeType(f->library);
  }
  *f = (ZrHintedFont){0};
}

static inline int zr_hinted_init(ZrHintedFont *f, const unsigned char *bytes,
                                 size_t length, unsigned pixels, FT_Int32 flags) {
  f->flags = flags;
  if (length > LONG_MAX || FT_Init_FreeType(&f->library) ||
      FT_New_Memory_Face(f->library, bytes, (long)length, 0, &f->face) ||
      FT_Set_Pixel_Sizes(f->face, 0, pixels)) {
    zr_hinted_free(f);
    return 0;
  }
  return 1;
}

static inline ZrGlyph *zr_hinted_glyph(ZrHintedFont *f, int code) {
  if (FT_Load_Char(f->face, code, FT_LOAD_RENDER | f->flags)) {
    return NULL;
  }
  FT_GlyphSlot s = f->face->glyph;
  const FT_Bitmap *b = &s->bitmap;
  if (b->rows && b->width > (SIZE_MAX - sizeof(ZrGlyph)) / 2 / b->rows) {
    return NULL;
  }
  size_t length = (size_t)b->width * b->rows * 2;
  ZrGlyph *g = malloc(sizeof *g + length);
  if (!g) {
    return NULL;
  }
  *g = (ZrGlyph){code,           (int)((s->advance.x + 32) >> 6),
                 s->bitmap_left, s->bitmap_top,
                 (int)b->width,  (int)b->rows,
                 length,         0};
  unsigned char *out = g->pixels;
  for (unsigned y = 0; y < b->rows; y++) {
    const unsigned char *src = b->buffer + (ptrdiff_t)y * b->pitch;
    for (unsigned x = 0; x < b->width; x++) {
      *out++ = 255;
      *out++ = b->pixel_mode == FT_PIXEL_MODE_MONO
                   ? (src[x / 8] & (128u >> (x % 8)) ? 255 : 0)
                   : src[x];
    }
  }
  return g;
}
#endif
