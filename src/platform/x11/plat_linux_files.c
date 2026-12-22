/*
 * plat_linux_files.c - the desktop's file dialog, asked for over D-Bus from
 * xdg-desktop-portal, which GNOME, KDE and the others implement each with
 * their own; where there is none, zenity or kdialog, which are programs.
 *
 * libdbus is loaded when it is first needed: a program that opens no files
 * does not need it, nor does building this. So the few functions used are
 * declared here; their ABI has been stable since D-Bus 1.0.
 */
#include "plat.h"
#include "plat_internal.h"
#include "ui_mem.h"
#include "ui_os.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>

extern char **environ;

/* How a way of asking ended. */
typedef enum { ASK_NONE /* it is not there */, ASK_DONE } ask;

static int cancelled(const plat_pick_files_desc *d) {
  return d->cancel != NULL && os_atomic_load(d->cancel) != 0;
}

/* --- the portal ------------------------------------------------------------------ */

typedef struct DBusConnection DBusConnection;
typedef struct DBusMessage DBusMessage;
/* both larger than libdbus's own */
typedef union DBusError {
  struct {
    const char *name, *message;
  } s;
  void *room[8];
} DBusError;
typedef union DBusMessageIter {
  void *room[16];
} DBusMessageIter;

enum { BUS_SESSION = 0, T_BYTE = 'y', T_BOOLEAN = 'b', T_STRING = 's',
       T_UINT32 = 'u', T_OBJECT = 'o', T_ARRAY = 'a', T_VARIANT = 'v',
       T_STRUCT = 'r', T_DICT_ENTRY = 'e' };

#define DBUS(X)                                                                \
  X(int, dbus_threads_init_default, (void))                                    \
  X(void, dbus_error_init, (DBusError *))                                      \
  X(void, dbus_error_free, (DBusError *))                                      \
  X(DBusConnection *, dbus_bus_get_private, (int, DBusError *))                \
  X(const char *, dbus_bus_get_unique_name, (DBusConnection *))                \
  X(void, dbus_bus_add_match, (DBusConnection *, const char *, DBusError *))   \
  X(void, dbus_connection_set_exit_on_disconnect, (DBusConnection *, uint32_t))\
  X(uint32_t, dbus_connection_read_write, (DBusConnection *, int))             \
  X(DBusMessage *, dbus_connection_pop_message, (DBusConnection *))            \
  X(DBusMessage *, dbus_connection_send_with_reply_and_block,                  \
    (DBusConnection *, DBusMessage *, int, DBusError *))                       \
  X(uint32_t, dbus_connection_send,                                            \
    (DBusConnection *, DBusMessage *, uint32_t *))                             \
  X(void, dbus_connection_flush, (DBusConnection *))                           \
  X(void, dbus_connection_close, (DBusConnection *))                           \
  X(void, dbus_connection_unref, (DBusConnection *))                           \
  X(DBusMessage *, dbus_message_new_method_call,                               \
    (const char *, const char *, const char *, const char *))                  \
  X(void, dbus_message_unref, (DBusMessage *))                                 \
  X(uint32_t, dbus_message_is_signal,                                          \
    (DBusMessage *, const char *, const char *))                               \
  X(const char *, dbus_message_get_path, (DBusMessage *))                      \
  X(void, dbus_message_iter_init_append, (DBusMessage *, DBusMessageIter *))   \
  X(uint32_t, dbus_message_iter_append_basic,                                  \
    (DBusMessageIter *, int, const void *))                                    \
  X(uint32_t, dbus_message_iter_open_container,                                \
    (DBusMessageIter *, int, const char *, DBusMessageIter *))                 \
  X(uint32_t, dbus_message_iter_close_container,                               \
    (DBusMessageIter *, DBusMessageIter *))                                    \
  X(uint32_t, dbus_message_iter_init, (DBusMessage *, DBusMessageIter *))      \
  X(uint32_t, dbus_message_iter_next, (DBusMessageIter *))                     \
  X(int, dbus_message_iter_get_arg_type, (DBusMessageIter *))                  \
  X(void, dbus_message_iter_recurse, (DBusMessageIter *, DBusMessageIter *))   \
  X(void, dbus_message_iter_get_basic, (DBusMessageIter *, void *))

typedef struct dbus {
#define X(type, name, args) type(*name) args;
  DBUS(X)
#undef X
} dbus;

static int load_dbus(dbus *d) {
  void *lib = dlopen("libdbus-1.so.3", RTLD_NOW | RTLD_LOCAL);
  if (lib == NULL)
    return 0;
#define X(type, name, args)                                                    \
  {                                                                            \
    void *p = dlsym(lib, #name);                                               \
    if (p == NULL)                                                             \
      return 0;                                                                \
    memcpy(&d->name, &p, sizeof p);                                            \
  }
  DBUS(X)
#undef X
  return 1;
}

#define PORTAL "org.freedesktop.portal.Desktop"
#define PORTAL_PATH "/org/freedesktop/portal/desktop"

static void put(const dbus *b, DBusMessageIter *it, int type, const void *v) {
  b->dbus_message_iter_append_basic(it, type, v);
}

/* One entry of an a{sv}, up to its value: close with end_option. */
static void begin_option(const dbus *b, DBusMessageIter *dict, const char *key,
                         const char *type, DBusMessageIter *entry,
                         DBusMessageIter *value) {
  b->dbus_message_iter_open_container(dict, T_DICT_ENTRY, NULL, entry);
  put(b, entry, T_STRING, &key);
  b->dbus_message_iter_open_container(entry, T_VARIANT, type, value);
}

static void end_option(const dbus *b, DBusMessageIter *dict,
                       DBusMessageIter *entry, DBusMessageIter *value) {
  b->dbus_message_iter_close_container(entry, value);
  b->dbus_message_iter_close_container(dict, entry);
}

/* "*.mp3;*.ogg" one at a time; NULL after the last. */
static const char *next_pattern(const char *s, char *out, size_t cap) {
  while (*s == ';')
    ++s;
  size_t n = strcspn(s, ";");
  if (n == 0 || n >= cap)
    return NULL;
  memcpy(out, s, n);
  out[n] = '\0';
  return s + n;
}

/* The system tells "*.mp3" from "*.MP3"; nobody means to. */
static void any_case(const char *glob, char *out, size_t cap) {
  size_t o = 0;
  for (; *glob && o + 5 < cap; ++glob) {
    char low = *glob >= 'A' && *glob <= 'Z' ? (char)(*glob + 32) : *glob;
    if (low >= 'a' && low <= 'z')
      o += (size_t)snprintf(out + o, cap - o, "[%c%c]", low, low - 32);
    else
      out[o++] = *glob;
  }
  out[o] = '\0';
}

static void put_filters(const dbus *b, DBusMessageIter *dict,
                        const plat_pick_files_desc *d) {
  DBusMessageIter entry, value, all, one, globs, glob;
  if (d->filter_count == 0)
    return;
  begin_option(b, dict, "filters", "a(sa(us))", &entry, &value);
  b->dbus_message_iter_open_container(&value, T_ARRAY, "(sa(us))", &all);
  for (int i = 0; i < d->filter_count; ++i) {
    b->dbus_message_iter_open_container(&all, T_STRUCT, NULL, &one);
    put(b, &one, T_STRING, &d->filters[i].name);
    b->dbus_message_iter_open_container(&one, T_ARRAY, "(us)", &globs);
    char pattern[64], wide[300];
    const char *s = d->filters[i].patterns;
    while ((s = next_pattern(s, pattern, sizeof pattern)) != NULL) {
      uint32_t is_glob = 0;
      const char *g = wide;
      any_case(pattern, wide, sizeof wide);
      b->dbus_message_iter_open_container(&globs, T_STRUCT, NULL, &glob);
      put(b, &glob, T_UINT32, &is_glob);
      put(b, &glob, T_STRING, &g);
      b->dbus_message_iter_close_container(&globs, &glob);
    }
    b->dbus_message_iter_close_container(&one, &globs);
    b->dbus_message_iter_close_container(&all, &one);
  }
  b->dbus_message_iter_close_container(&value, &all);
  end_option(b, dict, &entry, &value);
}

static DBusMessage *open_request(const dbus *b,
                                 const plat_pick_files_desc *d,
                                 const char *token) {
  DBusMessage *m = b->dbus_message_new_method_call(
      PORTAL, PORTAL_PATH, "org.freedesktop.portal.FileChooser", "OpenFile");
  if (m == NULL)
    return NULL;
  char parent[32] = "";
  if (d->parent != NULL)
    snprintf(parent, sizeof parent, "x11:%lx",
             (unsigned long)(uintptr_t)d->parent);
  const char *p = parent, *title = d->title != NULL ? d->title : "";
  uint32_t many = d->multiple != 0;
  DBusMessageIter args, dict, entry, value, bytes;
  b->dbus_message_iter_init_append(m, &args);
  put(b, &args, T_STRING, &p);
  put(b, &args, T_STRING, &title);
  b->dbus_message_iter_open_container(&args, T_ARRAY, "{sv}", &dict);
  begin_option(b, &dict, "handle_token", "s", &entry, &value);
  put(b, &value, T_STRING, &token);
  end_option(b, &dict, &entry, &value);
  begin_option(b, &dict, "multiple", "b", &entry, &value);
  put(b, &value, T_BOOLEAN, &many);
  end_option(b, &dict, &entry, &value);
  if (d->folder != NULL) { /* bytes, ended by a zero */
    begin_option(b, &dict, "current_folder", "ay", &entry, &value);
    b->dbus_message_iter_open_container(&value, T_ARRAY, "y", &bytes);
    for (size_t i = 0; i <= strlen(d->folder); ++i)
      put(b, &bytes, T_BYTE, &d->folder[i]);
    b->dbus_message_iter_close_container(&value, &bytes);
    end_option(b, &dict, &entry, &value);
  }
  put_filters(b, &dict, d);
  b->dbus_message_iter_close_container(&args, &dict);
  return m;
}

static int hex(char c) {
  return c >= '0' && c <= '9'   ? c - '0'
         : c >= 'a' && c <= 'f' ? c - 'a' + 10
         : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                : -1;
}

/* file:///a%20b -> /a b */
static void add_uri(plat_path_list *l, const char *uri) {
  char path[OS_PATH_MAX];
  size_t n = 0;
  if (strncmp(uri, "file://", 7) != 0)
    return;
  uri = strchr(uri + 7, '/'); /* past a host name, which is this one's */
  for (; uri != NULL && *uri && n + 1 < sizeof path; ++uri) {
    if (*uri == '%' && hex(uri[1]) >= 0 && hex(uri[2]) >= 0) {
      path[n++] = (char)(hex(uri[1]) * 16 + hex(uri[2]));
      uri += 2;
    } else {
      path[n++] = *uri;
    }
  }
  plat_paths_add(l, path, n);
}

/* Response(u, a{sv}): 0 and "uris", or what is not a choice. */
static void read_response(const dbus *b, DBusMessage *m, plat_path_list *l) {
  DBusMessageIter args, dict, entry, value, uris;
  uint32_t code = 1;
  if (!b->dbus_message_iter_init(m, &args) ||
      b->dbus_message_iter_get_arg_type(&args) != T_UINT32)
    return;
  b->dbus_message_iter_get_basic(&args, &code);
  if (code != 0 || !b->dbus_message_iter_next(&args) ||
      b->dbus_message_iter_get_arg_type(&args) != T_ARRAY)
    return;
  b->dbus_message_iter_recurse(&args, &dict);
  for (; b->dbus_message_iter_get_arg_type(&dict) == T_DICT_ENTRY;
       b->dbus_message_iter_next(&dict)) {
    const char *key = "";
    b->dbus_message_iter_recurse(&dict, &entry);
    b->dbus_message_iter_get_basic(&entry, &key);
    if (strcmp(key, "uris") != 0 || !b->dbus_message_iter_next(&entry))
      continue;
    b->dbus_message_iter_recurse(&entry, &value);
    if (b->dbus_message_iter_get_arg_type(&value) != T_ARRAY)
      continue;
    b->dbus_message_iter_recurse(&value, &uris);
    for (; b->dbus_message_iter_get_arg_type(&uris) == T_STRING;
         b->dbus_message_iter_next(&uris)) {
      const char *uri = "";
      b->dbus_message_iter_get_basic(&uris, &uri);
      add_uri(l, uri);
    }
  }
}

static ask ask_portal(const plat_pick_files_desc *d, plat_path_list *l) {
  dbus lib, *b = &lib;
  if (!load_dbus(b))
    return ASK_NONE;
  b->dbus_threads_init_default();
  DBusError err;
  b->dbus_error_init(&err);
  DBusConnection *c = b->dbus_bus_get_private(BUS_SESSION, &err);
  b->dbus_error_free(&err);
  if (c == NULL)
    return ASK_NONE;
  b->dbus_connection_set_exit_on_disconnect(c, 0);
  b->dbus_bus_add_match(c,
                        "type='signal',sender='" PORTAL "',"
                        "interface='org.freedesktop.portal.Request',"
                        "member='Response'",
                        &err);
  b->dbus_error_free(&err);

  static volatile long serial;
  char token[64], handle[256];
  snprintf(token, sizeof token, "htmlui_%ld_%ld", (long)getpid(),
           os_atomic_add(&serial, 1));
  ask how = ASK_NONE;
  DBusMessage *m = open_request(b, d, token), *reply = NULL;
  if (m != NULL) {
    b->dbus_error_init(&err);
    reply = b->dbus_connection_send_with_reply_and_block(c, m, 20000, &err);
    b->dbus_error_free(&err);
    b->dbus_message_unref(m);
  }
  DBusMessageIter it;
  if (reply != NULL && b->dbus_message_iter_init(reply, &it) &&
      b->dbus_message_iter_get_arg_type(&it) == T_OBJECT) {
    const char *h = "";
    b->dbus_message_iter_get_basic(&it, &h);
    snprintf(handle, sizeof handle, "%s", h);
    how = ASK_DONE;
  }
  if (reply != NULL)
    b->dbus_message_unref(reply);

  /* the answer is a signal, which may be there already */
  for (int open = how == ASK_DONE; open;) {
    while (open && (m = b->dbus_connection_pop_message(c)) != NULL) {
      const char *path = b->dbus_message_get_path(m);
      if (b->dbus_message_is_signal(m, "org.freedesktop.portal.Request",
                                    "Response") &&
          path != NULL && strcmp(path, handle) == 0) {
        read_response(b, m, l);
        open = 0;
      }
      b->dbus_message_unref(m);
    }
    if (open && cancelled(d)) {
      m = b->dbus_message_new_method_call(
          PORTAL, handle, "org.freedesktop.portal.Request", "Close");
      if (m != NULL) {
        b->dbus_connection_send(c, m, NULL);
        b->dbus_connection_flush(c);
        b->dbus_message_unref(m);
      }
      open = 0;
    }
    if (open && !b->dbus_connection_read_write(c, 100))
      open = 0; /* the connection is gone */
  }
  b->dbus_connection_close(c);
  b->dbus_connection_unref(c);
  return how;
}

/* --- programs --------------------------------------------------------------------- */

/* Runs a program that prints the chosen paths, one per line. */
static ask ask_program(const plat_pick_files_desc *d, char *const argv[],
                       plat_path_list *l) {
  int fd[2];
  if (pipe2(fd, O_CLOEXEC) != 0)
    return ASK_NONE;
  posix_spawn_file_actions_t act;
  posix_spawn_file_actions_init(&act);
  posix_spawn_file_actions_adddup2(&act, fd[1], 1);
  pid_t pid;
  int started = posix_spawnp(&pid, argv[0], &act, NULL, argv, environ) == 0;
  posix_spawn_file_actions_destroy(&act);
  close(fd[1]);
  char *text = NULL;
  size_t n = 0, cap = 0;
  while (started) {
    struct pollfd p = {fd[0], POLLIN, 0};
    int r = poll(&p, 1, 100);
    if (cancelled(d)) {
      kill(pid, SIGTERM);
      break;
    }
    if (r <= 0)
      continue;
    if (cap - n < 4096) {
      char *t = ui_mem_realloc(text, cap + 16384);
      if (t == NULL) {
        l->nomem = 1;
        kill(pid, SIGTERM);
        break;
      }
      text = t;
      cap += 16384;
    }
    ssize_t got = read(fd[0], text + n, cap - n);
    if (got < 0 && errno == EINTR)
      continue;
    if (got <= 0)
      break;
    n += (size_t)got;
  }
  close(fd[0]);
  int status = 0;
  while (started && waitpid(pid, &status, 0) < 0 && errno == EINTR) {
  }
  if (started && WIFEXITED(status) && WEXITSTATUS(status) == 0)
    for (size_t i = 0; i < n;) {
      const char *end = memchr(text + i, '\n', n - i);
      size_t len = end != NULL ? (size_t)(end - (text + i)) : n - i;
      if (text[i] == '/')
        plat_paths_add(l, text + i, len);
      i += len + 1;
    }
  ui_mem_free(text);
  /* 127: a shell's or libc's word for a program that is not there */
  return started && !(WIFEXITED(status) && WEXITSTATUS(status) == 127)
             ? ASK_DONE
             : ASK_NONE;
}

/* "Name | *.a *.b" for zenity, "Name (*.a *.b)" for kdialog. */
static void filter_text(const plat_file_filter *f, int zenity, char *out,
                        size_t cap) {
  size_t o = (size_t)snprintf(out, cap, zenity ? "%s |" : "%s (", f->name);
  char pattern[64], wide[300];
  const char *s = f->patterns;
  while (o < cap && (s = next_pattern(s, pattern, sizeof pattern)) != NULL) {
    any_case(pattern, wide, sizeof wide);
    o += (size_t)snprintf(out + o, cap - o, " %s", wide);
  }
  if (!zenity && o < cap)
    snprintf(out + o, cap - o, ")");
}

enum { MAX_FILTERS = 8, FILTER_TEXT = 4096 };

static ask ask_zenity(const plat_pick_files_desc *d, plat_path_list *l) {
  char title[256], folder[OS_PATH_MAX + 16];
  char(*filter)[FILTER_TEXT] = ui_mem_malloc(MAX_FILTERS * sizeof *filter);
  char *argv[8 + MAX_FILTERS];
  int n = 0;
  if (filter == NULL)
    return ASK_NONE;
  argv[n++] = "zenity";
  argv[n++] = "--file-selection";
  argv[n++] = "--separator=\n";
  if (d->multiple)
    argv[n++] = "--multiple";
  if (d->title != NULL) {
    snprintf(title, sizeof title, "--title=%s", d->title);
    argv[n++] = title;
  }
  if (d->folder != NULL) {
    snprintf(folder, sizeof folder, "--filename=%s/", d->folder);
    argv[n++] = folder;
  }
  for (int i = 0; i < d->filter_count && i < MAX_FILTERS; ++i) {
    size_t at = (size_t)snprintf(filter[i], FILTER_TEXT, "--file-filter=");
    filter_text(&d->filters[i], 1, filter[i] + at, FILTER_TEXT - at);
    argv[n++] = filter[i];
  }
  argv[n] = NULL;
  ask r = ask_program(d, argv, l);
  ui_mem_free(filter);
  return r;
}

static ask ask_kdialog(const plat_pick_files_desc *d, plat_path_list *l) {
  char title[256];
  char *filter = ui_mem_malloc(MAX_FILTERS * FILTER_TEXT);
  char *argv[10];
  int n = 0;
  size_t o = 0;
  if (filter == NULL)
    return ASK_NONE;
  argv[n++] = "kdialog";
  if (d->title != NULL) {
    snprintf(title, sizeof title, "%s", d->title);
    argv[n++] = "--title";
    argv[n++] = title;
  }
  if (d->multiple) {
    argv[n++] = "--multiple";
    argv[n++] = "--separate-output";
  }
  argv[n++] = "--getopenfilename";
  argv[n++] = (char *)(uintptr_t)(d->folder != NULL ? d->folder : ".");
  filter[0] = '\0';
  for (int i = 0; i < d->filter_count && i < MAX_FILTERS; ++i) {
    if (i > 0)
      filter[o++] = '\n';
    filter_text(&d->filters[i], 0, filter + o, FILTER_TEXT);
    o += strlen(filter + o);
  }
  if (d->filter_count > 0)
    argv[n++] = filter;
  argv[n] = NULL;
  ask r = ask_program(d, argv, l);
  ui_mem_free(filter);
  return r;
}

plat_status plat_pick_files(const plat_pick_files_desc *d, char ***paths,
                            size_t *count) {
  if (paths != NULL)
    *paths = NULL;
  if (count != NULL)
    *count = 0;
  if (d == NULL || paths == NULL || count == NULL)
    return PLAT_ERR_INVALID_ARG;
  plat_path_list l;
  memset(&l, 0, sizeof l);
  if (ask_portal(d, &l) == ASK_NONE && ask_zenity(d, &l) == ASK_NONE &&
      ask_kdialog(d, &l) == ASK_NONE)
    return PLAT_ERR_OS;
  return plat_paths_finish(&l, paths, count);
}
