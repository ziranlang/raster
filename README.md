# Raster

Pixel canvases. Draw on a canvas, then show it with an
image handle that `<img src>` and 3D material maps accept:

```ts
import { canvasImage, createCanvas, drawText } from "../../modules/raster/raster";

const sign = createCanvas(280, 124);
drawText(sign, "Kitchen", { x: 14, y: 0, width: 252, height: 124 },
  { size: 90, color: "#3a200e", fit: true });
const image = canvasImage(sign);
```

A canvas holds straight RGBA pixels, up to 4096 pixels on a side and 64
canvases at once. `drawText` lays text out with the platform's fonts (Pango
on Linux, Android's text stack on Android), centred down its box and placed across it by `align`; `fit`
shrinks the size until the text's ink fits the box's width. Take a new handle
with `canvasImage` after drawing: a changed canvas has a new one, which hosts
decode again, while an unchanged canvas keeps its handle.

The `raster` service supplies its handles through the runtime's image
providers as `image/x-ziran-rgba` (width and height as little-endian 32-bit
numbers, then the pixels). Linux uses Pango and Cairo for text. The browser
uses the same C canvas and image provider in WebAssembly, with Canvas 2D
supplying glyph coverage from the browser's active fonts. Android compiles the
same C canvas natively; `java/RasterText.java` supplies the glyph coverage with
the same line, alignment and fitting rules.

The C client compiles to portable ZX. Request construction, reply validation,
defaults and image handles run on every ZX runner without a native binding
provider. Pixel storage and font rasterization remain the `raster` platform
service described above.

Native providers share the SDK's `platform/x11/surface.h` helpers for Cairo
pixel surfaces, Pango text and the RGBA image-provider encoding. This header
does not open a display. Raster and Terminal use those same primitives while
their callers retain drawing coordinates, clips, colors and ordering.
