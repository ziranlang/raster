// The browser shapes and rasterizes glyphs. C owns the canvas and blends the coverage.
mergeInto(LibraryManager.library, {
  zx_raster_text__deps: ["$UTF8ToString"],
  zx_raster_text(
    coverage,
    value,
    family,
    size,
    weight,
    width,
    height,
    align,
    fit,
    left,
    top,
    columns,
    rows
  ) {
    const canvas = new OffscreenCanvas(columns, rows);
    const context = canvas.getContext("2d", { willReadFrequently: true });
    if (!context) {
      return 0;
    }
    const lines = UTF8ToString(value).split(/\r\n|[\r\n\u2028\u2029]/);
    const fonts = UTF8ToString(family);
    let ink;
    for (let attempt = 0; attempt < 8; attempt++) {
      context.font = `${Math.max(1, Math.min(weight, 1000))} ${size}px ${fonts}`;
      ink = lines.map((line) => context.measureText(line));
      if (
        !fit ||
        size < 6 ||
        ink.every(
          (line) => line.actualBoundingBoxLeft + line.actualBoundingBoxRight <= width
        )
      ) {
        break;
      }
      size *= 0.82;
    }
    const ascent = ink[0].fontBoundingBoxAscent;
    const lineHeight = ascent + ink[0].fontBoundingBoxDescent;
    const baseline = (height - lines.length * lineHeight) / 2 + ascent;
    for (let line = 0; line < lines.length; line++) {
      const { actualBoundingBoxLeft, actualBoundingBoxRight } = ink[line];
      const advance = actualBoundingBoxLeft + actualBoundingBoxRight;
      const horizontal =
        align < 0 ? 0 : align > 0 ? width - advance : (width - advance) / 2;
      context.fillText(
        lines[line],
        horizontal + actualBoundingBoxLeft - left,
        baseline + line * lineHeight - top
      );
    }
    const pixels = context.getImageData(0, 0, columns, rows).data;
    for (let index = 0; index < columns * rows; index++) {
      HEAPU8[coverage + index] = pixels[index * 4 + 3];
    }
    return 1;
  }
});
