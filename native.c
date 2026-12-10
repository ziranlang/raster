#include "zx/json.h"
#include "zx/runtime.h"

#ifdef __EMSCRIPTEN__
#include "platform/web/service.h"
#else
#include "services.h"
#include <pango/pangocairo.h>
#endif

#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Pixel canvases. A canvas holds straight RGBA pixels;
 * `image` hands out an image handle for its current pixels, which <img> and
 * 3D materials draw. Every change makes the next handle a new one, so each
 * host decodes the canvas again. Handles are encoded as image/x-ziran-rgba:
 * width and height as little-endian 32-bit numbers, then the pixels.
 */

enum { MAX_EDGE = 4096, MAX_CANVASES = 64, MAX_REQUEST = 65536, HEADER = 8 };

typedef struct {
  int id, width, height, dirty, image;
  unsigned char *pixels;
  unsigned char *encoded;
  size_t encoded_length;
} Canvas;

typedef struct {
  ZxRuntime *runtime;
  int base, next_canvas, next_image;
  Canvas canvases[MAX_CANVASES];
#ifdef __EMSCRIPTEN__
  uint16_t response[64];
#endif
} Raster;

static ZxValue field(ZxRuntime *runtime, ZxValue value, const char *name) {
  return value.type == ZX_OBJECT ? zx_get(runtime, value, zx_utf8(runtime, name))
                                 : zx_void();
}

static double number(ZxValue value, double fallback) {
  return value.type == ZX_NUMBER && isfinite(value.number) ? value.number : fallback;
}

static int integer(ZxRuntime *runtime, ZxValue request, const char *name, int initial) {
  double value = number(field(runtime, request, name), initial);
  return (int)fmax(INT_MIN, fmin(INT_MAX, value));
}

static int is(ZxValue value, const char *text) {
  if (value.type != ZX_STRING || value.heap->length != strlen(text)) {
    return 0;
  }
  for (size_t i = 0; i < value.heap->length; i++) {
    if (value.heap->text[i] != (unsigned char)text[i]) {
      return 0;
    }
  }
  return 1;
}

/* A UTF-8 copy of a string value, or NULL. */
static char *utf8(ZxRuntime *runtime, ZxValue value) {
  (void)runtime;
  if (value.type != ZX_STRING) {
    return NULL;
  }
  size_t length = value.heap->length;
  char *out = malloc(length * 3 + 1);
  if (!out) {
    return NULL;
  }
  size_t at = 0;
  for (size_t i = 0; i < length; i++) {
    unsigned code = value.heap->text[i];
    if (code >= 0xd800 && code < 0xdc00 && i + 1 < length &&
        value.heap->text[i + 1] >= 0xdc00 && value.heap->text[i + 1] < 0xe000) {
      code = 0x10000 + ((code - 0xd800) << 10) + (value.heap->text[++i] - 0xdc00);
    }
    if (code < 0x80) {
      out[at++] = (char)code;
    } else if (code < 0x800) {
      out[at++] = (char)(0xc0 | code >> 6);
      out[at++] = (char)(0x80 | (code & 63));
    } else if (code < 0x10000) {
      out[at++] = (char)(0xe0 | code >> 12);
      out[at++] = (char)(0x80 | ((code >> 6) & 63));
      out[at++] = (char)(0x80 | (code & 63));
    } else {
      out[at++] = (char)(0xf0 | code >> 18);
      out[at++] = (char)(0x80 | ((code >> 12) & 63));
      out[at++] = (char)(0x80 | ((code >> 6) & 63));
      out[at++] = (char)(0x80 | (code & 63));
    }
  }
  out[at] = 0;
  return out;
}

static int hex_digit(unsigned c) {
  return c >= '0' && c <= '9'   ? (int)(c - '0')
         : c >= 'a' && c <= 'f' ? (int)(c - 'a' + 10)
         : c >= 'A' && c <= 'F' ? (int)(c - 'A' + 10)
                                : -1;
}

/* "#rrggbb" or "#rrggbbaa" into RGBA; false when it is neither. */
static int color(ZxValue value, unsigned char rgba[4]) {
  if (value.type != ZX_STRING || (value.heap->length != 7 && value.heap->length != 9) ||
      value.heap->text[0] != '#') {
    return 0;
  }
  rgba[3] = 255;
  for (size_t i = 1; i < value.heap->length; i += 2) {
    int high = hex_digit(value.heap->text[i]), low = hex_digit(value.heap->text[i + 1]);
    if (high < 0 || low < 0) {
      return 0;
    }
    rgba[i / 2] = (unsigned char)(high * 16 + low);
  }
  return 1;
}

static Canvas *find(Raster *raster, ZxRuntime *runtime, ZxValue request) {
  int id = integer(runtime, request, "canvas", 0);
  for (int i = 0; id > 0 && i < MAX_CANVASES; i++) {
    if (raster->canvases[i].id == id) {
      return &raster->canvases[i];
    }
  }
  return NULL;
}

static void release(Canvas *canvas) {
  free(canvas->pixels);
  free(canvas->encoded);
  *canvas = (Canvas){0};
}

static void fill(Canvas *canvas, const unsigned char rgba[4]) {
  size_t count = (size_t)canvas->width * canvas->height;
  for (size_t i = 0; i < count; i++) {
    memcpy(canvas->pixels + i * 4, rgba, 4);
  }
  canvas->dirty = 1;
}

static void blend(unsigned char *pixel, unsigned alpha, const float source[3]) {
  float sa = alpha / 255.0f, da = pixel[3] / 255.0f, out = sa + da * (1 - sa);
  for (int channel = 0; channel < 3; channel++) {
    float value = (source[channel] + pixel[channel] / 255.0f * da * (1 - sa)) / out;
    pixel[channel] = (unsigned char)lroundf(fminf(1, fmaxf(0, value)) * 255);
  }
  pixel[3] = (unsigned char)lroundf(out * 255);
}

#ifdef __EMSCRIPTEN__
int zx_raster_text(unsigned char *coverage, const char *value, const char *family,
                   double size, int weight, int width, int height, int align, int fit,
                   int left, int top, int columns, int rows);

static int draw_text(Canvas *canvas, const char *value, const char *family, double size,
                     int weight, const unsigned char rgba[4], int x, int y, int width,
                     int height, int align, int fit) {
  if (x >= canvas->width || y >= canvas->height || (int64_t)x + width <= 0 ||
      (int64_t)y + height <= 0) {
    canvas->dirty = 1;
    return 1;
  }
  int left = x < 0 ? -x : 0, top = y < 0 ? -y : 0;
  int right = (int64_t)x + width > canvas->width ? canvas->width - x : width;
  int bottom = (int64_t)y + height > canvas->height ? canvas->height - y : height;
  int columns = right - left, rows = bottom - top;
  unsigned char *coverage = malloc((size_t)columns * rows);
  if (!coverage) {
    return 0;
  }
  int rendered = zx_raster_text(coverage, value, family, size, weight, width, height,
                                align, fit, left, top, columns, rows);
  for (int row = 0; rendered && row < rows; row++) {
    for (int column = 0; column < columns; column++) {
      unsigned alpha = (coverage[(size_t)row * columns + column] * rgba[3] + 127) / 255;
      if (alpha) {
        size_t index = (size_t)(y + top + row) * canvas->width + x + left + column;
        float source[] = {rgba[0] * alpha / 65025.0f, rgba[1] * alpha / 65025.0f,
                          rgba[2] * alpha / 65025.0f};
        blend(canvas->pixels + index * 4, alpha, source);
      }
    }
  }
  free(coverage);
  canvas->dirty |= rendered;
  return rendered;
}
#else
/* Lays premultiplied ARGB32 SOURCE over the canvas at X, Y. */
static void composite(Canvas *canvas, cairo_surface_t *source, int x, int y) {
  int width = cairo_image_surface_get_width(source);
  int height = cairo_image_surface_get_height(source);
  int stride = cairo_image_surface_get_stride(source);
  const unsigned char *data = cairo_image_surface_get_data(source);
  for (int row = 0; row < height; row++) {
    int64_t cy = (int64_t)y + row;
    if (cy < 0 || cy >= canvas->height) {
      continue;
    }
    for (int column = 0; column < width; column++) {
      int64_t cx = (int64_t)x + column;
      if (cx < 0 || cx >= canvas->width) {
        continue;
      }
      uint32_t argb;
      memcpy(&argb, data + (size_t)row * stride + (size_t)column * 4, 4);
      unsigned a = argb >> 24;
      if (!a) {
        continue;
      }
      unsigned char *p = canvas->pixels + ((size_t)cy * canvas->width + cx) * 4;
      float source_rgb[3] = {((argb >> 16) & 255) / 255.0f,
                             ((argb >> 8) & 255) / 255.0f, (argb & 255) / 255.0f};
      blend(p, a, source_rgb);
    }
  }
  canvas->dirty = 1;
}

/*
 * Draws TEXT in the box X, Y, WIDTH, HEIGHT: centred across (or to one
 * side by ALIGN) and centred down; with FIT, the size shrinks until the
 * text's ink fits the box's width.
 */
static int draw_text(Canvas *canvas, const char *value, const char *family, double size,
                     int weight, const unsigned char rgba[4], int x, int y, int width,
                     int height, int align, int fit) {
  cairo_surface_t *surface =
      cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
  cairo_t *draw = cairo_create(surface);
  PangoLayout *layout = pango_cairo_create_layout(draw);
  PangoFontDescription *font = pango_font_description_new();
  pango_font_description_set_family(font, family);
  pango_font_description_set_weight(font, (PangoWeight)weight);
  pango_layout_set_text(layout, value, -1);
  PangoRectangle ink, logical;
  for (int attempt = 0; attempt < 8; attempt++) {
    pango_font_description_set_absolute_size(font, size * PANGO_SCALE);
    pango_layout_set_font_description(layout, font);
    pango_layout_get_pixel_extents(layout, &ink, &logical);
    if (!fit || ink.width <= width || size < 6) {
      break;
    }
    size *= 0.82;
  }
  double left = align < 0   ? -ink.x
                : align > 0 ? width - ink.width - ink.x
                            : (width - ink.width) / 2.0 - ink.x;
  cairo_move_to(draw, left, (height - logical.height) / 2.0 - logical.y);
  cairo_set_source_rgba(draw, rgba[0] / 255.0, rgba[1] / 255.0, rgba[2] / 255.0,
                        rgba[3] / 255.0);
  pango_cairo_show_layout(draw, layout);
  cairo_surface_flush(surface);
  composite(canvas, surface, x, y);
  pango_font_description_free(font);
  g_object_unref(layout);
  cairo_destroy(draw);
  cairo_surface_destroy(surface);
  return 1;
}
#endif

/* Encodes the canvas for a fresh handle when it changed since the last one. */
static int image(Raster *raster, Canvas *canvas) {
  if (canvas->image && !canvas->dirty) {
    return canvas->image;
  }
  size_t length = HEADER + (size_t)canvas->width * canvas->height * 4;
  unsigned char *encoded = realloc(canvas->encoded, length);
  if (!encoded) {
    return 0;
  }
  canvas->encoded = encoded;
  canvas->encoded_length = length;
  for (int i = 0; i < 4; i++) {
    encoded[i] = (unsigned char)(canvas->width >> (8 * i));
    encoded[4 + i] = (unsigned char)(canvas->height >> (8 * i));
  }
  memcpy(encoded + HEADER, canvas->pixels, length - HEADER);
  if (raster->next_image >= ZX_IMAGE_SPAN - 1) {
    raster->next_image = 0;
  }
  canvas->image = raster->base + ++raster->next_image;
  canvas->dirty = 0;
  return canvas->image;
}

static int load(void *state, int id, const unsigned char **bytes, size_t *length,
                const char **mime, int *edge) {
  Raster *raster = state;
  for (int i = 0; i < MAX_CANVASES; i++) {
    Canvas *canvas = &raster->canvases[i];
    if (canvas->id && canvas->image == id && canvas->encoded) {
      *bytes = canvas->encoded;
      *length = canvas->encoded_length;
      *mime = "image/x-ziran-rgba";
      *edge = 0;
      return 1;
    }
  }
  return 0;
}

static void result(void *state, int id, int decoded) {
  (void)state;
  (void)id;
  (void)decoded;
}

static ZxValue reply(ZxRuntime *runtime, const char *name, int value) {
  char text[64];
  snprintf(text, sizeof text, "{\"%s\":%d}", name, value);
  return zx_utf8(runtime, text);
}

static ZxValue call(ZxRuntime *runtime, void *state, ZxValue input) {
  Raster *raster = state;
  if (input.type != ZX_STRING || input.heap->length > MAX_REQUEST) {
    return zx_utf8(runtime, "{\"error\":\"request\"}");
  }
  ZxValue request = field(runtime, zx_json_parse(runtime, input, 1), "value");
  ZxValue op = field(runtime, request, "op");
  if (is(op, "create")) {
    int width = integer(runtime, request, "width", 0);
    int height = integer(runtime, request, "height", 0);
    unsigned char rgba[4] = {0, 0, 0, 0};
    ZxValue background = field(runtime, request, "color");
    if (width < 1 || height < 1 || width > MAX_EDGE || height > MAX_EDGE ||
        (background.type != ZX_VOID && !color(background, rgba))) {
      return zx_utf8(runtime, "{\"error\":\"request\"}");
    }
    for (int i = 0; i < MAX_CANVASES; i++) {
      Canvas *canvas = &raster->canvases[i];
      if (canvas->id) {
        continue;
      }
      canvas->pixels = malloc((size_t)width * height * 4);
      if (!canvas->pixels) {
        return zx_utf8(runtime, "{\"error\":\"memory\"}");
      }
      canvas->id = ++raster->next_canvas;
      canvas->width = width;
      canvas->height = height;
      fill(canvas, rgba);
      return reply(runtime, "canvas", canvas->id);
    }
    return zx_utf8(runtime, "{\"error\":\"busy\"}");
  }
  Canvas *canvas = find(raster, runtime, request);
  if (!canvas) {
    return zx_utf8(runtime, "{\"error\":\"canvas\"}");
  }
  if (is(op, "free")) {
    release(canvas);
    return zx_utf8(runtime, "{}");
  }
  if (is(op, "clear")) {
    unsigned char rgba[4];
    if (!color(field(runtime, request, "color"), rgba)) {
      return zx_utf8(runtime, "{\"error\":\"request\"}");
    }
    fill(canvas, rgba);
    return zx_utf8(runtime, "{}");
  }
  if (is(op, "text")) {
    unsigned char rgba[4];
    char *value = utf8(runtime, field(runtime, request, "text"));
    char *family = utf8(runtime, field(runtime, request, "family"));
    ZxValue align = field(runtime, request, "align");
    double size = number(field(runtime, request, "size"), 0);
    int width = integer(runtime, request, "width", 0);
    int height = integer(runtime, request, "height", 0);
    int drawn =
        value && family && color(field(runtime, request, "color"), rgba) &&
        width >= 1 && width <= MAX_EDGE && height >= 1 && height <= MAX_EDGE &&
        size >= 1 &&
        draw_text(canvas, value, family, size, integer(runtime, request, "weight", 400),
                  rgba, integer(runtime, request, "x", 0),
                  integer(runtime, request, "y", 0), width, height,
                  is(align, "left")    ? -1
                  : is(align, "right") ? 1
                                       : 0,
                  zx_truth(field(runtime, request, "fit")));
    free(value);
    free(family);
    return drawn ? zx_utf8(runtime, "{}") : zx_utf8(runtime, "{\"error\":\"request\"}");
  }
  if (is(op, "image")) {
    int id = image(raster, canvas);
    return id ? reply(runtime, "image", id)
              : zx_utf8(runtime, "{\"error\":\"memory\"}");
  }
  return zx_utf8(runtime, "{\"error\":\"request\"}");
}

static void dispose(void *state) {
  Raster *raster = state;
  for (int i = 0; i < MAX_CANVASES; i++) {
    release(&raster->canvases[i]);
  }
  zx_image_provider_close(raster->runtime, raster);
  free(raster);
}

#ifdef __EMSCRIPTEN__
static ptrdiff_t call_web(void *state, ptrdiff_t length, const uint16_t **response) {
  Raster *raster = state;
  ZxValue input = zx_void();
  if (length >= 0 && length <= MAX_REQUEST) {
    uint16_t *units = malloc((length + 1) * sizeof *units);
    if (units) {
      zx_web_request_units(0, length, units);
      input = zx_string(raster->runtime, units, length);
      free(units);
    }
  }
  ZxValue output = call(raster->runtime, raster, input);
  size_t size = output.heap->length;
  if (size > sizeof raster->response / sizeof *raster->response) {
    return -1;
  }
  memcpy(raster->response, output.heap->text, size * sizeof *raster->response);
  *response = raster->response;
  return (ptrdiff_t)size;
}
#endif

void zx_raster_prepare(ZxRuntime *runtime, void *platform) {
  (void)platform;
  Raster *raster = calloc(1, sizeof *raster);
  if (!raster) {
    zx_error("cannot allocate raster state");
  }
  raster->runtime = runtime;
  raster->base = zx_image_provider(runtime, load, result, raster);
#ifdef __EMSCRIPTEN__
  zx_web_register_service("raster", call_web, dispose, raster);
#else
  zx_register_service(runtime, "raster", call, raster, dispose);
#endif
}
