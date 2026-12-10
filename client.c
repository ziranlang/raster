#include "zx/json.h"

static ZxValue field(ZxRuntime *r, ZxValue value, const char *name) {
  return zx_get(r, value, zx_utf8(r, name));
}

static ZxValue field_or(ZxRuntime *r, ZxValue object, const char *name,
                        ZxValue default_value) {
  ZxValue value = field(r, object, name);
  return value.type == ZX_VOID ? default_value : zx_lua_text(r, value);
}

static ZxValue call(ZxRuntime *r, ZxValue transport, const char *const *names,
                    const ZxValue *values, size_t count) {
  ZxValue request = zx_object(r, NULL, NULL, 0);
  for (size_t i = 0; i < count; i++) {
    zx_set(r, request, zx_utf8(r, names[i]), values[i]);
  }
  ZxValue wire = zx_json_stringify(r, request);
  ZxValue reply = zx_call(r, transport, &wire, 1);
  if (reply.type != ZX_STRING) {
    return zx_void();
  }
  ZxValue parsed = zx_json_parse(r, reply, 1);
  if (!zx_truth(field(r, parsed, "ok"))) {
    return zx_void();
  }
  ZxValue value = field(r, parsed, "value");
  if (value.type != ZX_OBJECT && value.type != ZX_ARRAY) {
    return zx_void();
  }
  return field(r, value, "error").type == ZX_VOID ? value : zx_void();
}

static ZxValue create_canvas(ZxRuntime *r, ZxValue self, const ZxValue *args,
                             size_t count) {
  (void)self;
  if (count != 4) {
    return zx_number(0);
  }
  const char *names[] = {"op", "width", "height", "color"};
  ZxValue values[] = {zx_utf8(r, "create"), args[1], args[2], zx_lua_text(r, args[3])};
  ZxValue result = call(r, args[0], names, values, 4);
  ZxValue canvas = result.type == ZX_VOID ? zx_void() : field(r, result, "canvas");
  return canvas.type == ZX_NUMBER ? canvas : zx_number(0);
}

static ZxValue canvas_command(ZxRuntime *r, ZxValue transport, const char *op,
                              ZxValue canvas, ZxValue color) {
  const char *names[] = {"op", "canvas", "color"};
  ZxValue values[] = {zx_utf8(r, op), canvas, zx_lua_text(r, color)};
  return call(r, transport, names, values, 3);
}

static ZxValue free_canvas(ZxRuntime *r, ZxValue self, const ZxValue *args,
                           size_t count) {
  (void)self;
  if (count == 2) {
    canvas_command(r, args[0], "free", args[1], zx_void());
  }
  return zx_void();
}

static ZxValue clear_canvas(ZxRuntime *r, ZxValue self, const ZxValue *args,
                            size_t count) {
  (void)self;
  if (count == 3) {
    canvas_command(r, args[0], "clear", args[1], args[2]);
  }
  return zx_void();
}

static ZxValue draw_text(ZxRuntime *r, ZxValue self, const ZxValue *args,
                         size_t count) {
  (void)self;
  if (count != 5) {
    return zx_boolean(0);
  }
  ZxValue box = args[3], style = args[4];
  ZxValue fit = field(r, style, "fit");
  const char *names[] = {"op",    "canvas", "text", "x",      "y",
                         "width", "height", "size", "family", "weight",
                         "color", "align",  "fit"};
  ZxValue values[] = {zx_utf8(r, "text"),
                      args[1],
                      zx_lua_text(r, args[2]),
                      field(r, box, "x"),
                      field(r, box, "y"),
                      field(r, box, "width"),
                      field(r, box, "height"),
                      field(r, style, "size"),
                      field_or(r, style, "family", zx_utf8(r, "sans-serif")),
                      field_or(r, style, "weight", zx_number(400)),
                      field_or(r, style, "color", zx_utf8(r, "#000000")),
                      field_or(r, style, "align", zx_utf8(r, "center")),
                      zx_boolean(fit.type == ZX_BOOLEAN && fit.number != 0)};
  return zx_boolean(call(r, args[0], names, values, 13).type != ZX_VOID);
}

static ZxValue canvas_image(ZxRuntime *r, ZxValue self, const ZxValue *args,
                            size_t count) {
  (void)self;
  if (count != 2) {
    return zx_void();
  }
  ZxValue result = canvas_command(r, args[0], "image", args[1], zx_void());
  ZxValue image = result.type == ZX_VOID ? zx_void() : field(r, result, "image");
  if (image.type != ZX_NUMBER) {
    return zx_void();
  }
  ZxValue keys[] = {zx_utf8(r, "__ziranImage"), zx_utf8(r, "mime")};
  ZxValue values[] = {image, zx_utf8(r, "image/x-ziran-rgba")};
  return zx_object(r, keys, values, 2);
}

void zx_raster_register(ZxRuntime *r, void *platform) {
  (void)platform;
  zx_register_native(r, "raster.createCanvas", create_canvas);
  zx_register_native(r, "raster.freeCanvas", free_canvas);
  zx_register_native(r, "raster.clearCanvas", clear_canvas);
  zx_register_native(r, "raster.drawText", draw_text);
  zx_register_native(r, "raster.canvasImage", canvas_image);
}
