#ifndef ZIRAN_THEORA_STREAM_H
#define ZIRAN_THEORA_STREAM_H
#include <theora/theoradec.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <stdint.h>

/* Index compressed packets once. Only the active decoded frame and its reference
 * frames stay resident, regardless of the playback duration. */
typedef struct {
  th_info info;
  th_dec_ctx *decoder;
  th_setup_info *setup;
  ogg_packet *packets;
  size_t count, capacity, next;
  double fps;
  int audio;
} ZrTheora;

static inline void zr_theora_close(ZrTheora *s) {
  if (s->decoder) {
    th_decode_free(s->decoder);
  }
  th_setup_free(s->setup);
  th_info_clear(&s->info);
  for (size_t i = 0; i < s->count; i++) {
    free(s->packets[i].packet);
  }
  free(s->packets);
  memset(s, 0, sizeof *s);
}

static inline int zr_theora_add(ZrTheora *s, ogg_packet p) {
  if (s->count == s->capacity) {
    size_t cap = s->capacity ? s->capacity * 2 : 64;
    if (cap > SIZE_MAX / sizeof p) {
      return 0;
    }
    ogg_packet *items = realloc(s->packets, cap * sizeof p);
    if (!items) {
      return 0;
    }
    s->packets = items;
    s->capacity = cap;
  }
  unsigned char *copy = malloc(p.bytes ? p.bytes : 1);
  if (!copy) {
    return 0;
  }
  if (p.bytes) {
    memcpy(copy, p.packet, p.bytes);
  }
  p.packet = copy;
  s->packets[s->count++] = p;
  return 1;
}

static inline int zr_theora_open(ZrTheora *s, const unsigned char *data,
                                 size_t length) {
  if (length > LONG_MAX) {
    return 0;
  }
  ogg_sync_state sync;
  ogg_stream_state stream;
  ogg_page page;
  ogg_packet packet;
  th_comment comment;
  th_comment_init(&comment);
  th_info_init(&s->info);
  ogg_sync_init(&sync);
  int active = 0, headers = 0, valid = 0;
  char *buffer = ogg_sync_buffer(&sync, (long)length);
  if (!buffer) {
    goto done;
  }
  memcpy(buffer, data, length);
  ogg_sync_wrote(&sync, (long)length);
  while (ogg_sync_pageout(&sync, &page) == 1) {
    if (ogg_page_bos(&page) && page.body_len >= 7) {
      if (!memcmp(page.body, "\1vorbis", 7)) {
        s->audio = 1;
      }
      if (!active && !memcmp(page.body, "\x80theora", 7)) {
        if (ogg_stream_init(&stream, ogg_page_serialno(&page))) {
          goto done;
        }
        active = 1;
      }
    }
    if (!active || ogg_page_serialno(&page) != stream.serialno) {
      continue;
    }
    if (ogg_stream_pagein(&stream, &page)) {
      goto done;
    }
    int status;
    while ((status = ogg_stream_packetout(&stream, &packet)) == 1) {
      if (headers < 3) {
        if (th_decode_headerin(&s->info, &comment, &s->setup, &packet) <= 0) {
          goto done;
        }
        headers++;
      } else if (!zr_theora_add(s, packet)) {
        goto done;
      }
    }
    if (status < 0) {
      goto done;
    }
  }
  if (headers == 3 && s->count && s->info.fps_denominator && s->info.fps_numerator &&
      s->info.frame_width <= 8192 && s->info.frame_height <= 8192 &&
      s->info.pic_width && s->info.pic_height) {
    s->fps = (double)s->info.fps_numerator / s->info.fps_denominator;
    valid = 1;
  }
done:
  if (active) {
    ogg_stream_clear(&stream);
  }
  ogg_sync_clear(&sync);
  th_comment_clear(&comment);
  if (!valid) {
    zr_theora_close(s);
  }
  return valid;
}

static inline unsigned char zr_sample(int x) {
  return x < 0 ? 0 : x > 65535 ? 255 : (unsigned char)(x >> 8);
}

static inline int zr_theora_frame(ZrTheora *s, size_t target, unsigned char *out) {
  if (target >= s->count) {
    return 0;
  }
  if (!s->decoder || target + 1 < s->next || target > s->next + 8) {
    size_t key = target;
    while (key && th_packet_iskeyframe(s->packets + key) != 1) {
      key--;
    }
    if (!s->decoder || target + 1 < s->next || key > s->next) {
      if (s->decoder) {
        th_decode_free(s->decoder);
      }
      s->decoder = th_decode_alloc(&s->info, s->setup);
      if (!s->decoder) {
        return 0;
      }
      s->next = key;
    }
  }
  while (s->next <= target) {
    if (th_decode_packetin(s->decoder, s->packets + s->next, NULL) < 0) {
      return 0;
    }
    s->next++;
  }
  th_ycbcr_buffer planes;
  if (th_decode_ycbcr_out(s->decoder, planes)) {
    return 0;
  }
  unsigned sx = !(s->info.pixel_fmt & 1), sy = !(s->info.pixel_fmt & 2);
  for (unsigned row = 0; row < s->info.pic_height; row++) {
    unsigned y = s->info.pic_y + row;
    const unsigned char *luma = planes[0].data + y * planes[0].stride,
                        *cb = planes[1].data + (y >> sy) * planes[1].stride,
                        *cr = planes[2].data + (y >> sy) * planes[2].stride;
    for (unsigned col = 0; col < s->info.pic_width; col++) {
      unsigned x = col + s->info.pic_x;
      int l = 298 * (luma[x] - 16) + 128, u = cb[x >> sx] - 128, v = cr[x >> sx] - 128;
      *out++ = zr_sample(l + 409 * v);
      *out++ = zr_sample(l - 100 * u - 208 * v);
      *out++ = zr_sample(l + 516 * u);
      *out++ = 255;
    }
  }
  return 1;
}
#endif
