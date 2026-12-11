#include <ziran_value.h>

static zx_value field(zx_value value, const char *name) {
  return zxv_get(value, zxv_string(name));
}

static zx_value field_or(zx_value object, const char *name, zx_value default_value) {
  zx_value value = field(object, name);
  return zxv_equal(value, zxv_undefined()) ? default_value : value;
}

static zx_value call(zx_value transport, const char *const *names,
                     const zx_value *values, unsigned count) {
  zx_value request = zxv_object();
  for (unsigned i = 0; i < count; i++) {
    zxv_set(request, zxv_string(names[i]), values[i]);
  }
  zx_value wire = zxv_json_stringify(request);
  zx_value reply = zxv_call1(transport, wire);
  if (!zxv_is_string(reply)) {
    return zxv_undefined();
  }
  zx_value parsed = zxv_json_parse_safe(reply);
  if (!zxv_truth(field(parsed, "ok"))) {
    return zxv_undefined();
  }
  zx_value value = field(parsed, "value");
  if (zxv_equal(value, zxv_null()) ||
      (!zxv_is_array(value) && !zxv_equal(zxv_typeof(value), zxv_string("object")))) {
    return zxv_undefined();
  }
  return zxv_equal(field(value, "error"), zxv_undefined()) ? value : zxv_undefined();
}

zx_value zx_raster_create(zx_value transport, zx_value width, zx_value height,
                          zx_value color) {
  const char *names[] = {"op", "width", "height", "color"};
  zx_value values[] = {zxv_string("create"), width, height, color};
  zx_value result = call(transport, names, values, 4);
  zx_value canvas =
      zxv_equal(result, zxv_undefined()) ? zxv_undefined() : field(result, "canvas");
  return zxv_is_number(canvas) ? canvas : zxv_number(0);
}

static zx_value canvas_command(zx_value transport, const char *op, zx_value canvas,
                               zx_value color) {
  const char *names[] = {"op", "canvas", "color"};
  zx_value values[] = {zxv_string(op), canvas, color};
  return call(transport, names, values, 3);
}

void zx_raster_free(zx_value transport, zx_value canvas) {
  canvas_command(transport, "free", canvas, zxv_undefined());
}

void zx_raster_clear(zx_value transport, zx_value canvas, zx_value color) {
  canvas_command(transport, "clear", canvas, color);
}

zx_value zx_raster_draw(zx_value transport, zx_value canvas, zx_value text,
                        zx_value box, zx_value style) {
  zx_value fit = field(style, "fit");
  const char *names[] = {"op",    "canvas", "text", "x",      "y",
                         "width", "height", "size", "family", "weight",
                         "color", "align",  "fit"};
  zx_value values[] = {
      zxv_string("text"),
      canvas,
      text,
      field(box, "x"),
      field(box, "y"),
      field(box, "width"),
      field(box, "height"),
      field(style, "size"),
      field_or(style, "family", zxv_string("sans-serif")),
      field_or(style, "weight", zxv_number(400)),
      field_or(style, "color", zxv_string("#000000")),
      field_or(style, "align", zxv_string("center")),
      zxv_boolean(zxv_equal(zxv_typeof(fit), zxv_string("boolean")) && zxv_truth(fit))};
  return zxv_boolean(!zxv_equal(call(transport, names, values, 13), zxv_undefined()));
}

zx_value zx_raster_image(zx_value transport, zx_value canvas) {
  zx_value result = canvas_command(transport, "image", canvas, zxv_undefined());
  zx_value image =
      zxv_equal(result, zxv_undefined()) ? zxv_undefined() : field(result, "image");
  if (!zxv_is_number(image)) {
    return zxv_undefined();
  }
  zx_value value = zxv_object();
  zxv_set(value, zxv_string("__ziranImage"), image);
  zxv_set(value, zxv_string("mime"), zxv_string("image/x-ziran-rgba"));
  return value;
}
