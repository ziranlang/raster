import { parseJson } from "ziran";
import type { ImageHandle } from "ziran";
import { service } from "ziran/host";

/*
 * Pixel canvases. A canvas is drawn on with the functions below; `canvasImage`
 * gives a handle for its current pixels that <img src> and 3D material maps
 * draw. Take a new handle after drawing: a changed canvas has a new one.
 *
 *   const sign = createCanvas(280, 124);
 *   drawText(sign, "Kitchen", { x: 0, y: 0, width: 280, height: 124 },
 *     { size: 90, color: "#3a200e", fit: true });
 *   <img src={canvasImage(sign)!} />
 */

export interface Box {
  x: number;
  y: number;
  width: number;
  height: number;
}

export interface TextStyle {
  /** Font size in pixels. */
  size: number;
  /** Font family list (default "sans-serif"). */
  family?: string;
  /** CSS weight, 100 to 900 (default 400). */
  weight?: number;
  /** "#rrggbb" or "#rrggbbaa" (default black). */
  color?: string;
  /** Across the box (default "center"); text is always centred down it. */
  align?: "left" | "center" | "right";
  /** Shrink the size until the text fits the box's width. */
  fit?: boolean;
}

const host = service("raster");

function call(request: unknown): Record<string, unknown> | undefined {
  const reply = host(JSON.stringify(request));
  if (reply === undefined) {
    return undefined;
  }
  const parsed = parseJson(reply);
  if (!parsed.ok || typeof parsed.value !== "object" || parsed.value === null) {
    return undefined;
  }
  const value = parsed.value as Record<string, unknown>;
  return value.error === undefined ? value : undefined;
}

/** A new canvas filled with COLOR (default clear); 0 when none can be made. */
export function createCanvas(width: number, height: number, color?: string): number {
  const result = call({ op: "create", width: width, height: height, color: color });
  return result !== undefined && typeof result.canvas === "number" ? result.canvas : 0;
}

export function freeCanvas(canvas: number) {
  call({ op: "free", canvas: canvas });
}

export function clearCanvas(canvas: number, color: string) {
  call({ op: "clear", canvas: canvas, color: color });
}

/** Draws TEXT inside BOX; false when it could not. */
export function drawText(
  canvas: number,
  text: string,
  box: Box,
  style: TextStyle
): boolean {
  return (
    call({
      op: "text",
      canvas: canvas,
      text: text,
      x: box.x,
      y: box.y,
      width: box.width,
      height: box.height,
      size: style.size,
      family: style.family === undefined ? "sans-serif" : style.family,
      weight: style.weight === undefined ? 400 : style.weight,
      color: style.color === undefined ? "#000000" : style.color,
      align: style.align === undefined ? "center" : style.align,
      fit: style.fit === true
    }) !== undefined
  );
}

/** A handle for the canvas's current pixels, or undefined. */
export function canvasImage(canvas: number): ImageHandle | undefined {
  const result = call({ op: "image", canvas: canvas });
  return result !== undefined && typeof result.image === "number"
    ? { __ziranImage: result.image, mime: "image/x-ziran-rgba" }
    : undefined;
}
