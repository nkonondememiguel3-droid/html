/*
 * media.c - players: a decoding thread per file, one mixer for all.
 *
 * Who touches what: `m->lock` guards everything in a media below it but
 * what is marked as the worker's own. The mixer (the sound card's thread,
 * or whoever calls media_system_mix) takes it only to copy samples out, the
 * worker only to put decoded ones in: decoding itself runs without it.
 * `sys->lock` guards the list of files; it is taken first.
 */
#include "media.h"
#include "media_miniaudio.h"
#include "media_source.h"
#include "media_stretch.h"
#include "ui_mem.h"
#include "ui_os.h"

#include <math.h>
#include <string.h>

#define RING MEDIA_RATE /* sound decoded ahead, in frames */
#define CHUNK 2048
#define PICTURES 4       /* decoded ahead */
#define TICK 0.2         /* seconds between notifications while playing */
#define SLIP 0.03        /* sound this far from its time is put right */
#define IDLE_MS 3000     /* the sound card is let go after this long */

typedef struct picture {
  uint8_t *rgba;
  size_t size;
  uint32_t w, h;
  double time, end;
  uint64_t serial;
} picture;

struct media_system {
  media_options o;
  os_lock lock;
  media *first;
  ma_device device;
  int has_device, device_failed, device_on;
  uint64_t retry_at; /* when to try again to start it */
  volatile long quiet; /* ms that nothing has played */
};

struct media {
  media_system *sys;
  media *next;
  char *path;
  os_thread worker;
  os_lock lock;
  os_cond work;  /* for the worker: there is something to do */
  os_cond news;  /* for those who wait for the worker */

  int quit;
  int ready;
  media_status status;
  media_info info;

  int playing, ended, loop, muted;
  float volume;
  double position; /* of what is heard now */
  double tick;     /* when to notify again */
  double speed;    /* as asked for */
  double rate;     /* .. and as the ring has it, since the last seek */
  int seek_wanted;
  double seek_to;
  int settled; /* since the last seek something has been decoded */

  float *ring; /* RING frames of stereo, at `rate` */
  uint32_t ring_at, ring_n;
  int audio_end, video_end; /* everything is decoded */

  picture queue[PICTURES]; /* by time */
  uint32_t queue_at, queue_n;
  int told; /* the next one's time has come and been notified */
  picture shown;
  uint32_t drawn_w, drawn_h;
  uint64_t serial;

  /* the worker's own */
  const media_source_ops *ops;
  void *source;
  double from;       /* what comes before is passed over */
  double sound_next; /* where the ring ends */
  media_stretch stretch;
  int late;          /* frames in the buffer that wait for silence .. */
  double late_time;  /* .. up to here */
  int passed;        /* since the last seek pictures were only passed over */
  picture spare;
};

static void notify(const media *m) {
  if (m->sys->o.notify != NULL)
    m->sys->o.notify(m->sys->o.userdata);
}

static picture *queued(media *m, uint32_t i) {
  return &m->queue[(m->queue_at + i) % PICTURES];
}

/* --- the mixer ---------------------------------------------------------------- */

static int all_sound_out(const media *m) {
  return !m->info.has_audio || (m->audio_end && m->ring_n == 0);
}

static int all_pictures_out(media *m) {
  if (!m->info.has_video)
    return 1;
  if (!m->video_end)
    return 0;
  double end = m->queue_n > 0 ? queued(m, m->queue_n - 1)->end : m->shown.end;
  return m->position >= end;
}

/* Adds the next frames of one file to `out` and moves it on. Returns
 * whether it is playing. */
static int mix_one(media *m, float *out, uint32_t frames) {
  int tell = 0;
  os_lock_acquire(&m->lock);
  uint32_t go = frames; /* how far it moves */
  if (!m->ready || m->status != MEDIA_OK || !m->playing || m->seek_wanted ||
      !m->settled)
    go = 0;
  else if (m->info.has_audio && !m->audio_end && m->ring_n < frames)
    go = m->ring_n; /* and waits for more */
  float volume = m->muted ? 0 : m->volume;
  uint32_t n = go < m->ring_n ? go : m->ring_n;
  for (uint32_t i = 0; i < n; ++i) {
    const float *s = &m->ring[(m->ring_at + i) % RING * 2];
    if (out != NULL) {
      out[i * 2] += s[0] * volume;
      out[i * 2 + 1] += s[1] * volume;
    }
  }
  m->ring_at = (m->ring_at + n) % RING;
  m->ring_n -= n;
  if (go > 0) {
    m->position += (double)go / MEDIA_RATE * m->rate;
    if (m->queue_n > 0 && !m->told && queued(m, 0)->time <= m->position)
      m->told = tell = 1;
    if (m->position >= m->tick) {
      m->tick = m->position + TICK;
      tell = 1;
    }
    if (all_sound_out(m) && all_pictures_out(m)) {
      if (m->loop) {
        m->seek_wanted = 1;
        m->seek_to = 0;
      } else {
        m->playing = 0;
        m->ended = 1;
        if (m->info.duration > 0)
          m->position = m->info.duration;
      }
      tell = 1;
    }
  }
  if (go < frames || m->ring_n < RING / 2 || m->seek_wanted || tell)
    os_cond_signal(&m->work);
  int playing = m->playing;
  os_lock_release(&m->lock);
  if (tell)
    notify(m);
  return playing;
}

static int mix_all(media_system *sys, float *out, uint32_t frames) {
  int any = 0;
  os_lock_acquire(&sys->lock);
  for (media *m = sys->first; m != NULL; m = m->next)
    any |= mix_one(m, out, frames);
  os_lock_release(&sys->lock);
  for (uint32_t i = 0; out != NULL && i < frames * 2; ++i)
    out[i] = out[i] > 1 ? 1 : out[i] < -1 ? -1 : out[i];
  return any;
}

static void on_device(ma_device *d, void *out, const void *in,
                      ma_uint32 frames) {
  (void)in;
  media_system *sys = d->pUserData;
  if (mix_all(sys, out, frames)) { /* `out` comes silent */
    os_atomic_swap(&sys->quiet, 0);
    return;
  }
  long ms = (long)(frames * 1000 / MEDIA_RATE), before = os_atomic_load(&sys->quiet);
  if (before <= IDLE_MS && os_atomic_add(&sys->quiet, ms) > IDLE_MS &&
      sys->o.notify != NULL)
    sys->o.notify(sys->o.userdata); /* run_device can stop this */
}

/* Has everything that the next `frames` need been decoded? */
static int supplied(media *m, uint32_t frames) {
  if (m->ready && (m->status != MEDIA_OK || (!m->playing && !m->seek_wanted &&
                                             m->settled)))
    return 1;
  if (!m->ready || m->seek_wanted || !m->settled)
    return 0;
  double to = m->position + (double)frames / MEDIA_RATE * m->rate;
  return (!m->info.has_audio || m->audio_end || m->ring_n >= frames) &&
         (!m->info.has_video || m->video_end ||
          (m->queue_n > 0 && queued(m, m->queue_n - 1)->end > to) ||
          (m->queue_n == PICTURES && queued(m, 1)->time > m->position));
}

void media_system_mix(media_system *sys, float *out, uint32_t frames) {
  if (sys == NULL || !sys->o.no_device)
    return;
  if (out != NULL)
    memset(out, 0, (size_t)frames * 2 * sizeof *out);
  while (frames > 0) {
    uint32_t n = frames < 480 ? frames : 480;
    for (media *m = sys->first; m != NULL; m = m->next) {
      uint64_t until = os_ticks_ms() + 5000; /* not for ever */
      os_lock_acquire(&m->lock);
      while (!supplied(m, n) && os_ticks_ms() < until) {
        os_cond_signal(&m->work);
        os_cond_wait(&m->news, &m->lock, 100);
      }
      os_lock_release(&m->lock);
    }
    mix_all(sys, out, n);
    frames -= n;
    if (out != NULL)
      out += n * 2;
  }
}

/* Opens and starts the sound card when something plays, and lets it go when
 * nothing has for a while. */
static void run_device(media_system *sys) {
  if (sys->o.no_device || sys->device_failed)
    return;
  int any = 0;
  for (media *m = sys->first; m != NULL && !any; m = m->next) {
    os_lock_acquire(&m->lock);
    any = m->playing;
    os_lock_release(&m->lock);
  }
  if (!any) {
    if (sys->device_on && os_atomic_load(&sys->quiet) > IDLE_MS) {
      ma_device_stop(&sys->device);
      sys->device_on = 0;
    }
    return;
  }
  /* it may have stopped by itself: unplugged, or the sound server ended */
  if (sys->device_on && !ma_device_is_started(&sys->device))
    sys->device_on = 0;
  if (!sys->device_on && os_ticks_ms() < sys->retry_at)
    return;
  if (!sys->has_device) {
    ma_device_config c = ma_device_config_init(ma_device_type_playback);
    c.playback.format = ma_format_f32;
    c.playback.channels = 2;
    c.sampleRate = MEDIA_RATE;
    c.dataCallback = on_device;
    c.pUserData = sys;
    c.periodSizeInMilliseconds = 10;
    /* (without a sound card, miniaudio has a silent one that keeps time) */
    if (ma_device_init(NULL, &c, &sys->device) != MA_SUCCESS) {
      sys->device_failed = 1;
      return;
    }
    sys->has_device = 1;
  }
  if (!sys->device_on) {
    os_atomic_swap(&sys->quiet, 0);
    sys->device_on = ma_device_start(&sys->device) == MA_SUCCESS;
    if (!sys->device_on) { /* perhaps another one will do */
      ma_device_uninit(&sys->device);
      sys->has_device = 0;
      sys->retry_at = os_ticks_ms() + 1000;
    }
  }
}

/* --- the worker ------------------------------------------------------------------ */

static const media_source_ops *ops_for(const media_system *sys,
                                       const char *path,
                                       media_status *status) {
  *status = MEDIA_OK;
  if (!os_file_exists(path)) {
    *status = MEDIA_ERR_IO;
    return NULL;
  }
  const media_source_ops *ops = sys->o.no_ffmpeg ? NULL : media_ffmpeg();
  if (ops == NULL)
    ops = media_builtin_for(path);
  if (ops == NULL)
    *status = MEDIA_ERR_NO_FFMPEG;
  return ops;
}

/* The size to make a picture: halved while it stays as large as drawn. */
static void picture_size(const media *m, uint32_t *w, uint32_t *h) {
  uint32_t dw = m->drawn_w, dh = m->drawn_h;
  if (m->info.turn % 180 != 0) {
    dw = m->drawn_h;
    dh = m->drawn_w;
  }
  *w = m->info.width;
  *h = m->info.height;
  while (dw > 0 && dh > 0 && *w / 2 >= dw && *h / 2 >= dh) {
    *w /= 2;
    *h /= 2;
  }
}

/* Forgets what is decoded and goes on from m->seek_to. Locked; unlocks
 * while it seeks. */
static void do_seek(media *m) {
  double to = m->seek_to;
  if (m->info.duration > 0 && to > m->info.duration)
    to = m->info.duration;
  m->seek_wanted = m->settled = 0;
  os_lock_release(&m->lock);
  int ok = m->ops->seek(m->source, to);
  os_lock_acquire(&m->lock);
  m->ring_at = m->ring_n = 0;
  m->queue_n = 0;
  m->told = 0;
  m->audio_end = !m->info.has_audio || !ok;
  m->video_end = !m->info.has_video || !ok;
  m->position = to;
  m->tick = to;
  m->from = to;
  m->passed = m->late = 0;
  m->sound_next = to;
  m->rate = m->speed;
  media_stretch_start(&m->stretch, m->rate);
}

/* Puts n frames (at most CHUNK), or silence, at the end of the ring, faster
 * or slower as is asked. There is room. Locked. */
static void add_sound(media *m, const float *s, uint32_t n) {
  m->sound_next += (double)n / MEDIA_RATE;
  if (m->rate != 1)
    media_stretch_put(&m->stretch, s, n);
  for (;;) {
    float some[256 * 2];
    if (m->rate != 1) {
      n = media_stretch_take(&m->stretch, some, 256);
      s = some;
    }
    if (n == 0)
      return;
    for (uint32_t i = 0; i < n; ++i) {
      float *to = &m->ring[(m->ring_at + m->ring_n + i) % RING * 2];
      to[0] = s != NULL ? s[i * 2] : 0;
      to[1] = s != NULL ? s[i * 2 + 1] : 0;
    }
    m->ring_n += n;
    if (m->rate == 1)
      return;
  }
}

/* Room in the ring for one more CHUNK and as much silence before it? */
static int has_room(const media *m) {
  return m->ring_n + (uint32_t)(CHUNK * 2 / m->rate) + MEDIA_STRETCH_MORE <=
         RING;
}

static void decode_sound(media *m, float *buf) {
  double time = m->late_time;
  int n = m->late;
  m->late = 0;
  if (n == 0) {
    os_lock_release(&m->lock);
    n = m->ops->audio(m->source, buf, CHUNK, &time);
    os_lock_acquire(&m->lock);
  }
  if (m->seek_wanted)
    return;
  if (n <= 0) {
    if (m->rate != 1) { /* what is still in there */
      media_stretch_end(&m->stretch);
      add_sound(m, NULL, 0);
    }
    m->audio_end = 1;
    return;
  }
  const float *s = buf;
  double off = time - m->sound_next;
  if (off > SLIP) { /* it starts later: silence until then */
    double gap = off * MEDIA_RATE;
    add_sound(m, NULL, gap < CHUNK ? (uint32_t)gap : CHUNK);
    if (gap > CHUNK) { /* more than fits: the rest the next time round */
      m->late = n;
      m->late_time = time;
      return;
    }
  } else if (off < -SLIP || time < m->from) { /* before where we want to be */
    double early = (m->sound_next - time) * MEDIA_RATE;
    if (early >= n)
      return;
    if (early > 0) {
      s += (size_t)early * 2;
      n -= (int)early;
    }
  }
  add_sound(m, s, (uint32_t)n);
}

static void decode_picture(media *m) {
  picture *p = &m->spare;
  double time = 0, length = 0;
  os_lock_release(&m->lock);
  int more = m->ops->video(m->source, &time, &length);
  os_lock_acquire(&m->lock);
  if (m->seek_wanted)
    return;
  if (!more) {
    m->video_end = 1;
    if (!m->passed)
      return; /* else sought to the very end: show the last one */
  } else {
    p->time = time;
    p->end = time + length;
  }
  /* passed over: what comes before a place sought, and what is late when
   * there is more to come (but something is shown now and then) */
  if (more && (p->end <= m->from ||
               (m->playing && p->end < m->position && m->shown.rgba != NULL &&
                m->position - m->shown.time < 0.5))) {
    m->passed |= p->end <= m->from;
    return;
  }
  m->passed = 0;
  uint32_t w, h;
  picture_size(m, &w, &h);
  os_lock_release(&m->lock);
  size_t size = (size_t)w * h * 4;
  if (p->size < size) {
    ui_mem_free(p->rgba);
    p->rgba = ui_mem_malloc(size);
    p->size = p->rgba != NULL ? size : 0;
  }
  p->w = w;
  p->h = h;
  int ok = p->rgba != NULL && size > 0 && m->ops->convert(m->source, p->rgba,
                                                          w, h);
  os_lock_acquire(&m->lock);
  if (!ok || m->seek_wanted)
    return;
  p->serial = ++m->serial;
  picture *to = queued(m, m->queue_n++);
  picture old = *to;
  *to = *p;
  m->spare = old; /* its memory is used again */
}

static void open_source(media *m) {
  media_info info;
  memset(&info, 0, sizeof info);
  info.stretch = 1;
  media_status st;
  const media_source_ops *ops = ops_for(m->sys, m->path, &st);
  void *source = NULL;
  if (ops != NULL)
    st = ops->open(m->path, &source, &info);
  float *ring = st == MEDIA_OK && info.has_audio
                    ? ui_mem_malloc((size_t)RING * 2 * sizeof *ring)
                    : NULL;
  if (st == MEDIA_OK && info.has_audio && ring == NULL) {
    ops->close(source);
    source = NULL;
    st = MEDIA_ERR_NOMEM;
  }
  os_lock_acquire(&m->lock);
  m->ops = ops;
  m->source = source;
  m->info = info;
  m->ring = ring;
  m->status = st;
  m->audio_end = !info.has_audio;
  m->video_end = !info.has_video;
  m->ready = 1;
  if (st != MEDIA_OK)
    m->playing = 0;
}

static OS_THREAD_FN(work, arg) {
  media *m = arg;
  float *buf = ui_mem_malloc((size_t)CHUNK * 2 * sizeof *buf);
  open_source(m); /* locks */
  if (buf == NULL && m->status == MEDIA_OK)
    m->status = MEDIA_ERR_NOMEM;
  os_cond_broadcast(&m->news);
  os_lock_release(&m->lock);
  notify(m);
  os_lock_acquire(&m->lock);
  while (!m->quit) {
    if (m->status != MEDIA_OK) {
      os_cond_wait(&m->work, &m->lock, OS_FOREVER);
      continue;
    }
    if (m->seek_wanted)
      do_seek(m);
    /* pictures whose time is over, if nobody takes them */
    while (m->queue_n >= 2 && queued(m, 1)->time <= m->position) {
      m->queue_at = (m->queue_at + 1) % PICTURES;
      --m->queue_n;
    }
    int sound = !m->audio_end && has_room(m);
    int picture_due = !m->video_end && m->queue_n < PICTURES;
    /* sound first when it is short: a gap is heard, a late picture is not
     * seen */
    if (sound && (m->ring_n < RING / 4 || !picture_due))
      decode_sound(m, buf);
    else if (picture_due)
      decode_picture(m);
    else if (sound)
      decode_sound(m, buf);
    if (m->quit || m->seek_wanted)
      continue;
    int settled = (m->ring_n > 0 || m->audio_end) &&
                  (m->queue_n > 0 || m->video_end);
    if (settled && !m->settled) {
      m->settled = 1;
      os_cond_broadcast(&m->news);
      os_lock_release(&m->lock);
      notify(m); /* the first picture after a seek */
      os_lock_acquire(&m->lock);
      continue;
    }
    os_cond_broadcast(&m->news);
    sound = !m->audio_end && has_room(m);
    if (!sound && (m->video_end || m->queue_n == PICTURES))
      os_cond_wait(&m->work, &m->lock, OS_FOREVER);
  }
  os_lock_release(&m->lock);
  if (m->source != NULL)
    m->ops->close(m->source);
  ui_mem_free(buf);
  return 0;
}

/* --- public ------------------------------------------------------------------------- */

media_status media_system_create(const media_options *o, media_system **out) {
  if (out == NULL)
    return MEDIA_ERR_INVALID_ARG;
  *out = ui_mem_calloc(1, sizeof **out);
  if (*out == NULL)
    return MEDIA_ERR_NOMEM;
  if (o != NULL)
    (*out)->o = *o;
  os_lock_init(&(*out)->lock);
  return MEDIA_OK;
}

void media_system_destroy(media_system *sys) {
  if (sys == NULL)
    return;
  if (sys->has_device)
    ma_device_uninit(&sys->device);
  os_lock_destroy(&sys->lock);
  ui_mem_free(sys);
}

media_status media_open(media_system *sys, const char *path, media **out) {
  if (out == NULL)
    return MEDIA_ERR_INVALID_ARG;
  *out = NULL;
  if (sys == NULL || path == NULL)
    return MEDIA_ERR_INVALID_ARG;
  media *m = ui_mem_calloc(1, sizeof *m);
  if (m == NULL || (m->path = ui_mem_strdup(path)) == NULL) {
    ui_mem_free(m);
    return MEDIA_ERR_NOMEM;
  }
  m->sys = sys;
  m->volume = 1;
  m->speed = m->rate = 1;
  os_lock_init(&m->lock);
  os_cond_init(&m->work);
  os_cond_init(&m->news);
  if (!os_thread_start(&m->worker, work, m)) {
    os_cond_destroy(&m->news);
    os_cond_destroy(&m->work);
    os_lock_destroy(&m->lock);
    ui_mem_free(m->path);
    ui_mem_free(m);
    return MEDIA_ERR_NOMEM;
  }
  os_lock_acquire(&sys->lock);
  m->next = sys->first;
  sys->first = m;
  os_lock_release(&sys->lock);
  *out = m;
  return MEDIA_OK;
}

void media_close(media *m) {
  if (m == NULL)
    return;
  os_lock_acquire(&m->sys->lock);
  media **at = &m->sys->first;
  while (*at != m)
    at = &(*at)->next;
  *at = m->next;
  os_lock_release(&m->sys->lock);
  os_lock_acquire(&m->lock);
  m->quit = 1;
  os_cond_signal(&m->work);
  os_lock_release(&m->lock);
  os_thread_join(m->worker);
  run_device(m->sys);
  os_cond_destroy(&m->news);
  os_cond_destroy(&m->work);
  os_lock_destroy(&m->lock);
  for (int i = 0; i < PICTURES; ++i)
    ui_mem_free(m->queue[i].rgba);
  ui_mem_free(m->shown.rgba);
  ui_mem_free(m->spare.rgba);
  ui_mem_free(m->ring);
  ui_mem_free(m->path);
  ui_mem_free(m);
}

void media_get(const media *cm, media_state *out) {
  if (out == NULL)
    return;
  memset(out, 0, sizeof *out);
  out->title = out->artist = "";
  if (cm == NULL)
    return;
  media *m = (media *)cm; /* for the lock */
  run_device(m->sys);
  os_lock_acquire(&m->lock);
  const media_info *i = &m->info;
  out->ready = m->ready;
  out->status = m->status;
  out->playing = m->playing;
  out->ended = m->ended;
  out->speed = m->speed;
  out->volume = m->volume;
  out->muted = m->muted;
  out->position = m->seek_wanted ? m->seek_to : m->position;
  if (m->ready && m->status == MEDIA_OK) {
    uint32_t w = (uint32_t)lroundf((float)i->width * i->stretch);
    int side = i->turn % 180 != 0;
    out->seeking = m->seek_wanted || !m->settled;
    out->has_audio = i->has_audio;
    out->has_video = i->has_video;
    out->width = side ? i->height : w;
    out->height = side ? w : i->height;
    out->duration = i->duration;
    out->title = i->title;
    out->artist = i->artist;
  }
  os_lock_release(&m->lock);
}

int media_wait(media *m, uint32_t ms) {
  if (m == NULL)
    return 0;
  uint64_t until = os_ticks_ms() + ms;
  os_lock_acquire(&m->lock);
  while (!m->ready ||
         (m->status == MEDIA_OK && (!m->settled || m->seek_wanted))) {
    uint64_t now = os_ticks_ms();
    if (now >= until)
      break;
    os_cond_wait(&m->news, &m->lock, (uint32_t)(until - now));
  }
  int ready = m->ready;
  os_lock_release(&m->lock);
  return ready;
}

/* Locked. */
static void seek_to(media *m, double t) {
  m->seek_wanted = 1;
  m->seek_to = t > 0 ? (t < 1e9 ? t : 1e9) : 0; /* (0 for NAN) */
  m->ended = 0;
  os_cond_signal(&m->work);
}

void media_play(media *m) {
  if (m == NULL)
    return;
  os_lock_acquire(&m->lock);
  if (!m->ready || m->status == MEDIA_OK) {
    if (m->ended)
      seek_to(m, 0);
    m->playing = 1;
  }
  os_lock_release(&m->lock);
  run_device(m->sys);
}

void media_pause(media *m) {
  if (m == NULL)
    return;
  os_lock_acquire(&m->lock);
  m->playing = 0;
  os_lock_release(&m->lock);
}

void media_seek(media *m, double t) {
  if (m == NULL)
    return;
  os_lock_acquire(&m->lock);
  seek_to(m, t);
  os_lock_release(&m->lock);
}

void media_set_volume(media *m, float volume, int muted) {
  if (m == NULL)
    return;
  os_lock_acquire(&m->lock);
  m->volume = volume > 0 ? (volume < 1 ? volume : 1) : 0;
  m->muted = muted != 0;
  os_lock_release(&m->lock);
}

void media_set_loop(media *m, int loop) {
  if (m == NULL)
    return;
  os_lock_acquire(&m->lock);
  m->loop = loop != 0;
  os_lock_release(&m->lock);
}

void media_set_speed(media *m, double speed) {
  if (m == NULL || !(speed > 0))
    return;
  speed = speed < MEDIA_SLOWEST   ? MEDIA_SLOWEST
          : speed > MEDIA_FASTEST ? MEDIA_FASTEST
                                  : speed;
  os_lock_acquire(&m->lock);
  if (m->speed != speed) {
    m->speed = speed;
    /* what is decoded has the old speed: again from here */
    if (!m->seek_wanted && !m->ended) {
      m->seek_wanted = 1;
      m->seek_to = m->position;
      os_cond_signal(&m->work);
    }
  }
  os_lock_release(&m->lock);
}

int media_picture_now(media *m, media_picture *out) {
  if (m == NULL || out == NULL)
    return 0;
  os_lock_acquire(&m->lock);
  /* the last one whose time has come; after a seek, the first there is */
  int fresh = 0;
  while (m->queue_n > 0 && !m->seek_wanted &&
         (queued(m, 0)->time <= m->position ||
          (!fresh && (m->shown.rgba == NULL || m->shown.time > m->position ||
                      m->shown.end <= m->from)))) {
    picture old = m->shown;
    m->shown = *queued(m, 0);
    *queued(m, 0) = old;
    m->queue_at = (m->queue_at + 1) % PICTURES;
    --m->queue_n;
    fresh = 1;
  }
  if (fresh) {
    m->told = 0;
    os_cond_signal(&m->work);
  }
  int have = m->shown.rgba != NULL;
  if (have) {
    out->rgba = m->shown.rgba;
    out->width = m->shown.w;
    out->height = m->shown.h;
    out->turn = m->info.turn;
    out->serial = m->shown.serial;
  }
  os_lock_release(&m->lock);
  return have;
}

void media_set_drawn_size(media *m, uint32_t width, uint32_t height) {
  if (m == NULL)
    return;
  os_lock_acquire(&m->lock);
  m->drawn_w = width;
  m->drawn_h = height;
  os_lock_release(&m->lock);
}

const char *media_status_str(media_status s) {
  switch (s) {
  case MEDIA_OK:
    return "ok";
  case MEDIA_ERR_INVALID_ARG:
    return "invalid argument";
  case MEDIA_ERR_NOMEM:
    return "out of memory";
  case MEDIA_ERR_IO:
    return "the file cannot be read";
  case MEDIA_ERR_FORMAT:
    return "not an audio or video file, or damaged";
  case MEDIA_ERR_CODEC:
    return "no decoder for what is in the file";
  case MEDIA_ERR_NO_FFMPEG:
    return "this format needs FFmpeg's libraries (version 6.1, 7 or 8)";
  }
  return "unknown error";
}
