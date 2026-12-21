// A program that draws text on a canvas, so its Android build links raster.
import { print } from "ziran";
import { canvasImage, createCanvas, drawText } from "../raster";

const canvas = createCanvas(64, 32, "#ffffff");
drawText(canvas, "Ab", { x: 0, y: 0, width: 64, height: 32 }, { size: 20 });
print(canvasImage(canvas) ? "drawn" : "no image");
