/*
 * miniaudio_impl.c - miniaudio, compiled alone so its own warnings stay out
 * of the project's build. Devices and the WAV, FLAC and MP3 decoders; the
 * sound systems (WASAPI, PulseAudio, ALSA, ...) are loaded at run time.
 */
#include "ui_mem.h"
#define MA_MALLOC(size) ui_mem_malloc(size)
#define MA_REALLOC(ptr, size) ui_mem_realloc(ptr, size)
#define MA_FREE(ptr) ui_mem_free(ptr)

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#define MINIAUDIO_IMPLEMENTATION
#include "media_miniaudio.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif
