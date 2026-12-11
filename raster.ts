import type { ImageHandle } from "ziran";
import { service } from "ziran";
import {
  zx_raster_create,
  zx_raster_free,
  zx_raster_clear,
  zx_raster_draw,
  zx_raster_image
} from "./client.c";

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
const create = zx_raster_create as (
  host: Transport,
  width: number,
  height: number,
  color?: string
) => number;
const free = zx_raster_free as (host: Transport, canvas: number) => void;
const clear = zx_raster_clear as (
  host: Transport,
  canvas: number,
  color: string
) => void;
const draw = zx_raster_draw as (
  host: Transport,
  canvas: number,
  text: string,
  box: Box,
  style: TextStyle
) => boolean;
const image = zx_raster_image as (
  host: Transport,
  canvas: number
) => ImageHandle | undefined;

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
