/* A lossless VP8L encoder: a palette or the predictor and subtract-green
 * transforms, copies of earlier pixels, a color cache and prefix codes. */
#ifndef ZIRAN_RASTER_WEBP_WRITE_H
#define ZIRAN_RASTER_WEBP_WRITE_H
#include "webp_lossless.h"

typedef struct {
  uint8_t *bytes;
  size_t size, room;
  uint32_t value;
  int bits, failed;
} ZrwOut;

static void zrw_put(ZrwOut *o, uint32_t value, int bits) {
  /* At most 16 new bits join at most 7 old ones. */
  o->value |= value << o->bits;
  o->bits += bits;
  if (o->size + 3 > o->room && !o->failed) {
    size_t room = o->room ? o->room * 2 : 4096;
    uint8_t *bytes = room > o->room ? realloc(o->bytes, room) : 0;
    if (bytes) {
      o->bytes = bytes;
      o->room = room;
    } else {
      o->failed = 1;
    }
  }
  for (; o->bits >= 8; o->bits -= 8, o->value >>= 8) {
    if (!o->failed) {
      o->bytes[o->size++] = o->value;
    }
  }
}

/* log2(v) * 256, rounded down. Integers keep the output the same everywhere. */
static uint32_t zrw_log2(uint32_t v) {
  uint32_t whole = 0, part = 0;
  for (; v >> whole > 1; whole++)
    ;
  uint32_t m = whole > 15 ? v >> (whole - 15) : v << (15 - whole);
  for (int k = 0; k < 8; k++) {
    m = m * m >> 15;
    part <<= 1;
    if (m >> 16) {
      m >>= 1;
      part |= 1;
    }
  }
  return whole << 8 | part;
}

/* Bits, times 256, that an ideal code spends on the counted symbols. */
static uint64_t zrw_entropy(const uint32_t *counts, uint32_t size) {
  uint64_t bits = 0;
  uint32_t total = 0;
  for (uint32_t k = 0; k < size; k++) {
    total += counts[k];
    if (counts[k] > 1) {
      bits += (uint64_t)counts[k] * zrw_log2(counts[k]);
    }
  }
  return total ? (uint64_t)total * zrw_log2(total) - bits : 0;
}

typedef struct {
  uint32_t count;
  int16_t left, right;
} ZrwNode;

/* Code lengths of at most `limit` bits. Rare symbols count for more until the
 * tree is flat enough. `nodes` has room for twice the symbols. */
static void zrw_code_lengths(const uint32_t *counts, uint32_t size, int limit,
                             uint8_t *lengths, ZrwNode *nodes, uint16_t *order) {
  for (uint32_t least = 1;; least *= 2) {
    uint32_t used = 0;
    memset(lengths, 0, size);
    for (uint32_t k = 0; k < size; k++) {
      if (counts[k]) {
        nodes[used] = (ZrwNode){counts[k] > least ? counts[k] : least, -1, k};
        order[used] = used;
        used++;
      }
    }
    if (used < 2) {
      if (used) {
        lengths[nodes[0].right] = 1;
      }
      return;
    }
    /* A heap with the smallest count on top. */
#define ZRW_LESS(a, b)                                                                 \
  (nodes[a].count < nodes[b].count || (nodes[a].count == nodes[b].count && (a) < (b)))
    uint32_t heap = used, top = used;
    for (uint32_t start = used / 2; heap > 1;) {
      uint16_t item;
      if (start) {
        item = order[--start];
      } else {
        /* Join the two smallest: the top and the next top. */
        uint16_t first = order[0];
        item = order[--heap];
        uint32_t at = 0, child;
        for (; (child = 2 * at + 1) < heap; at = child) {
          child += child + 1 < heap && ZRW_LESS(order[child + 1], order[child]);
          if (!ZRW_LESS(order[child], item)) {
            break;
          }
          order[at] = order[child];
        }
        order[at] = item;
        uint16_t second = order[0];
        nodes[top] = (ZrwNode){nodes[first].count + nodes[second].count, first, second};
        item = top++;
      }
      uint32_t at = start, child;
      for (; (child = 2 * at + 1) < heap; at = child) {
        child += child + 1 < heap && ZRW_LESS(order[child + 1], order[child]);
        if (!ZRW_LESS(order[child], item)) {
          break;
        }
        order[at] = order[child];
      }
      order[at] = item;
    }
#undef ZRW_LESS
    /* Reuse the counts of the inner nodes as depths, from the root down. */
    int deepest = 0;
    nodes[top - 1].count = 0;
    for (uint32_t k = top; k-- > used;) {
      nodes[nodes[k].left].count = nodes[k].count + 1;
      nodes[nodes[k].right].count = nodes[k].count + 1;
    }
    for (uint32_t k = 0; k < used; k++) {
      int depth = nodes[k].count;
      if (depth > deepest) {
        deepest = depth;
      }
      lengths[nodes[k].right] = depth;
    }
    if (deepest <= limit) {
      return;
    }
  }
}

/* The codes, reversed, because they are written from the lowest bit. */
static void zrw_code_bits(const uint8_t *lengths, uint32_t size, uint16_t *codes) {
  uint32_t code = 0;
  for (uint32_t length = 1; length < 16; length++, code <<= 1) {
    for (uint32_t k = 0; k < size; k++) {
      if (lengths[k] == length) {
        uint32_t reversed = 0;
        for (uint32_t b = 0; b < length; b++) {
          reversed |= (code >> b & 1) << (length - 1 - b);
        }
        codes[k] = reversed;
        code++;
      }
    }
  }
}

/* The largest alphabet: literals, lengths and an 11-bit color cache. */
#define ZRW_MAX_SYMBOLS (280 + 2048)

typedef struct {
  uint32_t counts[ZRW_MAX_SYMBOLS];
  uint8_t lengths[ZRW_CODES][ZRW_MAX_SYMBOLS];
  uint16_t codes[ZRW_CODES][ZRW_MAX_SYMBOLS];
  ZrwNode nodes[2 * ZRW_MAX_SYMBOLS];
  uint16_t order[ZRW_MAX_SYMBOLS];
} ZrwCoder;

/* Runs of equal lengths as (symbol | extra << 8). Returns how many. */
static uint32_t zrw_length_runs(const uint8_t *lengths, uint32_t size, uint16_t *runs) {
  uint32_t n = 0, previous = 8;
  for (uint32_t k = 0; k < size;) {
    uint32_t v = lengths[k], run = 1;
    while (k + run < size && lengths[k + run] == v) {
      run++;
    }
    k += run;
    if (v && v != previous) {
      runs[n++] = previous = v;
      run--;
    }
    while (run) {
      uint32_t most = v ? 6 : 138, part = run < most ? run : most;
      if (part < 3) {
        runs[n++] = v;
        run--;
        continue;
      }
      runs[n++] = v           ? 16 | (part - 3) << 8
                  : part < 11 ? 17 | (part - 3) << 8
                              : 18 | (part - 11) << 8;
      run -= part;
    }
  }
  return n;
}

/* Choose a code for `counts`, write it and leave it in `slot`. */
static void zrw_write_code(ZrwOut *o, ZrwCoder *c, const uint32_t *counts,
                           uint32_t size, int slot) {
  static const uint8_t extra[3] = {2, 3, 7};
  uint8_t *lengths = c->lengths[slot];
  uint32_t used = 0, symbols[2] = {0};
  for (uint32_t k = 0; k < size; k++) {
    if (counts[k]) {
      if (used < 2) {
        symbols[used] = k;
      }
      used++;
    }
  }
  if (used <= 2 && symbols[0] < 256 && symbols[1] < 256) {
    memset(lengths, 0, size);
    memset(c->codes[slot], 0, size * sizeof *c->codes[slot]);
    zrw_put(o, 1, 1);
    zrw_put(o, used == 2, 1);
    zrw_put(o, symbols[0] > 1, 1);
    zrw_put(o, symbols[0], symbols[0] > 1 ? 8 : 1);
    if (used == 2) {
      zrw_put(o, symbols[1], 8);
      lengths[symbols[0]] = lengths[symbols[1]] = 1;
      c->codes[slot][symbols[1]] = 1;
    }
    return;
  }
  zrw_code_lengths(counts, size, 15, lengths, c->nodes, c->order);
  zrw_code_bits(lengths, size, c->codes[slot]);
  uint16_t runs[ZRW_MAX_SYMBOLS], codes[19];
  uint32_t run_counts[19] = {0}, last = 19;
  uint8_t run_lengths[19];
  uint32_t n = zrw_length_runs(lengths, size, runs);
  for (uint32_t k = 0; k < n; k++) {
    run_counts[runs[k] & 255]++;
  }
  zrw_code_lengths(run_counts, 19, 7, run_lengths, c->nodes, c->order);
  zrw_code_bits(run_lengths, 19, codes);
  while (last > 4 && !run_lengths[zrw_length_order[last - 1]]) {
    last--;
  }
  zrw_put(o, 0, 1);
  zrw_put(o, last - 4, 4);
  uint32_t kinds = 0;
  for (uint32_t k = 0; k < 19; k++) {
    kinds += run_lengths[k] != 0;
  }
  for (uint32_t k = 0; k < last; k++) {
    zrw_put(o, run_lengths[zrw_length_order[k]], 3);
  }
  zrw_put(o, 0, 1); /* All lengths follow. */
  for (uint32_t k = 0; k < n; k++) {
    uint32_t symbol = runs[k] & 255;
    /* The only symbol of a code takes no bits. */
    if (kinds > 1) {
      zrw_put(o, codes[symbol], run_lengths[symbol]);
    }
    if (symbol > 15) {
      zrw_put(o, runs[k] >> 8, extra[symbol - 16]);
    }
  }
  /* A lone symbol of 256 or more has the length 1 but is read without bits. */
  if (used == 1) {
    lengths[symbols[0]] = 0;
  }
}

static inline void zrw_write_symbol(ZrwOut *o, const ZrwCoder *c, int slot,
                                    uint32_t symbol) {
  zrw_put(o, c->codes[slot][symbol], c->lengths[slot][symbol]);
}

/* The bucket of a length or distance, and its extra bits. */
static inline uint32_t zrw_bucket(uint32_t v, uint32_t *bits, uint32_t *rest) {
  v--;
  *bits = *rest = 0;
  if (v < 4) {
    return v;
  }
  uint32_t high = 2;
  while (v >> (high + 1)) {
    high++;
  }
  *bits = high - 1;
  *rest = v & ((1u << *bits) - 1);
  return 2 * high + (v >> *bits & 1);
}

static void zrw_write_extent(ZrwOut *o, uint32_t bits, uint32_t rest) {
  if (bits > 12) {
    zrw_put(o, rest & 0xfff, 12);
    rest >>= 12;
    bits -= 12;
  }
  zrw_put(o, rest, bits);
}

/* A run of pixels in one word: the length less one, and from bit 12 the code
 * of the distance it is copied from (see zrw_plane_distance), or 0 for a
 * single literal pixel. */
enum { ZRW_LONGEST = 4096, ZRW_WINDOW = (1 << 20) - 121 };

static inline uint32_t zrw_run_length(uint32_t run) {
  return (run & (ZRW_LONGEST - 1)) + 1;
}

static uint32_t zrw_match(const uint32_t *a, const uint32_t *b, uint32_t n,
                          uint32_t most) {
  while (n < most && a[n] == b[n]) {
    n++;
  }
  return n;
}

/* `codes` holds the short code of every place in zrw_near. */
static uint32_t zrw_distance_code(const uint8_t *codes, uint32_t distance,
                                  uint32_t width) {
  uint32_t y = distance / width, x = distance % width;
  /* Up to seven to the right of the pixel `y` rows above. */
  if (x && width - x <= 7 && y < 7) {
    x = 8 + (width - x);
    y++;
  } else if (x <= 8 && y < 8) {
    x = 8 - x;
  } else {
    return distance + 120;
  }
  uint32_t code = codes[y << 4 | x];
  return code && zrw_plane_distance(code, width) == distance ? code : distance + 120;
}

/* The longest copy for every pixel, or 0. `effort` is how many earlier places
 * with the same two pixels are compared. */
static int zrw_find_copies(const uint32_t *p, uint32_t width, uint32_t size,
                           uint32_t effort, uint32_t *copies) {
  enum { HASH = 14, ENOUGH = 256 };

  int32_t *head = malloc(sizeof *head << HASH);
  int32_t *previous = malloc((size_t)size * sizeof *previous);
  uint8_t codes[128] = {0};
  if (!head || !previous) {
    free(head);
    free(previous);
    return 0;
  }
  for (uint32_t k = 0; k < 1u << HASH; k++) {
    head[k] = -1;
  }
  for (uint32_t k = 0; k < 120; k++) {
    codes[zrw_near[k]] = k + 1;
  }
  uint32_t best = 0, from = 0;
  for (uint32_t at = 0; at < size; at++) {
    uint32_t most = size - at < ZRW_LONGEST ? size - at : ZRW_LONGEST;
    int32_t place = -1;
    if (at + 1 < size) {
      uint32_t key = p[at] * 0x9e3779b1u ^ p[at + 1] * 0x85ebca6bu;
      key = key * 0x9e3779b1u >> (32 - HASH);
      place = previous[at] = head[key];
      head[key] = at;
    }
    /* What is left of the last copy, then the pixels before and above. */
    if (best) {
      best = zrw_match(p + at, p + at - from, best - 1, most);
    }
    if (at) {
      uint32_t n = zrw_match(p + at, p + at - 1, 0, most);
      if (n && n >= best) {
        best = n, from = 1;
      }
    }
    if (at >= width && best < most) {
      uint32_t n = zrw_match(p + at, p + at - width, 0, most);
      if (n > best) {
        best = n, from = width;
      }
    }
    for (uint32_t k = effort; k && best < most && best < ENOUGH && place >= 0; k--) {
      if (at - place > ZRW_WINDOW) {
        break;
      }
      if (p[place + best] == p[at + best]) {
        uint32_t n = zrw_match(p + at, p + place, 0, most);
        if (n > best) {
          best = n, from = at - place;
        }
      }
      place = previous[place];
    }
    copies[at] = best ? (best - 1) | zrw_distance_code(codes, from, width) << 12 : 0;
  }
  free(head);
  free(previous);
  return 1;
}

/* A first choice: take a copy unless a longer one starts one pixel later.
 * Returns the number of runs. */
static uint32_t zrw_greedy_runs(const uint32_t *copies, uint32_t size, uint32_t *runs) {
  uint32_t count = 0;
  for (uint32_t at = 0; at < size;) {
    uint32_t copy = copies[at], length = zrw_run_length(copy);
    /* Far copies cost more, so short ones must be near. */
    if (length < 2 || (length < 4 && copy >> 12 > 120) ||
        (at + 1 < size && zrw_run_length(copies[at + 1]) > length)) {
      copy = 0;
    }
    runs[count++] = copy;
    at += zrw_run_length(copy);
  }
  return count;
}

/* Counts for one set of codes, one alphabet after the other. */
enum {
  ZRW_COUNTS = 280 + 3 * 256 + 40,
  ZRW_COUNT_RED = 280,
  ZRW_COUNT_BLUE = 280 + 256,
  ZRW_COUNT_OPACITY = 280 + 512,
  ZRW_COUNT_DISTANCE = 280 + 768
};

/* Walk the runs: to count symbols by group, or to write them. Every group has
 * ZRW_COUNTS counts followed by those of the cache. */
typedef struct {
  const uint32_t *pixels;
  uint32_t width, height, columns;
  int tile_bits, cache_bits;
  const uint32_t *map;
  const uint32_t *runs;
  uint32_t count;
} ZrwPlan;

static int zrw_walk(const ZrwPlan *w, uint32_t *counts, ZrwOut *o, ZrwCoder *coders) {
  uint32_t at = 0, cached = 0;
  uint32_t step = ZRW_COUNTS + (1u << w->cache_bits), *cache = 0;
  if (w->cache_bits && !(cache = calloc(1u << w->cache_bits, sizeof *cache))) {
    return 0;
  }
  for (uint32_t k = 0; k < w->count; k++) {
    uint32_t run = w->runs[k];
    uint32_t group = w->map ? w->map[(at / w->width >> w->tile_bits) * w->columns +
                                     (at % w->width >> w->tile_bits)]
                            : 0;
    uint32_t *c = counts ? counts + group * step : 0;
    ZrwCoder *coder = coders ? coders + group : 0;
    if (run >> 12) {
      uint32_t bits, rest, far_bits, far_rest;
      uint32_t length = 256 + zrw_bucket(zrw_run_length(run), &bits, &rest);
      uint32_t distance = zrw_bucket(run >> 12, &far_bits, &far_rest);
      if (c) {
        c[length]++;
        c[ZRW_COUNT_DISTANCE + distance]++;
      } else {
        zrw_write_symbol(o, coder, ZRW_GREEN, length);
        zrw_write_extent(o, bits, rest);
        zrw_write_symbol(o, coder, ZRW_DISTANCE, distance);
        zrw_write_extent(o, far_bits, far_rest);
      }
      at += zrw_run_length(run);
      continue;
    }
    uint32_t v = w->pixels[at];
    if (cache) {
      for (; cached < at; cached++) {
        cache[zrw_cache_slot(w->pixels[cached], w->cache_bits)] = w->pixels[cached];
      }
      uint32_t slot = zrw_cache_slot(v, w->cache_bits);
      if (cache[slot] == v) {
        if (c) {
          c[ZRW_COUNTS + slot]++;
        } else {
          zrw_write_symbol(o, coder, ZRW_GREEN, 280 + slot);
        }
        at++;
        continue;
      }
    }
    if (c) {
      c[v >> 8 & 255]++;
      c[ZRW_COUNT_RED + (v >> 16 & 255)]++;
      c[ZRW_COUNT_BLUE + (v & 255)]++;
      c[ZRW_COUNT_OPACITY + (v >> 24)]++;
    } else {
      zrw_write_symbol(o, coder, ZRW_GREEN, v >> 8 & 255);
      zrw_write_symbol(o, coder, ZRW_RED, v >> 16 & 255);
      zrw_write_symbol(o, coder, ZRW_BLUE, v & 255);
      zrw_write_symbol(o, coder, ZRW_OPACITY, v >> 24);
    }
    at++;
  }
  free(cache);
  return 1;
}

/* The estimated size of a group, codes included, in bits times 256. */
static uint64_t zrw_group_cost(const uint32_t *c, int cache_bits, uint32_t *green) {
  uint32_t cache = cache_bits ? 1u << cache_bits : 0, used = 0;
  memcpy(green, c, 280 * sizeof *c);
  memcpy(green + 280, c + ZRW_COUNTS, cache * sizeof *c);
  uint64_t cost =
      zrw_entropy(green, 280 + cache) + zrw_entropy(c + ZRW_COUNT_RED, 256) +
      zrw_entropy(c + ZRW_COUNT_BLUE, 256) + zrw_entropy(c + ZRW_COUNT_OPACITY, 256) +
      zrw_entropy(c + ZRW_COUNT_DISTANCE, 40);
  for (uint32_t k = 0; k < ZRW_COUNTS + cache; k++) {
    used += c[k] != 0;
  }
  return cost + (uint64_t)used * 5 * 256 + 60 * 256;
}

static int zrw_choose_cache(ZrwPlan *w, uint32_t *green) {
  uint64_t best = 0;
  int choice = 0;
  for (int bits = 0; bits <= 10; bits += bits ? 2 : 4) {
    uint32_t *counts = calloc(ZRW_COUNTS + (1u << bits), sizeof *counts);
    w->cache_bits = bits;
    if (!counts || !zrw_walk(w, counts, 0, 0)) {
      free(counts);
      return 0;
    }
    uint64_t cost = zrw_group_cost(counts, bits, green);
    free(counts);
    if (!bits || cost < best) {
      best = cost;
      choice = bits;
    }
  }
  w->cache_bits = choice;
  return 1;
}

/* The bits, times 256, of each symbol in an alphabet. */
static void zrw_symbol_costs(uint32_t *counts, uint32_t size) {
  uint32_t total = 0;
  for (uint32_t k = 0; k < size; k++) {
    total += counts[k];
  }
  uint32_t most = zrw_log2(total ? total : 1);
  for (uint32_t k = 0; k < size; k++) {
    counts[k] = counts[k] ? most - zrw_log2(counts[k]) : most + 256;
  }
}

/* Choose the runs again by what they cost with the codes that suit the present
 * ones. `runs` has room for a run at each pixel and one more; the chosen ones
 * end up at its end. */
static int zrw_cheapest_runs(ZrwPlan *w, const uint32_t *copies, uint32_t *runs) {
  enum { RING = 2 * ZRW_LONGEST };

  uint32_t size = w->width * w->height, cache_size = 1u << w->cache_bits;
  uint32_t *costs = calloc(ZRW_COUNTS + cache_size, sizeof *costs);
  uint32_t *green = malloc((280 + cache_size) * sizeof *green);
  uint32_t *cache = calloc(cache_size, sizeof *cache);
  uint64_t *reach = malloc(RING * sizeof *reach);
  uint32_t lengths[ZRW_LONGEST + 1];
  int ok = costs && green && cache && reach && zrw_walk(w, costs, 0, 0);
  if (ok) {
    memcpy(green, costs, 280 * sizeof *green);
    memcpy(green + 280, costs + ZRW_COUNTS, cache_size * sizeof *green);
    zrw_symbol_costs(green, 280 + (w->cache_bits ? cache_size : 0));
    zrw_symbol_costs(costs + ZRW_COUNT_RED, 256);
    zrw_symbol_costs(costs + ZRW_COUNT_BLUE, 256);
    zrw_symbol_costs(costs + ZRW_COUNT_OPACITY, 256);
    zrw_symbol_costs(costs + ZRW_COUNT_DISTANCE, 40);
    for (uint32_t k = 1; k <= ZRW_LONGEST; k++) {
      uint32_t bits, rest, bucket = zrw_bucket(k, &bits, &rest);
      lengths[k] = green[256 + bucket] + bits * 256;
    }
    for (uint32_t k = 0; k < RING; k++) {
      reach[k] = ~(uint64_t)0;
    }
    reach[0] = 0;
  }
  for (uint32_t at = 0; ok && at < size; at++) {
    uint64_t here = reach[at & (RING - 1)];
    reach[at & (RING - 1)] = ~(uint64_t)0;
    uint32_t v = w->pixels[at], slot = 0;
    uint64_t next =
        here + green[v >> 8 & 255] + costs[ZRW_COUNT_RED + (v >> 16 & 255)] +
        costs[ZRW_COUNT_BLUE + (v & 255)] + costs[ZRW_COUNT_OPACITY + (v >> 24)];
    if (w->cache_bits) {
      slot = zrw_cache_slot(v, w->cache_bits);
      if (cache[slot] == v && here + green[280 + slot] < next) {
        next = here + green[280 + slot];
      }
      cache[slot] = v;
    }
    if (next <= reach[(at + 1) & (RING - 1)]) {
      reach[(at + 1) & (RING - 1)] = next;
      runs[at + 1] = 0;
    }
    uint32_t copy = copies[at], most = zrw_run_length(copy);
    if (!copy) {
      continue;
    }
    uint32_t bits, rest, bucket = zrw_bucket(copy >> 12, &bits, &rest);
    here += costs[ZRW_COUNT_DISTANCE + bucket] + bits * 256;
    /* Of long copies only the whole and the short parts matter. */
    for (uint32_t n = most; n; n = n > 64 ? 64 : n - 1) {
      if (here + lengths[n] < reach[(at + n) & (RING - 1)]) {
        reach[(at + n) & (RING - 1)] = here + lengths[n];
        runs[at + n] = (n - 1) | copy >> 12 << 12;
      }
    }
  }
  if (ok) {
    /* Follow the way back. The runs never catch up with the place read. */
    uint32_t first = size + 1;
    for (uint32_t at = size; at;) {
      uint32_t run = runs[at];
      runs[--first] = run;
      at -= zrw_run_length(run);
    }
    w->runs = runs + first;
    w->count = size + 1 - first;
  }
  free(costs);
  free(green);
  free(cache);
  free(reach);
  return ok;
}

/* Give every tile its own codes, then join groups as long as that saves bits.
 * Returns the number of groups, or 0 when out of memory. */
static uint32_t zrw_join_groups(uint32_t *counts, uint32_t step, uint32_t n,
                                int cache_bits, uint32_t *map, uint32_t tiles,
                                uint32_t *green) {
  uint64_t *cost = malloc(n * sizeof *cost);
  uint32_t *joined = malloc(step * sizeof *joined);
  uint32_t *into = malloc(n * sizeof *into);
  uint32_t kept = 0;
  if (cost && joined && into) {
    for (uint32_t k = 0; k < n; k++) {
      cost[k] = zrw_group_cost(counts + k * step, cache_bits, green);
    }
    for (uint32_t k = 0; k < n; k++) {
      const uint32_t *c = counts + k * step;
      uint32_t best = kept;
      uint64_t best_cost = 0, best_gain = 0;
      for (uint32_t j = 0; j < kept; j++) {
        for (uint32_t i = 0; i < step; i++) {
          joined[i] = counts[j * step + i] + c[i];
        }
        uint64_t together = zrw_group_cost(joined, cache_bits, green);
        uint64_t apart = cost[j] + cost[k];
        if (together < apart && apart - together > best_gain) {
          best_gain = apart - together;
          best_cost = together;
          best = j;
        }
      }
      if (best == kept) {
        memmove(counts + kept * step, c, step * sizeof *counts);
        cost[kept] = cost[k];
        kept++;
      } else {
        for (uint32_t i = 0; i < step; i++) {
          counts[best * step + i] += c[i];
        }
        cost[best] = best_cost;
      }
      into[k] = best;
    }
    for (uint32_t k = 0; k < tiles; k++) {
      map[k] = into[map[k]];
    }
  }
  free(cost);
  free(joined);
  free(into);
  return kept;
}

/* Encode pixels as an entropy-coded image. The main image can use several
 * groups of codes, listed in a smaller image. */
static int zrw_write_pixels(ZrwOut *o, const uint32_t *pixels, uint32_t width,
                            uint32_t height, uint32_t effort, int main_image) {
  ZrwPlan w = {.pixels = pixels, .width = width, .height = height};
  uint32_t *green = malloc(ZRW_MAX_SYMBOLS * sizeof *green), *map = 0;
  uint32_t *counts = 0, groups = 1, tiles = 1;
  ZrwCoder *coders = 0;
  uint32_t size = width * height;
  uint32_t *copies = malloc((size_t)size * sizeof *copies);
  uint32_t *runs = malloc(((size_t)size + 1) * sizeof *runs);
  int ok =
      green && copies && runs && zrw_find_copies(pixels, width, size, effort, copies);
  if (ok) {
    w.runs = runs;
    w.count = zrw_greedy_runs(copies, size, runs);
    ok = zrw_choose_cache(&w, green);
  }
  for (uint32_t k = 8; ok && k < effort; k *= 4) {
    ok = zrw_cheapest_runs(&w, copies, runs) && zrw_choose_cache(&w, green);
  }
  free(copies);
  uint32_t cache = w.cache_bits ? 1u << w.cache_bits : 0;
  uint32_t step = ZRW_COUNTS + (1u << w.cache_bits);
  if (ok && main_image && (uint64_t)width * height >= 64 * 64) {
    /* Few enough tiles that comparing their groups stays quick. */
    for (w.tile_bits = 4;; w.tile_bits++) {
      w.columns = zrw_tiles(width, w.tile_bits);
      tiles = w.columns * zrw_tiles(height, w.tile_bits);
      if (tiles <= 256 || w.tile_bits == 9) {
        break;
      }
    }
    ok = (map = malloc(tiles * sizeof *map)) != 0;
    for (uint32_t k = 0; ok && k < tiles; k++) {
      map[k] = k;
    }
    w.map = map;
    groups = tiles;
  }
  ok = ok && (counts = calloc((size_t)groups * step, sizeof *counts)) &&
       zrw_walk(&w, counts, 0, 0);
  if (ok && map) {
    groups = zrw_join_groups(counts, step, tiles, w.cache_bits, map, tiles, green);
    ok = groups > 0;
  }
  ok = ok && (coders = malloc(groups * sizeof *coders));
  if (ok) {
    zrw_put(o, cache != 0, 1);
    if (cache) {
      zrw_put(o, w.cache_bits, 4);
    }
    if (main_image) {
      zrw_put(o, groups > 1, 1);
    }
    if (groups > 1) {
      zrw_put(o, w.tile_bits - 2, 3);
      for (uint32_t k = 0; k < tiles; k++) {
        map[k] <<= 8;
      }
      ok = zrw_write_pixels(o, map, w.columns, tiles / w.columns, effort, 0);
      for (uint32_t k = 0; k < tiles; k++) {
        map[k] >>= 8;
      }
    }
    for (uint32_t k = 0; ok && k < groups; k++) {
      const uint32_t *c = counts + k * step;
      memcpy(green, c, 280 * sizeof *c);
      memcpy(green + 280, c + ZRW_COUNTS, cache * sizeof *c);
      zrw_write_code(o, coders + k, green, 280 + cache, ZRW_GREEN);
      zrw_write_code(o, coders + k, c + ZRW_COUNT_RED, 256, ZRW_RED);
      zrw_write_code(o, coders + k, c + ZRW_COUNT_BLUE, 256, ZRW_BLUE);
      zrw_write_code(o, coders + k, c + ZRW_COUNT_OPACITY, 256, ZRW_OPACITY);
      zrw_write_code(o, coders + k, c + ZRW_COUNT_DISTANCE, 40, ZRW_DISTANCE);
    }
    ok = ok && zrw_walk(&w, 0, o, coders);
  }
  free(green);
  free(map);
  free(counts);
  free(coders);
  free(runs);
  return ok;
}

static int zrw_compare_colors(const void *a, const void *b) {
  uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
  return (x > y) - (x < y);
}

/* Collect up to 256 colors in order. Returns 0 if there are more. */
static uint32_t zrw_collect_colors(const uint32_t *p, uint32_t size, uint32_t *colors) {
  uint32_t slots[1024], n = 0;
  uint8_t taken[1024] = {0};
  for (uint32_t k = 0; k < size; k++) {
    if (k && p[k] == p[k - 1]) {
      continue;
    }
    uint32_t slot = p[k] * 0x1e35a7bdu >> 22;
    while (taken[slot] && slots[slot] != p[k]) {
      slot = (slot + 1) & 1023;
    }
    if (taken[slot]) {
      continue;
    }
    if (n == 256) {
      return 0;
    }
    taken[slot] = 1;
    slots[slot] = colors[n++] = p[k];
  }
  qsort(colors, n, sizeof *colors, zrw_compare_colors);
  return n;
}

static inline uint32_t zrw_subtract(uint32_t a, uint32_t b) {
  return ((0x00ff00ff + (a & 0xff00ff00) - (b & 0xff00ff00)) & 0xff00ff00) |
         ((0xff00ff00 + (a & 0x00ff00ff) - (b & 0x00ff00ff)) & 0x00ff00ff);
}

static int zrw_write_with_palette(ZrwOut *o, const uint32_t *p, uint32_t width,
                                  uint32_t height, const uint32_t *colors, uint32_t n,
                                  uint32_t effort) {
  int bits = n > 16 ? 0 : n > 4 ? 1 : n > 2 ? 2 : 3;
  uint32_t packed = zrw_tiles(width, bits), mask = (1u << bits) - 1;
  uint32_t deltas[256];
  uint32_t *out = calloc((size_t)packed * height, sizeof *out);
  if (!out) {
    return 0;
  }
  for (uint32_t k = 0; k < n; k++) {
    deltas[k] = zrw_subtract(colors[k], k ? colors[k - 1] : 0);
  }
  uint32_t last = 0, index = 0;
  for (uint32_t y = 0; y < height; y++) {
    for (uint32_t x = 0; x < width; x++) {
      uint32_t v = p[(size_t)y * width + x], low = 0, high = n;
      if (v != last || !(x | y)) {
        while (high - low > 1) {
          uint32_t middle = (low + high) / 2;
          *(colors[middle] <= v ? &low : &high) = middle;
        }
        index = low;
        last = v;
      }
      out[(size_t)y * packed + (x >> bits)] |= index << (8 + (x & mask) * (8 >> bits));
    }
  }
  for (size_t k = 0; k < (size_t)packed * height; k++) {
    out[k] |= 0xff000000;
  }
  zrw_put(o, 1, 1);
  zrw_put(o, ZRW_PALETTE, 2);
  zrw_put(o, n - 1, 8);
  int ok = zrw_write_pixels(o, deltas, n, 1, effort, 0);
  zrw_put(o, 0, 1); /* No more transforms. */
  ok = ok && zrw_write_pixels(o, out, packed, height, effort, 1);
  free(out);
  return ok;
}

/* How much a residual costs, roughly: the sizes of its four channels. */
static inline uint32_t zrw_residual_cost(const uint8_t *cost, uint32_t v) {
  return cost[v & 255] + cost[v >> 8 & 255] + cost[v >> 16 & 255] + cost[v >> 24];
}

static int zrw_write_predicted(ZrwOut *o, const uint32_t *p, uint32_t width,
                               uint32_t height, int modes, uint32_t effort) {
  static const uint8_t order[14] = {11, 12, 1, 2, 7, 13, 5, 10, 6, 3, 4, 8, 9, 0};
  int bits = 4;
  while (bits < 6 && zrw_tiles(width, bits) * zrw_tiles(height, bits) > 8192) {
    bits++;
  }
  uint32_t columns = zrw_tiles(width, bits), rows = zrw_tiles(height, bits);
  uint32_t size = width * height;
  uint32_t *green = malloc((size_t)size * sizeof *green);
  uint32_t *out = malloc((size_t)size * sizeof *out);
  uint32_t *chosen = malloc((size_t)columns * rows * sizeof *chosen);
  uint8_t cost[256];
  int ok = green && out && chosen;
  for (int k = 0; k < 256; k++) {
    cost[k] = zrw_log2((k < 128 ? k : 256 - k) * 2 + 1) >> 5;
  }
  for (uint32_t k = 0; ok && k < size; k++) {
    green[k] = zrw_subtract(p[k], (p[k] >> 8 & 255) * 0x10001);
  }
  for (uint32_t t = 0; ok && t < columns * rows; t++) {
    uint32_t left = t % columns << bits, top = t / columns << bits;
    uint32_t right = left + (1u << bits), bottom = top + (1u << bits);
    if (right > width) {
      right = width;
    }
    if (bottom > height) {
      bottom = height;
    }
    uint32_t best = ~0u, mode = 0;
    for (int k = 0; k < modes; k++) {
      uint32_t sum = 0;
      for (uint32_t y = top ? top : 1; y < bottom && sum < best; y++) {
        for (uint32_t x = left ? left : 1; x < right; x++) {
          const uint32_t *q = green + (size_t)y * width + x;
          sum += zrw_residual_cost(
              cost, zrw_subtract(*q, zrw_predict(order[k], q[-1], q - width)));
        }
      }
      if (sum < best) {
        best = sum;
        mode = order[k];
      }
    }
    chosen[t] = 0xff000000 | mode << 8;
  }
  for (uint32_t y = 0, k = 0; ok && y < height; y++) {
    for (uint32_t x = 0; x < width; x++, k++) {
      const uint32_t *q = green + k;
      uint32_t mode = chosen[(y >> bits) * columns + (x >> bits)] >> 8 & 15;
      uint32_t guess = !k   ? 0xff000000
                       : !y ? q[-1]
                       : !x ? q[-(ptrdiff_t)width]
                            : zrw_predict(mode, q[-1], q - width);
      out[k] = zrw_subtract(*q, guess);
    }
  }
  if (ok) {
    zrw_put(o, 1, 1);
    zrw_put(o, ZRW_SUBTRACT_GREEN, 2);
    zrw_put(o, 1, 1);
    zrw_put(o, ZRW_PREDICT, 2);
    zrw_put(o, bits - 2, 3);
    ok = zrw_write_pixels(o, chosen, columns, rows, effort, 0);
    zrw_put(o, 0, 1);
    ok = ok && zrw_write_pixels(o, out, width, height, effort, 1);
  }
  free(green);
  free(out);
  free(chosen);
  return ok;
}

/* No transform, or only the subtraction of green from red and blue. */
static int zrw_write_plain(ZrwOut *o, const uint32_t *p, uint32_t width,
                           uint32_t height, int subtract, uint32_t effort) {
  uint32_t size = width * height, *green = 0;
  if (subtract) {
    if (!(green = malloc((size_t)size * sizeof *green))) {
      return 0;
    }
    for (uint32_t k = 0; k < size; k++) {
      green[k] = zrw_subtract(p[k], (p[k] >> 8 & 255) * 0x10001);
    }
    zrw_put(o, 1, 1);
    zrw_put(o, ZRW_SUBTRACT_GREEN, 2);
  }
  zrw_put(o, 0, 1);
  int ok = zrw_write_pixels(o, green ? green : p, width, height, effort, 1);
  free(green);
  return ok;
}

static void zrw_start_stream(ZrwOut *o, uint32_t width, uint32_t height, int alpha) {
  zrw_put(o, 0x2f, 8);
  zrw_put(o, width - 1, 14);
  zrw_put(o, height - 1, 14);
  zrw_put(o, alpha, 4); /* and the version, 0 */
}

/* Encode ARGB pixels as a VP8L stream. `method` goes from 0, the fastest, to
 * 6. The caller frees `out->bytes`. Returns 0 when out of memory. */
static int zrw_encode(const uint32_t *p, uint32_t width, uint32_t height, int method,
                      ZrwOut *out) {
  static const uint8_t efforts[7] = {4, 8, 16, 24, 32, 64, 128};
  static const uint8_t modes[7] = {2, 4, 6, 9, 14, 14, 14};
  uint32_t colors[256], size = width * height, alpha = 0;
  for (uint32_t k = 0; k < size && !alpha; k++) {
    alpha = p[k] >> 24 != 255;
  }
  uint32_t n = zrw_collect_colors(p, size, colors), repeats = 0;
  for (uint32_t k = 1; k < size; k++) {
    repeats += p[k] == p[k - 1];
  }
  *out = (ZrwOut){0};
  int ok = 1;
  /* Up to 16 colors a palette is best. Otherwise the smallest file wins;
   * drawings, where pixels repeat, can do without the predictors. */
  for (int way = 0; ok && way < 4; way++) {
    if (way == 0 ? !n : (n && n <= 16) || (way > 1 && repeats < size / 4)) {
      continue;
    }
    ZrwOut o = {0};
    zrw_start_stream(&o, width, height, alpha);
    ok = way == 0
             ? zrw_write_with_palette(&o, p, width, height, colors, n, efforts[method])
         : way == 1
             ? zrw_write_predicted(&o, p, width, height, modes[method], efforts[method])
             : zrw_write_plain(&o, p, width, height, way == 3, efforts[method]);
    zrw_put(&o, 0, 7);
    ok &= !o.failed;
    int better = !out->bytes || o.size < out->size;
    free(better ? out->bytes : o.bytes);
    if (better) {
      *out = o;
    }
  }
  if (ok) {
    return 1;
  }
  free(out->bytes);
  *out = (ZrwOut){0};
  return 0;
}
#endif
