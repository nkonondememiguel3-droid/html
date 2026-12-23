/*
 * media.h - plays audio and video files.
 *
 *   media_system *sys;
 *   media_system_create(&options, &sys);
 *   media *m;
 *   media_open(sys, "film.mp4", &m);      // returns at once
 *   ... when notified: media_get(m, &state)
 *   media_play(m);
 *   ... for each frame: if (media_picture_now(m, &pic)) draw pic
 *
 * Each file has a thread that opens and decodes it, a little ahead of what
 * is heard and seen. The sound card sets the pace: every file that plays
 * advances with the sound sent out, whether it has any of its own or not,
 * and pictures follow. A file whose sound is not decoded in time waits;
 * pictures that come too late are left out.
 *
 * WAV, FLAC and MP3 always work. The other formats (MP4, WebM, MKV, OGG,
 * AAC, Opus...) and all video need FFmpeg's shared libraries, version 6.1,
 * 7 or 8, which are looked for when a file is opened: the system's on Linux,
 * on Windows those next to the program or on the PATH. Without them such a
 * file fails with MEDIA_ERR_NO_FFMPEG.
 *
 * Call everything from one thread. `notify` is called from others: it says
 * that some state or picture is new, and should only wake that thread.
 */
#ifndef UI_MEDIA_H
#define UI_MEDIA_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum media_status {
  MEDIA_OK = 0,
  MEDIA_ERR_INVALID_ARG,
  MEDIA_ERR_NOMEM,
  MEDIA_ERR_IO,       /* the file cannot be read */
  MEDIA_ERR_FORMAT,   /* not a media file, or damaged */
  MEDIA_ERR_CODEC,    /* FFmpeg has no decoder for what is in it */
  MEDIA_ERR_NO_FFMPEG /* this format needs FFmpeg, which is not there */
} media_status;

enum { MEDIA_RATE = 48000 }; /* samples a second of everything mixed */

typedef struct media_options {
  /* No sound card: nothing advances until media_system_mix is called. For
   * tests, and pictures of a page. */
  int no_device;
  int no_ffmpeg; /* as if it were not installed */
  void (*notify)(void *userdata);
  void *userdata;
} media_options;

typedef struct media_system media_system;
typedef struct media media;

media_status media_system_create(const media_options *options,
                                 media_system **out);
/* After every file of it is closed. */
void media_system_destroy(media_system *system); /* accepts NULL */

/* no_device only: plays the next `frames` of all files that are playing
 * into `out` (left and right in turn; NULL: to nowhere), first waiting
 * until they are decoded. */
void media_system_mix(media_system *system, float *out, uint32_t frames);

/* `path`: UTF-8. The file is opened in the background; what is wrong with
 * it is in media_state.status. */
media_status media_open(media_system *system, const char *path, media **out);
void media_close(media *m); /* accepts NULL */

typedef struct media_state {
  int ready;           /* opened, successfully or not */
  media_status status; /* if not successfully */
  int has_audio, has_video;
  uint32_t width, height; /* of the video as it should be shown */
  double duration;        /* seconds; 0 if unknown */
  double position;
  int playing, seeking, ended;
  double speed;
  float volume;
  int muted;
  const char *title, *artist; /* from the file; "" if not given */
} media_state;

void media_get(const media *m, media_state *out);
/* Blocks until the file is open (or not) and its first picture is there,
 * or for `ms` at most. Returns media_state.ready. */
int media_wait(media *m, uint32_t ms);

/* From the start again if it had ended. */
void media_play(media *m);
void media_pause(media *m);
void media_seek(media *m, double seconds);
void media_set_volume(media *m, float volume, int muted); /* 0..1 */
void media_set_loop(media *m, int loop);
/* 1: as recorded; from MEDIA_SLOWEST to MEDIA_FASTEST. Voices and music keep
 * their pitch. */
void media_set_speed(media *m, double speed);
#define MEDIA_SLOWEST 0.25
#define MEDIA_FASTEST 4.0

typedef struct media_picture {
  const uint8_t *rgba; /* tightly packed rows, opaque */
  uint32_t width, height; /* may be less than the video's: see below */
  int turn;        /* to be shown turned by this many degrees clockwise:
                      0, 90, 180 or 270 */
  uint64_t serial; /* another one for each picture */
} media_picture;

/* The picture for the current position. 0 if there is none (yet). It is
 * good until the next call for the same file. */
int media_picture_now(media *m, media_picture *out);
/* How large pictures are drawn, in pixels: much larger ones are made
 * smaller while they are decoded. */
void media_set_drawn_size(media *m, uint32_t width, uint32_t height);

/* The major version of the FFmpeg in use; 0 if none was found. */
int media_ffmpeg_version(void);

const char *media_status_str(media_status status);

#ifdef __cplusplus
}
#endif

#endif /* UI_MEDIA_H */
