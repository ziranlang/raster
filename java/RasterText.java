package com.ziran.modules;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.Typeface;
import android.os.Build;
import java.nio.ByteBuffer;

/**
 * Android shapes and rasterizes raster text, as the browser does for the web
 * provider. C owns the canvas and blends the returned coverage.
 */
public final class RasterText {
    private final Paint paint =
        new Paint(Paint.ANTI_ALIAS_FLAG | Paint.SUBPIXEL_TEXT_FLAG);
    private final Rect bounds = new Rect();

    public RasterText(Context context) {
    }

    /** The first CSS family names a typeface; generic names map to Android's. */
    private static Typeface typeface(String families, int weight) {
        String family = families.split(",")[0].trim().replaceAll("^[\"']|[\"']$", "");
        Typeface base;
        switch (family.toLowerCase()) {
            case "serif":
                base = Typeface.SERIF;
                break;
            case "monospace":
                base = Typeface.MONOSPACE;
                break;
            case "":
            case "sans-serif":
            case "system-ui":
                base = Typeface.SANS_SERIF;
                break;
            default:
                base = Typeface.create(family, Typeface.NORMAL);
        }
        int clamped = Math.max(1, Math.min(weight, 1000));
        if (Build.VERSION.SDK_INT >= 28) {
            return Typeface.create(base, clamped, false);
        }
        return Typeface.create(base, clamped >= 600 ? Typeface.BOLD : Typeface.NORMAL);
    }

    /**
     * Draws VALUE in the WIDTH by HEIGHT box, centred down and placed across
     * by ALIGN; with FIT the size shrinks until each line's ink fits. Returns
     * the alpha coverage of the COLUMNS by ROWS part at LEFT, TOP.
     */
    public synchronized byte[] draw(String value, String family, float size, int weight,
        int width, int height, int align, boolean fit, int left, int top, int columns,
        int rows) {
        String[] lines = value.split("\r\n|[\r\n  ]", -1);
        paint.setTypeface(typeface(family, weight));
        float[] inkLeft = new float[lines.length], inkRight = new float[lines.length];
        for (int attempt = 0; attempt < 8; attempt++) {
            paint.setTextSize(size);
            boolean fits = true;
            for (int line = 0; line < lines.length; line++) {
                paint.getTextBounds(lines[line], 0, lines[line].length(), bounds);
                inkLeft[line] = -bounds.left;
                inkRight[line] = bounds.right;
                fits &= inkLeft[line] + inkRight[line] <= width;
            }
            if (!fit || size < 6 || fits) {
                break;
            }
            size *= 0.82f;
        }
        Paint.FontMetrics metrics = paint.getFontMetrics();
        float ascent = -metrics.ascent, lineHeight = ascent + metrics.descent;
        float baseline = (height - lines.length * lineHeight) / 2 + ascent;
        Bitmap bitmap = Bitmap.createBitmap(columns, rows, Bitmap.Config.ALPHA_8);
        Canvas canvas = new Canvas(bitmap);
        for (int line = 0; line < lines.length; line++) {
            float advance = inkLeft[line] + inkRight[line];
            float horizontal = align < 0 ? 0
                : align > 0              ? width - advance
                                         : (width - advance) / 2;
            canvas.drawText(lines[line], horizontal + inkLeft[line] - left,
                baseline + line * lineHeight - top, paint);
        }
        int stride = bitmap.getRowBytes();
        ByteBuffer pixels = ByteBuffer.allocate(stride * rows);
        bitmap.copyPixelsToBuffer(pixels);
        bitmap.recycle();
        byte[] coverage = new byte[columns * rows];
        for (int row = 0; row < rows; row++) {
            System.arraycopy(
                pixels.array(), row * stride, coverage, row * columns, columns);
        }
        return coverage;
    }

    public String call(String input) {
        return "{}";
    }

    public void close() {
    }
}
