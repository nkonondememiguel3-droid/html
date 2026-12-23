/*
 * media_stretch.c - see media_stretch.h.
 */
#include "media_stretch.h"

#include <math.h>
#include <string.h>

enum { HOP = MEDIA_STRETCH_HOP, SEARCH = MEDIA_STRETCH_SEARCH };

void media_stretch_start(media_stretch *s, double speed) {
  memset(s, 0, sizeof *s);
  s->speed = speed;
}

void media_stretch_put(media_stretch *s, const float *in, uint32_t n) {
  if (n > MEDIA_STRETCH_INPUT - s->n)
    n = MEDIA_STRETCH_INPUT - s->n;
  float *to = &s->in[s->n * 2];
  if (in != NULL)
    memcpy(to, in, n * 2 * sizeof *to);
  else
    memset(to, 0, n * 2 * sizeof *to);
  s->n += n;
}

void media_stretch_end(media_stretch *s) { s->ended = 1; }

/* How well the piece at a would go on from the one before it, which ends at
 * b: both channels added, every `step`th frame. */
static float likeness(const media_stretch *s, uint32_t a, uint32_t b,
                      uint32_t step) {
  float product = 0, energy = 1e-6f;
  for (uint32_t i = 0; i < HOP; i += step) {
    const float *x = &s->in[(a + i) * 2], *y = &s->in[(b + i) * 2];
    float p = x[0] + x[1], q = y[0] + y[1];
    product += p * q;
    energy += p * p;
  }
  return product / sqrtf(energy);
}

static uint32_t best_cut(const media_stretch *s, uint32_t place) {
  uint32_t lo = place > SEARCH ? place - SEARCH : 0, hi = place + SEARCH;
  uint32_t best = place;
  float top = likeness(s, place, s->after, 4);
  for (uint32_t a = lo; a <= hi; a += 6) { /* roughly, then exactly */
    float l = likeness(s, a, s->after, 4);
    if (l > top) {
      top = l;
      best = a;
    }
  }
  lo = best > 5 ? best - 5 : 0;
  hi = best + 5 < place + SEARCH ? best + 5 : place + SEARCH;
  top = -INFINITY;
  for (uint32_t a = lo; a <= hi; ++a) {
    float l = likeness(s, a, s->after, 1);
    if (l > top) {
      top = l;
      best = a;
    }
  }
  return best;
}

/* Makes the next piece; 0 if there is not enough input. */
static int next_piece(media_stretch *s) {
  if (s->ended && s->at >= s->n)
    return 0;
  uint32_t place = (uint32_t)(s->at + 0.5);
  uint32_t need = place + SEARCH + 2 * HOP;
  if (s->after + HOP > need)
    need = s->after + HOP;
  if (need > s->n) {
    if (!s->ended || need > MEDIA_STRETCH_INPUT)
      return 0;
    memset(&s->in[s->n * 2], 0, (need - s->n) * 2 * sizeof s->in[0]);
  }
  uint32_t cut = s->started ? best_cut(s, place) : place;
  const float *now = &s->in[cut * 2], *was = &s->in[s->after * 2];
  for (uint32_t i = 0; i < HOP; ++i) {
    float w = s->started
                  ? 0.5f - 0.5f * cosf(3.14159265f * ((float)i + 0.5f) / HOP)
                  : 1;
    s->out[i * 2] = now[i * 2] * w + was[i * 2] * (1 - w);
    s->out[i * 2 + 1] = now[i * 2 + 1] * w + was[i * 2 + 1] * (1 - w);
  }
  s->out_at = 0;
  s->out_n = HOP;
  s->started = 1;
  s->after = cut + HOP;
  s->at += HOP * s->speed;
  /* what neither the next cut nor the fade into it needs any more */
  double keep = s->at - SEARCH;
  uint32_t drop = keep > 0 ? (uint32_t)keep : 0;
  if (drop > s->after)
    drop = s->after;
  if (drop > s->n)
    drop = s->n;
  memmove(s->in, &s->in[drop * 2], (s->n - drop) * 2 * sizeof s->in[0]);
  s->n -= drop;
  s->after -= drop;
  s->at -= drop;
  return 1;
}

uint32_t media_stretch_take(media_stretch *s, float *out, uint32_t max) {
  if (s->out_n == 0 && !next_piece(s))
    return 0;
  uint32_t n = s->out_n < max ? s->out_n : max;
  memcpy(out, &s->out[s->out_at * 2], n * 2 * sizeof *out);
  s->out_at += n;
  s->out_n -= n;
  return n;
}
