/*
 * media_test.c - playing files without a sound card: what comes out of the
 * mixer, and which picture is there when.
 */
#include "media.h"
#include "ui_mem.h"
#include "ui_os.h"
#include "ut.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef UI_TEST_MEDIA_DIR
#error "UI_TEST_MEDIA_DIR must be set"
#endif

/* Fails the allocation that g_until counts down to; 0: none. */
static volatile long g_until, g_failed;

static int fails_now(void) {
  if (os_atomic_load(&g_until) == 0 || os_atomic_add(&g_until, -1) != 0)
    return 0;
  os_atomic_swap(&g_failed, 1);
  return 1;
}
static void *t_alloc(void *ud, size_t n) {
  (void)ud;
  return fails_now() ? NULL : malloc(n);
}
static void *t_realloc(void *ud, void *p, size_t n) {
  (void)ud;
  return fails_now() ? NULL : realloc(p, n);
}
static void t_free(void *ud, void *p) {
  (void)ud;
  free(p);
}

static media_system *sys;
static media *file;
static char dir[512];
static volatile long notified;

static void on_notify(void *ud) {
  (void)ud;
  os_atomic_add(&notified, 1);
}

static void teardown(void) {
  media_close(file);
  file = NULL;
  media_system_destroy(sys);
  sys = NULL;
  if (dir[0] != '\0')
    os_remove_tree(dir);
  dir[0] = '\0';
}

static void start(int no_ffmpeg) {
  media_options o = {0};
  o.no_device = 1;
  o.no_ffmpeg = no_ffmpeg;
  o.notify = on_notify;
  notified = 0;
  UT_ASSERT_EQ_INT(MEDIA_OK, media_system_create(&o, &sys));
}

static media_state open_path(const char *path) {
  media_state s;
  UT_ASSERT_EQ_INT(MEDIA_OK, media_open(sys, path, &file));
  UT_ASSERT(media_wait(file, 10000));
  media_get(file, &s);
  return s;
}

static media_state open_clip(const char *name) {
  char path[600];
  if (media_ffmpeg_version() == 0)
    UT_SKIP("FFmpeg's libraries are not installed");
  snprintf(path, sizeof path, UI_TEST_MEDIA_DIR "/%s", name);
  start(0);
  return open_path(path);
}

static void put32(unsigned char *p, unsigned v) {
  p[0] = (unsigned char)v, p[1] = (unsigned char)(v >> 8);
  p[2] = (unsigned char)(v >> 16), p[3] = (unsigned char)(v >> 24);
}

/* A mono 16-bit WAV of `n` frames at `rate`, each one `level`. */
static const char *wav(unsigned rate, unsigned n, short level) {
  static char path[600];
  if (dir[0] == '\0')
    UT_ASSERT(os_make_temp_dir("media_test", dir, sizeof dir));
  snprintf(path, sizeof path, "%s/tone \xC3\xA9.wav", dir);
  unsigned char h[44] = "RIFF....WAVEfmt ";
  put32(h + 4, 36 + n * 2);
  put32(h + 16, 16);
  put32(h + 20, 1 | 1 << 16); /* PCM, one channel */
  put32(h + 24, rate);
  put32(h + 28, rate * 2);
  put32(h + 32, 2 | 16 << 16);
  memcpy(h + 36, "data", 4);
  put32(h + 40, n * 2);
  FILE *f = fopen(path, "wb");
  UT_ASSERT_NOT_NULL(f);
  fwrite(h, 1, sizeof h, f);
  for (unsigned i = 0; i < n; ++i)
    fwrite(&level, 2, 1, f);
  fclose(f);
  return path;
}

/* Plays on; the loudest sample. */
static float play(double seconds) {
  static float out[MEDIA_RATE * 2 * 2];
  uint32_t n = (uint32_t)(seconds * MEDIA_RATE + 0.5);
  UT_ASSERT(n <= MEDIA_RATE * 2);
  media_system_mix(sys, out, n);
  float top = 0;
  for (uint32_t i = 0; i < n * 2; ++i)
    top = fabsf(out[i]) > top ? fabsf(out[i]) : top;
  return top;
}

static media_state state(void) {
  media_state s;
  media_get(file, &s);
  return s;
}

#define NEAR(a, b, by)                                                         \
  do {                                                                         \
    double b_ = (b);                                                           \
    UT_ASSERT_MSG(fabs((a) - b_) <= (by), "%s: %g", #b, b_);                   \
  } while (0)

UT_TEST(rejects_bad_arguments) {
  UT_ASSERT_EQ_INT(MEDIA_ERR_INVALID_ARG, media_system_create(NULL, NULL));
  UT_ASSERT_EQ_INT(MEDIA_ERR_INVALID_ARG, media_open(NULL, "x", &file));
  UT_ASSERT_NULL(file);
  media_close(NULL);
  media_play(NULL);
  media_system_destroy(NULL);
  UT_ASSERT_EQ_INT(0, media_picture_now(NULL, NULL));
}

UT_TEST(wav_plays_without_ffmpeg) {
  start(1);
  media_state s = open_path(wav(24000, 12000, 16384)); /* half a second */
  UT_ASSERT_EQ_INT(MEDIA_OK, s.status);
  UT_ASSERT(s.has_audio && !s.has_video && !s.playing);
  NEAR(0.5, s.duration, 0.001);
  NEAR(0, play(0.1), 0); /* not playing yet */
  NEAR(0, state().position, 0);
  media_play(file);
  NEAR(0.5, play(0.2), 0.06); /* resampling rings where it starts */
  NEAR(0.2, state().position, 0.0001);
  media_set_volume(file, 0.5f, 0);
  NEAR(0.25, play(0.1), 0.01);
  media_set_volume(file, 0.5f, 1);
  NEAR(0, play(0.1), 0);
  media_pause(file);
  play(0.1);
  NEAR(0.4, state().position, 0.0001);
  media_play(file);
  play(0.2);
  s = state();
  UT_ASSERT(s.ended && !s.playing);
  NEAR(0.5, s.position, 0.0001);
  UT_ASSERT(os_atomic_load(&notified) > 0);
  media_play(file); /* from the start */
  play(0.1);
  s = state();
  UT_ASSERT(!s.ended && s.playing);
  NEAR(0.1, s.position, 0.0001);
}

UT_TEST(seeking_and_looping) {
  start(1);
  open_path(wav(48000, 48000, 8192));
  media_seek(file, 0.9);
  NEAR(0.9, state().position, 0.0001); /* at once */
  media_play(file);
  play(0.05);
  NEAR(0.95, state().position, 0.001);
  media_set_loop(file, 1);
  play(0.25);
  media_state s = state();
  UT_ASSERT(s.playing && !s.ended);
  UT_ASSERT(s.position < 0.3);
  media_seek(file, 55); /* no further than the end */
  media_set_loop(file, 0);
  play(0.05);
  UT_ASSERT(state().ended);
  media_seek(file, -3);
  play(0.02);
  NEAR(0, state().position, 0.0001);
  UT_ASSERT(!state().ended);
}

UT_TEST(problems_are_told_apart) {
  start(1);
  UT_ASSERT_EQ_INT(MEDIA_ERR_IO, open_path("/no/such/file.wav").status);
  media_play(file); /* harmless */
  play(0.02);
  UT_ASSERT(!state().playing);
  media_close(file);
  UT_ASSERT_EQ_INT(MEDIA_ERR_NO_FFMPEG,
                   open_path(UI_TEST_MEDIA_DIR "/clip.mp4").status);
  media_close(file);
  file = NULL;
  teardown();
  if (media_ffmpeg_version() == 0)
    return;
  start(0);
  UT_ASSERT_EQ_INT(MEDIA_ERR_FORMAT,
                   open_path(UI_TEST_MEDIA_DIR "/media_test.c").status);
}

/* 1 red, 2 blue, 3 green, 0 none, by the middle of the picture. */
static int colour(void) {
  media_picture p;
  if (!media_picture_now(file, &p))
    return 0;
  const uint8_t *c = p.rgba + (p.height / 2 * p.width + p.width / 2) * 4;
  UT_ASSERT_EQ_INT(255, c[3]);
  return c[0] > 200 && c[2] < 60   ? 1
         : c[2] > 200 && c[0] < 60 ? 2
         : c[1] > 200 && c[0] < 60 ? 3
                                   : 0;
}

/* A second of red and silence, then one of blue and a tone. */
static void two_seconds(const char *name) {
  media_state s = open_clip(name);
  UT_ASSERT_MSG(s.status == MEDIA_OK, "%s: %s", name,
                media_status_str(s.status));
  UT_ASSERT(s.has_audio && s.has_video);
  UT_ASSERT_EQ_UINT(64, s.width);
  UT_ASSERT_EQ_UINT(48, s.height);
  NEAR(2.0, s.duration, 0.06);
  UT_ASSERT_EQ_STR("Two colours", s.title);
  UT_ASSERT_EQ_STR("Test", s.artist);
  UT_ASSERT_EQ_INT(1, colour()); /* before it plays */
  media_play(file);
  float a = play(0.9);
  UT_ASSERT_MSG(a < 0.02f, "%g", (double)a);
  UT_ASSERT_EQ_INT(1, colour());
  play(0.2);
  UT_ASSERT_EQ_INT(2, colour());
  float b = play(0.2);
  UT_ASSERT_MSG(b > 0.2f, "%g", (double)b);
  for (int i = 0; i < 100 && !state().ended; ++i)
    play(0.01);
  UT_ASSERT(state().ended);
  UT_ASSERT_EQ_INT(2, colour());
  /* back, to a picture between two that decoding can start at */
  media_seek(file, 0.5);
  UT_ASSERT(media_wait(file, 5000));
  UT_ASSERT_EQ_INT(1, colour());
  media_seek(file, 1.5);
  UT_ASSERT(media_wait(file, 5000));
  UT_ASSERT_EQ_INT(2, colour());
  media_seek(file, 0.98);
  media_play(file);
  float c = play(0.01);
  UT_ASSERT_MSG(c < 0.1f, "%g", (double)c);
  UT_ASSERT_EQ_INT(1, colour());
  UT_ASSERT(play(0.2) > 0.2f);
  media_seek(file, 0);
  media_wait(file, 5000);
  UT_ASSERT_EQ_INT(1, colour());
  media_seek(file, 100); /* the last picture */
  media_wait(file, 5000);
  UT_ASSERT_EQ_INT(2, colour());
}

UT_TEST(mp4_sound_and_pictures) { two_seconds("clip.mp4"); }
UT_TEST(webm_sound_and_pictures) { two_seconds("clip.webm"); }

UT_TEST(turned_and_small_pictures) {
  media_state s = open_clip("turned.mp4");
  UT_ASSERT_EQ_INT(MEDIA_OK, s.status);
  UT_ASSERT(!s.has_audio);
  UT_ASSERT_EQ_UINT(48, s.width);
  UT_ASSERT_EQ_UINT(64, s.height);
  media_picture p;
  UT_ASSERT(media_picture_now(file, &p));
  UT_ASSERT_EQ_INT(270, p.turn);
  UT_ASSERT_EQ_UINT(64, p.width);
  UT_ASSERT_EQ_INT(3, colour());
  media_set_drawn_size(file, 12, 16);
  media_seek(file, 0.2);
  media_wait(file, 5000);
  UT_ASSERT(media_picture_now(file, &p));
  UT_ASSERT_EQ_UINT(16, p.width);
  UT_ASSERT_EQ_UINT(12, p.height);
  media_play(file); /* the mixer's clock serves without sound too */
  play(0.1);
  NEAR(0.3, state().position, 0.001);
  play(0.3);
  UT_ASSERT(state().ended);
}

UT_TEST(closing_while_busy) {
  if (media_ffmpeg_version() == 0)
    UT_SKIP("FFmpeg's libraries are not installed");
  start(0);
  for (int i = 0; i < 20; ++i) {
    UT_ASSERT_EQ_INT(MEDIA_OK,
                     media_open(sys, UI_TEST_MEDIA_DIR "/clip.mp4", &file));
    if (i % 2)
      media_play(file);
    if (i % 3 == 0)
      media_seek(file, 1.2);
    if (i % 4 == 0)
      os_sleep_ms((unsigned)i);
    media_close(file);
    file = NULL;
  }
}

/* How often the left channel goes up through zero in `n` frames. */
static int ups(const float *s, uint32_t n) {
  int k = 0;
  for (uint32_t i = 1; i < n; ++i)
    k += s[i * 2 - 2] < 0 && s[i * 2] >= 0;
  return k;
}

/* clip.mp4's second half is a tone of 440 Hz. */
static void at_speed(double speed) {
  static float out[MEDIA_RATE * 2];
  media_state s = open_clip("clip.mp4");
  UT_ASSERT_EQ_INT(MEDIA_OK, s.status);
  media_seek(file, 1.1);
  media_set_speed(file, speed);
  media_play(file);
  media_system_mix(sys, out, MEDIA_RATE / 5);
  s = state();
  NEAR(speed, s.speed, 0);
  NEAR(1.1 + 0.2 * speed, s.position, 0.001);
  int k = ups(out, MEDIA_RATE / 5); /* 88 in 0.2 s, whatever the speed */
  UT_ASSERT_MSG(k >= 86 && k <= 90, "%g: %d", speed, k);
  float low = 1, top = 0; /* and no holes: each 5 ms as loud */
  for (int b = 2; b < 38; ++b) {
    float t = 0;
    for (int i = 0; i < 240; ++i)
      t = fmaxf(t, fabsf(out[(b * 240 + i) * 2]));
    low = fminf(low, t);
    top = fmaxf(top, t);
  }
  UT_ASSERT_MSG(low > top * 0.8f, "%g: %g..%g", speed, (double)low,
                (double)top);
  UT_ASSERT_EQ_INT(2, colour());
  for (int i = 0; i < 400 && !state().ended; ++i)
    media_system_mix(sys, NULL, 480);
  UT_ASSERT(state().ended);
  media_close(file);
  file = NULL;
  teardown();
}

UT_TEST(speed_keeps_the_pitch) {
  at_speed(0.25);
  at_speed(0.8);
  at_speed(1);
  at_speed(1.5);
  at_speed(3);
}

UT_TEST(speed_changes_while_it_plays) {
  start(1);
  open_path(wav(48000, 48000, 8192));
  media_play(file);
  play(0.1);
  media_set_speed(file, 2);
  play(0.2);
  NEAR(0.5, state().position, 0.001);
  media_set_speed(file, 1);
  play(0.1);
  NEAR(0.6, state().position, 0.001);
  media_set_speed(file, 100);
  NEAR(MEDIA_FASTEST, state().speed, 0);
  media_set_speed(file, 0); /* nothing */
  NEAR(MEDIA_FASTEST, state().speed, 0);
}

UT_TEST(two_at_once_are_mixed) {
  start(1);
  media *other;
  const char *path = wav(48000, 48000, 8192);
  open_path(path);
  UT_ASSERT_EQ_INT(MEDIA_OK, media_open(sys, path, &other));
  media_play(file);
  media_play(other);
  NEAR(0.5, play(0.1), 0.01);
  media_close(other);
  NEAR(0.25, play(0.1), 0.01);
}

/* Opens, plays and closes a file with one allocation failing. */
static void run_short_of_memory(const char *path, int no_ffmpeg, long until) {
  media_options o = {0};
  media_picture p;
  o.no_device = 1;
  o.no_ffmpeg = no_ffmpeg;
  g_failed = 0;
  os_atomic_swap(&g_until, until);
  if (media_system_create(&o, &sys) == MEDIA_OK &&
      media_open(sys, path, &file) == MEDIA_OK) {
    media_wait(file, 10000);
    media_play(file);
    media_system_mix(sys, NULL, 4800);
    media_picture_now(file, &p);
  }
  os_atomic_swap(&g_until, 0);
  media_close(file);
  file = NULL;
  media_system_destroy(sys);
  sys = NULL;
}

UT_TEST(out_of_memory_fails_cleanly) {
  long n = 1;
  const char *path = wav(24000, 12000, 1000);
  for (g_failed = 1; g_failed; ++n) {
    UT_ASSERT(n < 200);
    run_short_of_memory(path, 1, n);
  }
  UT_ASSERT(n > 5);
  if (media_ffmpeg_version() == 0)
    return;
  for (n = 1, g_failed = 1; g_failed; ++n) {
    UT_ASSERT(n < 400);
    run_short_of_memory(UI_TEST_MEDIA_DIR "/clip.mp4", 0, n);
  }
}

int main(int argc, char **argv) {
  (void)argc;
  (void)argv;
  static const ui_allocator failing = {t_alloc, t_realloc, t_free, NULL};
  if (ui_set_allocator(&failing) != UI_MEM_OK)
    return 1;
  static const ut_case cases[] = {
      UT_CASE(rejects_bad_arguments),   UT_CASE(wav_plays_without_ffmpeg),
      UT_CASE(seeking_and_looping),     UT_CASE(problems_are_told_apart),
      UT_CASE(mp4_sound_and_pictures),  UT_CASE(webm_sound_and_pictures),
      UT_CASE(turned_and_small_pictures), UT_CASE(closing_while_busy),
      UT_CASE(speed_keeps_the_pitch),    UT_CASE(speed_changes_while_it_plays),
      UT_CASE(two_at_once_are_mixed),     UT_CASE(out_of_memory_fails_cleanly),
  };
  ut_set_teardown(teardown);
  return ut_run("media", cases, UT_COUNT(cases));
}
