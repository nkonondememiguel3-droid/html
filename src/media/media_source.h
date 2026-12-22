/*
 * media_source.h - what decodes a file (internal). All calls for a file come
 * from its own thread.
 */
#ifndef MEDIA_SOURCE_H
#define MEDIA_SOURCE_H

#include "media.h"

typedef struct media_info {
  int has_audio, has_video;
  uint32_t width, height; /* of the pictures, before `turn` */
  float stretch;          /* pixels are this much wider than high */
  int turn;               /* degrees clockwise: 0, 90, 180, 270 */
  double duration;
  char title[128], artist[128];
} media_info;

typedef struct media_source_ops {
  media_status (*open)(const char *path, void **source, media_info *info);
  void (*close)(void *source);
  /* Up to `max` frames of sound (stereo floats at MEDIA_RATE). Returns how
   * many, 0 at the end; *time: when the first one is due, in seconds. */
  int (*audio)(void *source, float *out, int max, double *time);
  /* Decodes the next picture: 1, or 0 at the end. */
  int (*video)(void *source, double *time, double *duration);
  /* That picture, w x h, into w * h * 4 bytes. */
  int (*convert)(void *source, uint8_t *rgba, uint32_t w, uint32_t h);
  /* Goes on from the last point before `time` that decoding can start at. */
  int (*seek)(void *source, double time);
} media_source_ops;

/* miniaudio's decoders; NULL if the file is not WAV, FLAC or MP3. */
const media_source_ops *media_builtin_for(const char *path);

/* FFmpeg, loaded on the first call; NULL if there is none. */
const media_source_ops *media_ffmpeg(void);

/* media_load.c -> media_ffmpeg.c: finds a function of the libraries, by
 * name; NULL if it is in none of them. */
typedef void (*media_fn)(void);
typedef media_fn (*media_symbol_fn)(void *libs, const char *name);
/* The ops if every function was found. */
const media_source_ops *media_ffmpeg8(media_symbol_fn find, void *libs);
const media_source_ops *media_ffmpeg7(media_symbol_fn find, void *libs);
const media_source_ops *media_ffmpeg6(media_symbol_fn find, void *libs);

#endif /* MEDIA_SOURCE_H */
