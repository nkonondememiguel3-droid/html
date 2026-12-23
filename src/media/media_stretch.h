/*
 * media_stretch.h - plays sound faster or slower at the same pitch
 * (internal).
 *
 * WSOLA: the output is laid together from pieces of the input, each faded
 * into the next. For a faster result the pieces lie further apart in the
 * input, for a slower one closer; where exactly each is cut is chosen so
 * that its waves continue those before it.
 */
#ifndef MEDIA_STRETCH_H
#define MEDIA_STRETCH_H

#include <stdint.h>

enum {
  MEDIA_STRETCH_HOP = 480,    /* a piece: 10 ms of output */
  MEDIA_STRETCH_SEARCH = 240, /* how far a cut may be from its place */
  MEDIA_STRETCH_INPUT = 8192,
  /* the most output that input put earlier can still give, at 1/4 speed */
  MEDIA_STRETCH_MORE = 4 * (2 * MEDIA_STRETCH_HOP + 2 * MEDIA_STRETCH_SEARCH) +
                       MEDIA_STRETCH_HOP
};

/* All sound is stereo, counted in frames. */
typedef struct media_stretch {
  double speed;
  float in[MEDIA_STRETCH_INPUT * 2];
  uint32_t n;     /* frames in it */
  double at;      /* where the next piece should be cut */
  uint32_t after; /* what follows the last piece there */
  int started, ended;
  float out[MEDIA_STRETCH_HOP * 2];
  uint32_t out_at, out_n;
} media_stretch;

void media_stretch_start(media_stretch *s, double speed);
/* Up to 2048 frames (NULL: silence); take everything out after each. */
void media_stretch_put(media_stretch *s, const float *in, uint32_t n);
/* Up to `max` frames; 0: put more first. */
uint32_t media_stretch_take(media_stretch *s, float *out, uint32_t max);
/* Nothing more will be put: what is left can be taken. */
void media_stretch_end(media_stretch *s);

#endif /* MEDIA_STRETCH_H */
