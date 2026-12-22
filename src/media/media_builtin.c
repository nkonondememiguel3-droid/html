/*
 * media_builtin.c - WAV, FLAC and MP3 through miniaudio's decoders.
 */
#include "ui_mem.h"
#include "media_miniaudio.h"
#include "media_source.h"
#include "ui_os.h"

#include <string.h>

typedef struct builtin {
  ma_decoder decoder;
  uint64_t at; /* frames given out */
} builtin;

static FILE *open_file(const char *path) {
#ifdef _WIN32
  wchar_t w[OS_PATH_MAX];
  if (MultiByteToWideChar(CP_UTF8, 0, path, -1, w, OS_PATH_MAX) == 0)
    return NULL;
  return _wfopen(w, L"rb");
#else
  return fopen(path, "rb");
#endif
}

static media_status b_open(const char *path, void **source,
                           media_info *info) {
  builtin *b = ui_mem_calloc(1, sizeof *b);
  if (b == NULL)
    return MEDIA_ERR_NOMEM;
  ma_decoder_config c =
      ma_decoder_config_init(ma_format_f32, 2, MEDIA_RATE);
#ifdef _WIN32
  wchar_t w[OS_PATH_MAX];
  ma_result r = MA_INVALID_ARGS;
  if (MultiByteToWideChar(CP_UTF8, 0, path, -1, w, OS_PATH_MAX) != 0)
    r = ma_decoder_init_file_w(w, &c, &b->decoder);
#else
  ma_result r = ma_decoder_init_file(path, &c, &b->decoder);
#endif
  if (r != MA_SUCCESS) {
    ui_mem_free(b);
    return r == MA_OUT_OF_MEMORY ? MEDIA_ERR_NOMEM : MEDIA_ERR_FORMAT;
  }
  ma_uint64 frames = 0;
  if (ma_decoder_get_length_in_pcm_frames(&b->decoder, &frames) != MA_SUCCESS)
    frames = 0;
  info->has_audio = 1;
  info->duration = (double)frames / MEDIA_RATE;
  *source = b;
  return MEDIA_OK;
}

static void b_close(void *source) {
  builtin *b = source;
  ma_decoder_uninit(&b->decoder);
  ui_mem_free(b);
}

static int b_audio(void *source, float *out, int max, double *time) {
  builtin *b = source;
  ma_uint64 n = 0;
  ma_decoder_read_pcm_frames(&b->decoder, out, (ma_uint64)max, &n);
  *time = (double)b->at / MEDIA_RATE;
  b->at += n;
  return (int)n;
}

static int b_seek(void *source, double time) {
  builtin *b = source;
  uint64_t at = (uint64_t)(time * MEDIA_RATE);
  if (ma_decoder_seek_to_pcm_frame(&b->decoder, at) != MA_SUCCESS)
    return 0;
  b->at = at;
  return 1;
}

const media_source_ops *media_builtin_for(const char *path) {
  static const media_source_ops ops = {
      .open = b_open, .close = b_close, .audio = b_audio, .seek = b_seek};
  FILE *f = open_file(path);
  if (f == NULL)
    return NULL;
  unsigned char h[12] = {0};
  size_t n = fread(h, 1, sizeof h, f);
  fclose(f);
  int wav = n == 12 && memcmp(h, "RIFF", 4) == 0 && memcmp(h + 8, "WAVE", 4) == 0;
  int flac = memcmp(h, "fLaC", 4) == 0;
  /* a tag, or the start of a layer III frame */
  int mp3 = memcmp(h, "ID3", 3) == 0 ||
            (h[0] == 0xFF && (h[1] & 0xE6) == 0xE2);
  return wav || flac || mp3 ? &ops : NULL;
}
