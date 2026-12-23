/*
 * media_ffmpeg.c - files through FFmpeg's libraries. Compiled once for each
 * major version, with MEDIA_FFMPEG set to it and that version's headers.
 *
 * Nothing here links to FFmpeg: every function is looked up in the loaded
 * libraries, and called through g.
 */
#include "ui_mem.h"
#include "media_source.h"

#include <libavcodec/avcodec.h>
#include <libavcodec/packet.h>
#include <libavformat/avformat.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define FUNCTIONS(X)                                                           \
  X(av_log_set_level)                                                          \
  X(av_dict_get)                                                               \
  X(av_frame_alloc)                                                            \
  X(av_frame_free)                                                             \
  X(av_frame_unref)                                                            \
  X(av_channel_layout_default)                                                 \
  X(swr_alloc_set_opts2)                                                       \
  X(swr_init)                                                                  \
  X(swr_convert)                                                               \
  X(swr_free)                                                                  \
  X(sws_getCachedContext)                                                      \
  X(sws_getCoefficients)                                                       \
  X(sws_setColorspaceDetails)                                                  \
  X(sws_scale)                                                                 \
  X(sws_freeContext)                                                           \
  X(av_packet_alloc)                                                           \
  X(av_packet_free)                                                            \
  X(av_packet_unref)                                                           \
  X(av_packet_side_data_get)                                                   \
  X(avcodec_find_decoder)                                                      \
  X(avcodec_alloc_context3)                                                    \
  X(avcodec_free_context)                                                      \
  X(avcodec_parameters_to_context)                                             \
  X(avcodec_open2)                                                             \
  X(avcodec_send_packet)                                                       \
  X(avcodec_receive_frame)                                                     \
  X(avcodec_flush_buffers)                                                     \
  X(avformat_open_input)                                                       \
  X(avformat_find_stream_info)                                                 \
  X(avformat_close_input)                                                      \
  X(av_find_best_stream)                                                       \
  X(av_read_frame)                                                             \
  X(avformat_seek_file)

static struct {
#define X(name) __typeof__(name) *name;
  FUNCTIONS(X)
#undef X
} g;

/* Packets read while looking for the other stream's. */
typedef struct packets {
  AVPacket **p;
  size_t first, n, cap;
} packets;

typedef struct stream {
  int index; /* -1: none */
  AVCodecContext *codec;
  double unit; /* seconds per tick */
  packets waiting;
  int drained; /* the decoder has been told that nothing follows */
} stream;

typedef struct source {
  AVFormatContext *file;
  double start; /* of the file's own clock */
  int at_end;
  stream audio, video;
  AVFrame *frame, *picture;
  /* sound */
  struct SwrContext *swr;
  int swr_rate, swr_format, swr_channels;
  double sound_time; /* of what comes out next; NAN: unknown */
  /* pictures */
  struct SwsContext *sws;
  double picture_length, last_time;
} source;

/* --- packets ---------------------------------------------------------------- */

static int put(packets *q, AVPacket *p) {
  if (q->first + q->n == q->cap) {
    if (q->first > 0) {
      memmove(q->p, q->p + q->first, q->n * sizeof(*q->p));
      q->first = 0;
    } else {
      size_t cap = q->cap ? q->cap * 2 : 64;
      AVPacket **v = ui_mem_realloc(q->p, cap * sizeof(*v));
      if (v == NULL)
        return 0;
      q->p = v;
      q->cap = cap;
    }
  }
  q->p[q->first + q->n++] = p;
  return 1;
}

static AVPacket *take(packets *q) {
  if (q->n == 0)
    return NULL;
  --q->n;
  return q->p[q->first++];
}

static void drop_all(packets *q) {
  AVPacket *p;
  while ((p = take(q)) != NULL)
    g.av_packet_free(&p);
  q->first = 0;
}

/* The next packet of a stream; NULL at the end of the file. */
static AVPacket *next_packet(source *s, stream *want) {
  AVPacket *p = take(&want->waiting);
  while (p == NULL && !s->at_end) {
    p = g.av_packet_alloc();
    if (p == NULL || g.av_read_frame(s->file, p) < 0) {
      g.av_packet_free(&p);
      s->at_end = 1;
      return NULL;
    }
    stream *of = p->stream_index == s->audio.index   ? &s->audio
                 : p->stream_index == s->video.index ? &s->video
                                                     : NULL;
    if (of == want)
      return p;
    if (of == NULL || !put(&of->waiting, p))
      g.av_packet_free(&p);
    p = NULL;
  }
  return p;
}

/* Decodes the next frame of a stream into s->frame; 0 at the end. */
static int next_frame(source *s, stream *st) {
  for (int damaged = 0;;) {
    int r = g.avcodec_receive_frame(st->codec, s->frame);
    if (r == 0)
      return 1;
    if (r != AVERROR(EAGAIN) && r != AVERROR_EOF && ++damaged < 1000)
      continue; /* one bad frame is not the end: what follows it may do */
    if (r != AVERROR(EAGAIN) || st->drained)
      return 0;
    AVPacket *p = next_packet(s, st);
    st->drained = p == NULL;
    g.avcodec_send_packet(st->codec, p); /* a damaged one is passed over */
    g.av_packet_free(&p);
  }
}

static double seconds(const source *s, const stream *st, int64_t t) {
  return t == AV_NOPTS_VALUE ? NAN : (double)t * st->unit - s->start;
}

/* --- opening ---------------------------------------------------------------- */

static void f_close(void *source_) {
  source *s = source_;
  stream *both[2] = {&s->audio, &s->video};
  for (int i = 0; i < 2; ++i) {
    drop_all(&both[i]->waiting);
    ui_mem_free(both[i]->waiting.p);
    g.avcodec_free_context(&both[i]->codec);
  }
  g.swr_free(&s->swr);
  g.sws_freeContext(s->sws);
  g.av_frame_free(&s->frame);
  g.av_frame_free(&s->picture);
  g.avformat_close_input(&s->file);
  ui_mem_free(s);
}

static media_status open_stream(source *s, stream *st, enum AVMediaType type) {
  st->index = g.av_find_best_stream(s->file, type, -1, -1, NULL, 0);
  if (st->index < 0)
    return MEDIA_OK;
  AVStream *f = s->file->streams[st->index];
  if (f->disposition & AV_DISPOSITION_ATTACHED_PIC) { /* a cover */
    st->index = -1;
    return MEDIA_OK;
  }
  const AVCodec *codec = g.avcodec_find_decoder(f->codecpar->codec_id);
  st->unit = av_q2d(f->time_base);
  if (codec != NULL)
    st->codec = g.avcodec_alloc_context3(codec);
  if (st->codec != NULL && type == AVMEDIA_TYPE_VIDEO)
    st->codec->thread_count = 0; /* one per processor */
  if (st->codec != NULL)
    st->codec->pkt_timebase = f->time_base;
  if (st->codec == NULL ||
      g.avcodec_parameters_to_context(st->codec, f->codecpar) < 0 ||
      g.avcodec_open2(st->codec, codec, NULL) < 0) {
    st->index = -1;
    return MEDIA_ERR_CODEC;
  }
  return MEDIA_OK;
}

static void tag(const source *s, const char *name, char *out, size_t size) {
  const AVDictionaryEntry *t = g.av_dict_get(s->file->metadata, name, NULL, 0);
  for (unsigned i = 0; t == NULL && i < s->file->nb_streams; ++i)
    t = g.av_dict_get(s->file->streams[i]->metadata, name, NULL, 0);
  size_t n = t != NULL ? strlen(t->value) : 0;
  if (n >= size) { /* cut between characters */
    n = size - 1;
    while (n > 0 && ((unsigned char)t->value[n] & 0xC0) == 0x80)
      --n;
  }
  if (n > 0)
    memcpy(out, t->value, n);
  out[n] = '\0';
}

/* How phones say that they were held on their side. */
static int turn_of(const AVCodecParameters *par) {
  const AVPacketSideData *d =
      g.av_packet_side_data_get(par->coded_side_data, par->nb_coded_side_data,
                                AV_PKT_DATA_DISPLAYMATRIX);
  if (d == NULL || d->size < 9 * sizeof(int32_t))
    return 0;
  int32_t m[9];
  memcpy(m, d->data, sizeof m);
  double deg = atan2((double)m[1], (double)m[0]) * 180 / 3.14159265358979;
  return ((int)lround(deg / 90) * 90 + 360) % 360;
}

static media_status f_open(const char *path, void **out, media_info *info) {
  source *s = ui_mem_calloc(1, sizeof *s);
  if (s == NULL)
    return MEDIA_ERR_NOMEM;
  s->audio.index = s->video.index = -1;
  s->sound_time = NAN;
  media_status st = MEDIA_OK;
  int r = g.avformat_open_input(&s->file, path, NULL, NULL);
  if (r < 0) {
    st = r == AVERROR(ENOENT) || r == AVERROR(EACCES) || r == AVERROR(EISDIR)
             ? MEDIA_ERR_IO
         : r == AVERROR(ENOMEM) ? MEDIA_ERR_NOMEM
                                : MEDIA_ERR_FORMAT;
  } else if (g.avformat_find_stream_info(s->file, NULL) < 0) {
    st = MEDIA_ERR_FORMAT;
  }
  s->frame = g.av_frame_alloc();
  s->picture = g.av_frame_alloc();
  if (st == MEDIA_OK && (s->frame == NULL || s->picture == NULL))
    st = MEDIA_ERR_NOMEM;
  if (st == MEDIA_OK) {
    media_status a = open_stream(s, &s->audio, AVMEDIA_TYPE_AUDIO);
    media_status v = open_stream(s, &s->video, AVMEDIA_TYPE_VIDEO);
    /* one of the two is enough */
    if (s->audio.index < 0 && s->video.index < 0)
      st = a != MEDIA_OK ? a : v != MEDIA_OK ? v : MEDIA_ERR_FORMAT;
  }
  if (st != MEDIA_OK) {
    f_close(s);
    return st;
  }
  if (s->file->start_time != AV_NOPTS_VALUE)
    s->start = (double)s->file->start_time / AV_TIME_BASE;
  if (s->file->duration != AV_NOPTS_VALUE && s->file->duration > 0)
    info->duration = (double)s->file->duration / AV_TIME_BASE;
  info->has_audio = s->audio.index >= 0;
  info->has_video = s->video.index >= 0;
  for (unsigned i = 0; i < s->file->nb_streams; ++i)
    if ((int)i != s->audio.index && (int)i != s->video.index)
      s->file->streams[i]->discard = AVDISCARD_ALL;
  if (info->has_video) {
    const AVStream *f = s->file->streams[s->video.index];
    info->width = (uint32_t)s->video.codec->width;
    info->height = (uint32_t)s->video.codec->height;
    AVRational shape = f->sample_aspect_ratio.num > 0
                           ? f->sample_aspect_ratio
                           : f->codecpar->sample_aspect_ratio;
    info->stretch =
        shape.num > 0 && shape.den > 0 ? (float)av_q2d(shape) : 1.0f;
    info->turn = turn_of(f->codecpar);
    s->picture_length = f->avg_frame_rate.num > 0 && f->avg_frame_rate.den > 0
                            ? 1 / av_q2d(f->avg_frame_rate)
                            : 0.04;
  }
  tag(s, "title", info->title, sizeof info->title);
  tag(s, "artist", info->artist, sizeof info->artist);
  *out = s;
  return MEDIA_OK;
}

/* --- sound -------------------------------------------------------------------- */

static int f_audio(void *source_, float *out, int max, double *time) {
  source *s = source_;
  uint8_t *to[1] = {(uint8_t *)out};
  for (;;) {
    /* what did not fit the last time comes first */
    int n = s->swr != NULL ? g.swr_convert(s->swr, to, max, NULL, 0) : 0;
    if (n <= 0) {
      if (!next_frame(s, &s->audio))
        return 0;
      AVFrame *f = s->frame;
      if (f->ch_layout.nb_channels != s->swr_channels ||
          f->sample_rate != s->swr_rate || f->format != s->swr_format) {
        AVChannelLayout stereo = {0}, in = f->ch_layout;
        g.av_channel_layout_default(&stereo, 2);
        if (in.order == AV_CHANNEL_ORDER_UNSPEC)
          g.av_channel_layout_default(&in, f->ch_layout.nb_channels);
        g.swr_free(&s->swr);
        if (g.swr_alloc_set_opts2(&s->swr, &stereo, AV_SAMPLE_FMT_FLT,
                                  MEDIA_RATE, &in, f->format, f->sample_rate,
                                  0, NULL) < 0 ||
            g.swr_init(s->swr) < 0) {
          g.swr_free(&s->swr);
          return 0;
        }
        s->swr_channels = f->ch_layout.nb_channels;
        s->swr_rate = f->sample_rate;
        s->swr_format = f->format;
      }
      double t = seconds(s, &s->audio, f->best_effort_timestamp);
      if (!isnan(t))
        s->sound_time = t;
      else if (isnan(s->sound_time))
        s->sound_time = 0;
      n = g.swr_convert(s->swr, to, max,
                        (const uint8_t **)(void *)f->extended_data,
                        f->nb_samples);
      g.av_frame_unref(f);
    }
    if (n > 0) {
      *time = s->sound_time;
      s->sound_time += (double)n / MEDIA_RATE;
      return n;
    }
  }
}

/* --- pictures ------------------------------------------------------------------ */

static int f_video(void *source_, double *time, double *duration) {
  source *s = source_;
  if (!next_frame(s, &s->video))
    return 0;
  AVFrame *f = s->frame;
  s->frame = s->picture;
  s->picture = f;
  double t = seconds(s, &s->video, f->best_effort_timestamp);
  *duration = f->duration > 0 ? (double)f->duration * s->video.unit
                              : s->picture_length;
  *time = isnan(t) ? s->last_time : t;
  s->last_time = *time + *duration;
  return 1;
}

static int f_convert(void *source_, uint8_t *rgba, uint32_t w, uint32_t h) {
  source *s = source_;
  const AVFrame *f = s->picture;
  s->sws = g.sws_getCachedContext(s->sws, f->width, f->height, f->format,
                                  (int)w, (int)h, AV_PIX_FMT_RGBA,
                                  SWS_BILINEAR, NULL, NULL, NULL);
  if (s->sws == NULL)
    return 0;
  /* HD video that does not say which YUV it is in uses BT.709 */
  int space = f->colorspace == AVCOL_SPC_UNSPECIFIED
                  ? (f->height >= 720 ? SWS_CS_ITU709 : SWS_CS_ITU601)
                  : (int)f->colorspace;
  const int *in = g.sws_getCoefficients(space);
  g.sws_setColorspaceDetails(s->sws, in, f->color_range == AVCOL_RANGE_JPEG,
                             in, 1, 0, 1 << 16, 1 << 16);
  uint8_t *to[4] = {rgba, NULL, NULL, NULL};
  int row[4] = {(int)w * 4, 0, 0, 0};
  return g.sws_scale(s->sws, (const uint8_t *const *)f->data, f->linesize, 0,
                     f->height, to, row) > 0;
}

static int f_seek(void *source_, double time) {
  source *s = source_;
  int64_t t = (int64_t)((time + s->start) * AV_TIME_BASE);
  if (g.avformat_seek_file(s->file, -1, INT64_MIN, t, t, 0) < 0 &&
      g.avformat_seek_file(s->file, -1, INT64_MIN, t, INT64_MAX, 0) < 0)
    return 0;
  stream *both[2] = {&s->audio, &s->video};
  for (int i = 0; i < 2; ++i) {
    drop_all(&both[i]->waiting);
    both[i]->drained = 0;
    if (both[i]->codec != NULL)
      g.avcodec_flush_buffers(both[i]->codec);
  }
  g.swr_free(&s->swr);
  s->swr_channels = 0;
  s->at_end = 0;
  s->sound_time = NAN;
  s->last_time = time;
  return 1;
}

/* --- binding -------------------------------------------------------------------- */

#define JOIN_(a, b) a##b
#define JOIN(a, b) JOIN_(a, b)

const media_source_ops *JOIN(media_ffmpeg, MEDIA_FFMPEG)(media_symbol_fn find,
                                                         void *libs) {
  static const media_source_ops ops = {f_open,  f_close,   f_audio,
                                       f_video, f_convert, f_seek};
#define X(name)                                                                \
  g.name = (__typeof__(g.name))find(libs, #name);                              \
  if (g.name == NULL)                                                          \
    return NULL;
  FUNCTIONS(X)
#undef X
  g.av_log_set_level(AV_LOG_QUIET);
  return &ops;
}
