/*
 * media_load.c - finds FFmpeg's shared libraries on the system. They stay
 * loaded until the program ends.
 */
#include "media_source.h"
#include "ui_os.h"

#ifndef _WIN32
#include <dlfcn.h>
#endif

enum { NLIBS = 5 };

static const struct ffmpeg_version {
  int major;
  int lib[NLIBS]; /* avutil, swresample, swscale, avcodec, avformat */
  const media_source_ops *(*bind)(media_symbol_fn, void *);
} k_versions[] = {{8, {60, 6, 9, 62, 62}, media_ffmpeg8},
                  {7, {59, 5, 8, 61, 61}, media_ffmpeg7},
                  {6, {58, 4, 7, 60, 60}, media_ffmpeg6}};
/* in this order, each needs those before it */
static const char *const k_names[NLIBS] = {"avutil", "swresample", "swscale",
                                           "avcodec", "avformat"};

static os_lock g_lock;
static int g_tried;
static int g_major;
static const media_source_ops *g_ops;

#ifdef _WIN32
static void *open_lib(const char *name, int version) {
  char file[64];
  snprintf(file, sizeof file, "%s-%d.dll", name, version);
  return (void *)LoadLibraryA(file);
}
static void close_lib(void *lib) { FreeLibrary((HMODULE)lib); }
static media_fn find_in(void *lib, const char *name) {
  return (media_fn)(void *)GetProcAddress((HMODULE)lib, name);
}
#else
static void *open_lib(const char *name, int version) {
  char file[64];
  snprintf(file, sizeof file, "lib%s.so.%d", name, version);
  return dlopen(file, RTLD_NOW | RTLD_LOCAL);
}
static void close_lib(void *lib) { dlclose(lib); }
static media_fn find_in(void *lib, const char *name) {
  media_fn fn = NULL;
  void *p = dlsym(lib, name);
  memcpy(&fn, &p, sizeof fn); /* ISO C has no cast for this */
  return fn;
}
#endif

static media_fn find(void *libs, const char *name) {
  void **lib = libs;
  media_fn fn = NULL;
  for (int i = 0; i < NLIBS && fn == NULL; ++i)
    fn = find_in(lib[i], name);
  return fn;
}

static const media_source_ops *load(const struct ffmpeg_version *v) {
  void *lib[NLIBS];
  int n = 0;
  while (n < NLIBS && (lib[n] = open_lib(k_names[n], v->lib[n])) != NULL)
    ++n;
  const media_source_ops *ops = n == NLIBS ? v->bind(find, lib) : NULL;
  if (ops == NULL)
    while (n > 0)
      close_lib(lib[--n]);
  return ops;
}

const media_source_ops *media_ffmpeg(void) {
  os_lock_acquire(&g_lock);
  for (size_t i = 0; !g_tried && g_ops == NULL &&
                     i < sizeof k_versions / sizeof k_versions[0]; ++i) {
    g_ops = load(&k_versions[i]);
    if (g_ops != NULL)
      g_major = k_versions[i].major;
  }
  g_tried = 1;
  os_lock_release(&g_lock);
  return g_ops;
}

int media_ffmpeg_version(void) { return media_ffmpeg() != NULL ? g_major : 0; }
