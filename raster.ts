import type { ImageHandle } from "ziran";
import { native, service } from "ziran";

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

type Transport = (request: string) => string | undefined;
const create: (
  host: Transport,
  width: number,
  height: number,
  color?: string
) => number = native("raster.createCanvas");
const free: (host: Transport, canvas: number) => void = native("raster.freeCanvas");
const clear: (host: Transport, canvas: number, color: string) => void =
  native("raster.clearCanvas");
const draw: (
  host: Transport,
  canvas: number,
  text: string,
  box: Box,
  style: TextStyle
) => boolean = native("raster.drawText");
const image: (host: Transport, canvas: number) => ImageHandle | undefined =
  native("raster.canvasImage");

/** A new canvas filled with COLOR (default clear); 0 when none can be made. */
export function createCanvas(width: number, height: number, color?: string): number {
  return create(host, width, height, color);
}

export function freeCanvas(canvas: number) {
  free(host, canvas);
}

export function clearCanvas(canvas: number, color: string) {
  clear(host, canvas, color);
}

/** Draws TEXT inside BOX; false when it could not. */
export function drawText(
  canvas: number,
  text: string,
  box: Box,
  style: TextStyle
): boolean {
  return draw(host, canvas, text, box, style);
}

/** A handle for the canvas's current pixels, or undefined. */
export function canvasImage(canvas: number): ImageHandle | undefined {
  return image(host, canvas);
}
