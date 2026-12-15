#ifndef ZIRAN_RASTER_TRUETYPE_H
#define ZIRAN_RASTER_TRUETYPE_H
/* Portable, unhinted TrueType outlines. Table views borrow the font bytes.
 * Glyph masks own their bytes and outlive the font. All offsets are relative
 * to the containing table or subtable, in big-endian byte order. */
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>

typedef struct ZrTtView {
  const unsigned char *p;
  int n;
} ZrTtView;

typedef struct ZrTtFace {
  ZrTtView cmap, loca, glyf, hmtx;
  int ascent, descent, metrics, count, wide;
} ZrTtFace;

typedef struct ZrTtMask {
  unsigned char *pixels;
  int x, y, width, height, advance;
} ZrTtMask;

static inline ZrTtView zr_tt_slice(ZrTtView v, unsigned off, unsigned n) {
  if (!v.p || off > (unsigned)v.n || n > (unsigned)v.n - off) {
    return (ZrTtView){0};
  }
  return (ZrTtView){v.p + off, n};
}

static inline int zr_tt_u16(ZrTtView v, int i) {
  if (i < 0 || i > v.n - 2) {
    return 0;
  }
  return 256 * v.p[i] + v.p[i + 1];
}

static inline int zr_tt_s16(ZrTtView v, int i) {
  int n = zr_tt_u16(v, i);
  return n >= 32768 ? n - 65536 : n;
}

static inline unsigned zr_tt_u32(ZrTtView v, int i) {
  if (i < 0 || i > v.n - 4) {
    return 0;
  }
  return (unsigned)zr_tt_u16(v, i) * 65536u + zr_tt_u16(v, i + 2);
}

static inline ZrTtView zr_tt_table(ZrTtView file, const char *tag) {
  int count = zr_tt_u16(file, 4);
  for (int i = 0; i < count; i++) {
    int at = 12 + i * 16;
    if (at > file.n - 16) {
      break;
    }
    if (!memcmp(file.p + at, tag, 4)) {
      return zr_tt_slice(file, zr_tt_u32(file, at + 8), zr_tt_u32(file, at + 12));
    }
  }
  return (ZrTtView){0};
}

static inline int zr_tt_open(ZrTtFace *face, const unsigned char *bytes, int length) {
  if (!face || !bytes || length < 12) {
    return 0;
  }
  ZrTtView file = {bytes, length};
  if (zr_tt_u32(file, 0) != 65536 && memcmp(bytes, "true", 4)) {
    return 0;
  }
  ZrTtView head = zr_tt_table(file, "head"), hhea = zr_tt_table(file, "hhea"),
           cmap = zr_tt_table(file, "cmap"), maxp = zr_tt_table(file, "maxp");
  if (head.n < 54 || hhea.n < 36 || maxp.n < 6 || cmap.n < 4) {
    return 0;
  }
  ZrTtFace f = {0};
  f.ascent = zr_tt_s16(hhea, 4);
  f.descent = zr_tt_s16(hhea, 6);
  f.metrics = zr_tt_u16(hhea, 34);
  f.count = zr_tt_u16(maxp, 4);
  f.wide = zr_tt_u16(head, 50);
  f.loca = zr_tt_table(file, "loca");
  f.glyf = zr_tt_table(file, "glyf");
  f.hmtx = zr_tt_table(file, "hmtx");
  if (f.ascent <= f.descent || f.wide > 1 || !f.metrics || f.metrics > f.count ||
      f.hmtx.n < 4 * f.metrics || !f.glyf.n ||
      f.loca.n < (f.count + 1) * (f.wide ? 4 : 2)) {
    return 0;
  }
  int rank = 0;
  for (int i = 0; i < zr_tt_u16(cmap, 2); i++) {
    int at = 4 + 8 * i;
    if (at > cmap.n - 8) {
      return 0;
    }
    int platform = zr_tt_u16(cmap, at), encoding = zr_tt_u16(cmap, at + 2);
    if (platform != 0 && !(platform == 3 && (encoding == 1 || encoding == 10))) {
      continue;
    }
    unsigned off = zr_tt_u32(cmap, at + 4);
    if (off >= (unsigned)cmap.n) {
      continue;
    }
    ZrTtView sub = zr_tt_slice(cmap, off, cmap.n - off);
    int format = zr_tt_u16(sub, 0);
    int priority = format == 12 ? 3 : format == 4 ? 2 : format == 0 ? 1 : 0;
    if (priority <= rank) {
      continue;
    }
    sub = zr_tt_slice(sub, 0,
                      format == 12 ? zr_tt_u32(sub, 4) : (unsigned)zr_tt_u16(sub, 2));
    if (sub.n < (format == 12 ? 16 : format == 4 ? 24 : 262)) {
      continue;
    }
    f.cmap = sub;
    rank = priority;
  }
  if (!rank) {
    return 0;
  }
  *face = f;
  return 1;
}

static inline int zr_tt_index(const ZrTtFace *f, int cp) {
  if (cp < 0 || cp > 0x10ffff) {
    return 0;
  }
  ZrTtView map = f->cmap;
  int kind = zr_tt_u16(map, 0), index = 0;
  if (kind == 12) {
    unsigned groups = zr_tt_u32(map, 12);
    if (groups > (unsigned)(map.n - 16) / 12) {
      return 0;
    }
    int lo = 0, hi = groups;
    while (lo < hi) {
      int mid = (lo + hi) / 2, at = 16 + mid * 12;
      unsigned start = zr_tt_u32(map, at);
      if ((unsigned)cp < start) {
        hi = mid;
      } else if ((unsigned)cp > zr_tt_u32(map, at + 4)) {
        lo = mid + 1;
      } else {
        unsigned first = zr_tt_u32(map, at + 8);
        if (first > 65535) {
          return 0;
        }
        index = first + cp - start;
        break;
      }
    }
  } else if (kind == 4 && cp <= 65535) {
    int count = zr_tt_u16(map, 6) / 2;
    if (count < 1 || 16 + 8 * count > map.n) {
      return 0;
    }
    int lo = 0, hi = count;
    while (lo < hi) {
      int mid = (lo + hi) / 2;
      if (zr_tt_u16(map, 14 + 2 * mid) < cp) {
        lo = mid + 1;
      } else {
        hi = mid;
      }
    }
    if (lo == count) {
      return 0;
    }
    int at = 16 + 2 * count + 2 * lo, first = zr_tt_u16(map, at),
        delta = zr_tt_s16(map, at + 2 * count);
    if (cp < first) {
      return 0;
    }
    at += 4 * count;
    int offset = zr_tt_u16(map, at);
    index = offset ? zr_tt_u16(map, at + offset + 2 * (cp - first)) : cp;
    if (index || !offset) {
      index = (index + delta) & 65535;
    }
  } else if (kind == 0 && cp < 256) {
    index = map.p[6 + cp];
  }
  return index > 0 && index < f->count ? index : 0;
}

static inline ZrTtView zr_tt_outline(const ZrTtFace *f, int id) {
  if (id < 0 || id >= f->count) {
    return (ZrTtView){0};
  }
  unsigned a = f->wide ? zr_tt_u32(f->loca, 4 * id) : 2u * zr_tt_u16(f->loca, 2 * id);
  unsigned b =
      f->wide ? zr_tt_u32(f->loca, 4 * id + 4) : 2u * zr_tt_u16(f->loca, 2 * id + 2);
  return zr_tt_slice(f->glyf, a, b - a);
}

typedef struct ZrTtPoint {
  float x, y;
  int flags;
} ZrTtPoint;

typedef struct ZrTtSegment {
  float x0, y0, x1, y1;
} ZrTtSegment;

typedef struct ZrTtPath {
  ZrTtSegment *edges;
  int count, capacity, parts;
  float flatness;
} ZrTtPath;

typedef struct ZrTtMatrix {
  float a, b, c, d, x, y;
} ZrTtMatrix;

static inline int zr_tt_line(ZrTtPath *path, ZrTtPoint a, ZrTtPoint b) {
  if (a.x == b.x && a.y == b.y) {
    return 1;
  }
  if (path->count == path->capacity) {
    if (path->capacity >= 1048576) {
      return 0;
    }
    int n = path->capacity ? path->capacity * 2 : 64;
    ZrTtSegment *next = realloc(path->edges, n * sizeof(ZrTtSegment));
    if (!next) {
      return 0;
    }
    path->edges = next;
    path->capacity = n;
  }
  path->edges[path->count++] = (ZrTtSegment){a.x, a.y, b.x, b.y};
  return 1;
}

static inline ZrTtPoint zr_tt_mid(ZrTtPoint a, ZrTtPoint b) {
  return (ZrTtPoint){(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f, 1};
}

static inline int zr_tt_quad(ZrTtPath *path, ZrTtPoint a, ZrTtPoint control,
                             ZrTtPoint b, int depth) {
  ZrTtPoint left = zr_tt_mid(a, control), right = zr_tt_mid(control, b),
            mid = zr_tt_mid(left, right);
  float dx = (a.x + b.x) * 0.5f - mid.x, dy = (a.y + b.y) * 0.5f - mid.y;
  if (depth >= 16 || dx * dx + dy * dy <= path->flatness * path->flatness) {
    return zr_tt_line(path, a, b);
  }
  return zr_tt_quad(path, a, left, mid, depth + 1) &&
         zr_tt_quad(path, mid, right, b, depth + 1);
}

static inline ZrTtPoint zr_tt_transform(ZrTtPoint p, ZrTtMatrix m) {
  return (ZrTtPoint){m.a * p.x + m.c * p.y + m.x, m.b * p.x + m.d * p.y + m.y, p.flags};
}

/* Resolve implied vertices on the integer design grid before scaling. */
static inline ZrTtPoint zr_tt_implied(ZrTtPoint a, ZrTtPoint b, ZrTtMatrix m) {
  ZrTtPoint point = zr_tt_mid(a, b);
  point.x = floor(point.x);
  point.y = floor(point.y);
  return zr_tt_transform(point, m);
}

/* Consecutive off-curve points imply an on-curve midpoint, including
 * the pair across the contour boundary. */
static inline int zr_tt_contour(ZrTtPath *path, ZrTtPoint *p, int n, ZrTtMatrix m) {
  if (n < 2) {
    return 1;
  }
  int i = 0;
  ZrTtPoint start;
  if (p[0].flags & 1) {
    start = zr_tt_transform(p[0], m);
    i++;
  } else if (p[n - 1].flags & 1) {
    start = zr_tt_transform(p[n - 1], m);
    n--;
  } else {
    start = zr_tt_implied(p[n - 1], p[0], m);
  }
  ZrTtPoint from = start;
  while (i < n) {
    ZrTtPoint point = zr_tt_transform(p[i++], m);
    if (point.flags & 1) {
      if (!zr_tt_line(path, from, point)) {
        return 0;
      }
      from = point;
    } else {
      ZrTtPoint to = start;
      if (i < n) {
        if (p[i].flags & 1) {
          to = zr_tt_transform(p[i++], m);
        } else {
          to = zr_tt_implied(p[i - 1], p[i], m);
        }
      }
      if (!zr_tt_quad(path, from, point, to, 0)) {
        return 0;
      }
      from = to;
    }
  }
  return zr_tt_line(path, from, start);
}

/* Flags use separate run lengths for point attributes and deltas for each
 * coordinate axis. Validate the complete run before writing any points. */
static inline int zr_tt_points(ZrTtView v, int at, ZrTtPoint *p, int n) {
  for (int i = 0; i < n;) {
    if (at >= v.n) {
      return 0;
    }
    int flag = v.p[at++], repeat = 1;
    if (flag & 8) {
      if (at >= v.n) {
        return 0;
      }
      repeat += v.p[at++];
    }
    if (repeat > n - i) {
      return 0;
    }
    while (repeat--) {
      p[i++].flags = flag;
    }
  }
  for (int axis = 0; axis < 2; axis++) {
    int value = 0;
    for (int i = 0; i < n; i++) {
      int same = p[i].flags & (16 << axis);
      if (p[i].flags & (2 << axis)) {
        if (at >= v.n) {
          return 0;
        }
        int delta = v.p[at++];
        value += same ? delta : -delta;
      } else if (!same) {
        if (at > v.n - 2) {
          return 0;
        }
        value += zr_tt_s16(v, at);
        at += 2;
      }
      if (value < -32768 || value > 32767) {
        return 0;
      }
      if (axis == 0) {
        p[i].x = value;
      } else {
        p[i].y = value;
      }
    }
  }
  return 1;
}

static inline int zr_tt_path(const ZrTtFace *f, int id, ZrTtPath *path, ZrTtMatrix m,
                             int depth) {
  if (depth > 16 || ++path->parts > 4096) {
    return 0;
  }
  ZrTtView v = zr_tt_outline(f, id);
  if (!v.p) {
    return 0;
  }
  if (!v.n) {
    return 1;
  }
  if (v.n < 10) {
    return 0;
  }
  int contours = zr_tt_s16(v, 0);
  if (contours == 0) {
    return 1;
  }
  if (contours > 0) {
    int at = 10 + 2 * contours;
    if (at > v.n - 2) {
      return 0;
    }
    int n = zr_tt_u16(v, at - 2) + 1;
    at += 2 + zr_tt_u16(v, at);
    if (at >= v.n) {
      return 0;
    }
    ZrTtPoint *p = calloc(n, sizeof(ZrTtPoint));
    if (!p) {
      return 0;
    }
    int ok = zr_tt_points(v, at, p, n), first = 0;
    for (int j = 0; ok && j < contours; j++) {
      int last = zr_tt_u16(v, 10 + j * 2);
      ok = last >= first && last < n &&
           zr_tt_contour(path, p + first, last - first + 1, m);
      first = last + 1;
    }
    free(p);
    return ok;
  }
  int flags = 0, at = 10;
  do {
    if (at > v.n - 4) {
      return 0;
    }
    flags = zr_tt_u16(v, at);
    int child = zr_tt_u16(v, at + 2);
    at += 4;
    /* Point-matched components require original point indices. */
    if (!(flags & 2)) {
      return 0;
    }
    int dx, dy;
    if (at > v.n - ((flags & 1) ? 4 : 2)) {
      return 0;
    }
    if (flags & 1) {
      dx = zr_tt_s16(v, at);
      dy = zr_tt_s16(v, at + 2);
      at += 4;
    } else {
      if (at > v.n - 2) {
        return 0;
      }
      dx = v.p[at++];
      dy = v.p[at++];
      if (dx >= 128) {
        dx -= 256;
      }
      if (dy >= 128) {
        dy -= 256;
      }
    }
    float a = 1, b = 0, c = 0, d = 1;
    if (at > v.n - ((flags & 8) ? 2 : (flags & 64) ? 4 : (flags & 128) ? 8 : 0)) {
      return 0;
    }
    if (flags & 8) {
      a = d = zr_tt_s16(v, at) / 16384.0f;
      at += 2;
    } else if (flags & 64) {
      a = zr_tt_s16(v, at) / 16384.0f;
      d = zr_tt_s16(v, at + 2) / 16384.0f;
      at += 4;
    } else if (flags & 128) {
      a = zr_tt_s16(v, at) / 16384.0f;
      b = zr_tt_s16(v, at + 2) / 16384.0f;
      c = zr_tt_s16(v, at + 4) / 16384.0f;
      d = zr_tt_s16(v, at + 6) / 16384.0f;
      at += 8;
    }
    if (at > v.n) {
      return 0;
    }
    float x = dx, y = dy;
    if (flags & 2048) {
      x = a * dx + c * dy;
      y = b * dx + d * dy;
    }
    ZrTtMatrix next = {m.a * a + m.c * b,       m.b * a + m.d * b,
                       m.a * c + m.c * d,       m.b * c + m.d * d,
                       m.a * x + m.c * y + m.x, m.b * x + m.d * y + m.y};
    if (!zr_tt_path(f, child, path, next, depth + 1)) {
      return 0;
    }
  } while (flags & 32);
  return 1;
}

/* Integral of clamp(x,0,1). A line segment sweeps a signed trapezoid
 * through the current row. Subtract the clipped integral at each pixel. */
static inline float zr_tt_integral(float x) {
  return x <= 0 ? 0 : x >= 1 ? x - 0.5f : x * x * 0.5f;
}

static inline int zr_tt_coverage(const ZrTtPath *path, ZrTtMask *mask) {
  /* Each edge contributes partial coverage between the two intersections,
   * then constant coverage to their right. Accumulate the latter once. */
  int w = mask->width;
  if (w > 2147483647 / (2 * (int)sizeof(float))) {
    return 0;
  }
  float *rowData = calloc(w * 2, sizeof(float));
  if (!rowData) {
    return 0;
  }
  float *steps = rowData + w;
  for (int row = 0; row < mask->height; row++) {
    memset(rowData, 0, w * 2 * sizeof(float));
    for (int i = 0; i < path->count; i++) {
      ZrTtSegment e = path->edges[i];
      int down = e.y0 < e.y1;
      float top = down ? e.y0 : e.y1, bot = down ? e.y1 : e.y0;
      if (top < row) {
        top = row;
      }
      if (bot > row + 1) {
        bot = row + 1;
      }
      if (top >= bot) {
        continue;
      }
      float slope = (e.x1 - e.x0) / (e.y1 - e.y0);
      float x = down ? e.x0 : e.x1, y = down ? e.y0 : e.y1;
      float x0 = x + slope * (top - y), x1 = x + slope * (bot - y);
      float lo = x0 < x1 ? x0 : x1, hi = x0 > x1 ? x0 : x1;
      if (lo >= w) {
        continue;
      }
      float delta = down ? bot - top : top - bot;
      int start = lo <= 0 ? 0 : (int)lo, end = hi <= 0   ? 0
                                               : hi >= w ? w
                                                         : (int)ceil(hi);
      if (end < w) {
        steps[end] += delta;
      }
      for (int col = start; col < end; col++) {
        float a = col + 1 - x0, b = col + 1 - x1;
        float width = fabs(a - b) < 1e-6f
                          ? (a + b) * 0.5f
                          : (zr_tt_integral(b) - zr_tt_integral(a)) / (b - a);
        rowData[col] += width * delta;
      }
    }
    float sum = 0;
    for (int col = 0; col < w; col++) {
      sum += steps[col];
      float area = fabs(rowData[col] + sum);
      mask->pixels[row * w + col] = area >= 1 ? 255 : (int)(area * 255 + 0.5f);
    }
  }
  free(rowData);
  return 1;
}

static inline void zr_tt_distance(const ZrTtPath *path, ZrTtMask *mask, float edge,
                                  float scale) {
  for (int y = 0; y < mask->height; y++) {
    for (int x = 0; x < mask->width; x++) {
      float px = x + 0.5f, py = y + 0.5f, nearest = 1e30f;
      int winding = 0;
      for (int i = 0; i < path->count; i++) {
        ZrTtSegment e = path->edges[i];
        float dx = e.x1 - e.x0, dy = e.y1 - e.y0;
        float u = px - e.x0, v = py - e.y0;
        if ((e.y0 > py) != (e.y1 > py) && u < dx * v / dy) {
          winding += dy > 0 ? 1 : -1;
        }
        float t = (u * dx + v * dy) / (dx * dx + dy * dy);
        t = t < 0 ? 0 : t > 1 ? 1 : t;
        u -= t * dx;
        v -= t * dy;
        float d = u * u + v * v;
        if (d < nearest) {
          nearest = d;
        }
      }
      float value = edge + (winding ? scale : -scale) * sqrt(nearest);
      mask->pixels[y * mask->width + x] = value < 0     ? 0
                                          : value > 255 ? 255
                                                        : (int)value;
    }
  }
}

static inline int zr_tt_mask(const ZrTtFace *f, int id, float scale, int padding,
                             float edge, float distanceScale, ZrTtMask *mask) {
  if (!f || !mask || id <= 0 || id >= f->count || !(scale > 0 && scale <= 1024) ||
      padding < 0 || padding > 1024) {
    return 0;
  }
  ZrTtView v = zr_tt_outline(f, id);
  if (!v.p || (v.n && v.n < 10)) {
    return 0;
  }
  *mask = (ZrTtMask){0};
  int metric = id < f->metrics ? id : f->metrics - 1;
  mask->advance = (int)(zr_tt_u16(f->hmtx, metric * 4) * scale);
  if (!v.n || !zr_tt_s16(v, 0)) {
    return 1;
  }
  int x0 = (int)floor(zr_tt_s16(v, 2) * scale) - padding,
      y0 = (int)floor(-zr_tt_s16(v, 8) * scale) - padding;
  int x1 = (int)ceil(zr_tt_s16(v, 6) * scale) + padding,
      y1 = (int)ceil(-zr_tt_s16(v, 4) * scale) + padding;
  int w = x1 - x0, h = y1 - y0;
  if (w < 0 || h < 0) {
    return 0;
  }
  if (!w || !h) {
    return 1;
  }
  if (w > 2147483647 / h) {
    return 0;
  }
  ZrTtPath path = {0};
  /* In distance mode a fraction of a pixel can represent many levels.
   * Limit curve flattening error to half one distance sample. */
  path.flatness = distanceScale != 0 ? fmin(0.35f, 0.5f / fabs(distanceScale)) : 0.35f;
  ZrTtMatrix m = {scale, 0, 0, -scale, -x0, -y0};
  if (!zr_tt_path(f, id, &path, m, 0)) {
    free(path.edges);
    return 0;
  }
  unsigned char *pixels = malloc(w * h);
  if (!pixels) {
    free(path.edges);
    return 0;
  }
  *mask = (ZrTtMask){pixels, x0, y0, w, h, mask->advance};
  if (distanceScale != 0) {
    zr_tt_distance(&path, mask, edge, distanceScale);
  } else if (!zr_tt_coverage(&path, mask)) {
    free(path.edges);
    free(pixels);
    *mask = (ZrTtMask){0};
    return 0;
  }
  free(path.edges);
  return 1;
}
#endif
