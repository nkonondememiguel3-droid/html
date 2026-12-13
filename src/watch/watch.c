/*
 * watch.c - ReadDirectoryChangesW on a thread of its own, with debounce.
 *
 * The thread issues an overlapped read and waits for it, for the stop
 * event, or for the debounce deadline. Changed names go into `pending`;
 * when no change has arrived for the debounce delay, pending moves to
 * `ready` and the callback runs. watch_take swaps `ready` out under the
 * lock, so the UI thread never waits on the file system.
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "ui_mem.h"
#include "watch.h"

#include <windows.h>

#include <stdlib.h>
#include <string.h>

#define BUF_SIZE (64 * 1024)

typedef struct names {
  char **v;
  size_t n, cap;
} names;

struct watch {
  HANDLE dir, thread, stop, io_event;
  OVERLAPPED ov;
  DWORD debounce;
  watch_notify_fn notify;
  void *userdata;
  SRWLOCK lock;
  names pending; /* watcher thread only */
  names ready;   /* under lock */
  names taken;   /* the caller's, from the last watch_take */
  DWORD *buf;    /* DWORD-aligned, as ReadDirectoryChangesW needs */
};

static void names_clear(names *s) {
  for (size_t i = 0; i < s->n; ++i)
    ui_mem_free(s->v[i]);
  s->n = 0;
}

static void names_free(names *s) {
  names_clear(s);
  ui_mem_free(s->v);
  memset(s, 0, sizeof *s);
}

/* Adds a copy of `name` unless present; takes ownership when `own`. */
static void names_add(names *s, char *name, int own) {
  for (size_t i = 0; i < s->n; ++i)
    if (strcmp(s->v[i], name) == 0) {
      if (own)
        ui_mem_free(name);
      return;
    }
  if (s->n == s->cap) {
    size_t cap = s->cap ? s->cap * 2 : 16;
    char **v = ui_mem_realloc(s->v, cap * sizeof *v);
    if (v == NULL) {
      if (own)
        ui_mem_free(name);
      return; /* dropped: a later change will report it again */
    }
    s->v = v;
    s->cap = cap;
  }
  if (!own) {
    size_t len = strlen(name) + 1;
    char *copy = ui_mem_malloc(len);
    if (copy == NULL)
      return;
    memcpy(copy, name, len);
    name = copy;
  }
  s->v[s->n++] = name;
}

static char *utf8_from_wide(const wchar_t *w, int wlen) {
  int n = WideCharToMultiByte(CP_UTF8, 0, w, wlen, NULL, 0, NULL, NULL);
  char *s = n >= 0 ? ui_mem_malloc((size_t)n + 1) : NULL;
  if (s == NULL)
    return NULL;
  WideCharToMultiByte(CP_UTF8, 0, w, wlen, s, n, NULL, NULL);
  s[n] = '\0';
  for (char *p = s; *p; ++p)
    if (*p == '\\')
      *p = '/';
  return s;
}

static int start_read(watch *w) {
  memset(&w->ov, 0, sizeof w->ov);
  w->ov.hEvent = w->io_event;
  return ReadDirectoryChangesW(
             w->dir, w->buf, BUF_SIZE, TRUE,
             FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                 FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE,
             NULL, &w->ov, NULL) != 0;
}

static void collect(watch *w, DWORD bytes) {
  if (bytes == 0) { /* the system buffer overflowed: changes were lost */
    names_add(&w->pending, "*", 0);
    return;
  }
  const unsigned char *p = (const unsigned char *)w->buf;
  for (;;) {
    const FILE_NOTIFY_INFORMATION *fi = (const FILE_NOTIFY_INFORMATION *)p;
    if (fi->Action != FILE_ACTION_RENAMED_OLD_NAME) {
      char *name = utf8_from_wide(fi->FileName,
                                  (int)(fi->FileNameLength / sizeof(WCHAR)));
      if (name != NULL)
        names_add(&w->pending, name, 1);
    }
    if (fi->NextEntryOffset == 0)
      break;
    p += fi->NextEntryOffset;
  }
}

static void publish(watch *w) {
  AcquireSRWLockExclusive(&w->lock);
  for (size_t i = 0; i < w->pending.n; ++i)
    names_add(&w->ready, w->pending.v[i], 1);
  w->pending.n = 0; /* ownership moved (or freed) */
  ReleaseSRWLockExclusive(&w->lock);
  if (w->notify != NULL)
    w->notify(w->userdata);
}

static DWORD WINAPI watch_thread(LPVOID arg) {
  watch *w = arg;
  int reading = start_read(w);
  ULONGLONG deadline = 0; /* 0: nothing pending */
  HANDLE handles[2] = {w->stop, w->io_event};
  for (;;) {
    DWORD timeout = INFINITE;
    if (deadline != 0) {
      ULONGLONG now = GetTickCount64();
      timeout = now >= deadline ? 0 : (DWORD)(deadline - now);
    }
    DWORD r = WaitForMultipleObjects(reading ? 2 : 1, handles, FALSE,
                                     timeout);
    if (r == WAIT_OBJECT_0)
      break; /* stop */
    if (r == WAIT_OBJECT_0 + 1) {
      DWORD bytes = 0;
      if (GetOverlappedResult(w->dir, &w->ov, &bytes, FALSE))
        collect(w, bytes);
      else
        names_add(&w->pending, "*", 0);
      deadline = GetTickCount64() + w->debounce;
      reading = start_read(w);
    } else if (r == WAIT_TIMEOUT && deadline != 0) {
      deadline = 0;
      if (w->pending.n > 0)
        publish(w);
    } else if (r == WAIT_FAILED) {
      break;
    }
  }
  if (reading) {
    CancelIoEx(w->dir, &w->ov);
    DWORD bytes;
    GetOverlappedResult(w->dir, &w->ov, &bytes, TRUE);
  }
  return 0;
}

static void destroy(watch *w) {
  if (w->thread != NULL) {
    SetEvent(w->stop);
    WaitForSingleObject(w->thread, INFINITE);
    CloseHandle(w->thread);
  }
  if (w->dir != INVALID_HANDLE_VALUE && w->dir != NULL)
    CloseHandle(w->dir);
  if (w->stop != NULL)
    CloseHandle(w->stop);
  if (w->io_event != NULL)
    CloseHandle(w->io_event);
  names_free(&w->pending);
  names_free(&w->ready);
  names_free(&w->taken);
  ui_mem_free(w->buf);
  ui_mem_free(w);
}

watch_status watch_create(const char *dir, unsigned debounce_ms,
                          watch_notify_fn notify, void *userdata,
                          watch **out) {
  if (out != NULL)
    *out = NULL;
  if (dir == NULL || out == NULL || dir[0] == '\0')
    return WATCH_ERR_INVALID_ARG;
  int wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, dir, -1,
                                 NULL, 0);
  if (wlen <= 0)
    return WATCH_ERR_INVALID_ARG;
  watch *w = ui_mem_calloc(1, sizeof *w);
  wchar_t *wdir = ui_mem_malloc((size_t)wlen * sizeof *wdir);
  if (w == NULL || wdir == NULL) {
    ui_mem_free(w);
    ui_mem_free(wdir);
    return WATCH_ERR_NOMEM;
  }
  MultiByteToWideChar(CP_UTF8, 0, dir, -1, wdir, wlen);
  w->debounce = debounce_ms;
  w->notify = notify;
  w->userdata = userdata;
  InitializeSRWLock(&w->lock);
  w->dir = CreateFileW(wdir, FILE_LIST_DIRECTORY,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       NULL, OPEN_EXISTING,
                       FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED,
                       NULL);
  ui_mem_free(wdir);
  if (w->dir == INVALID_HANDLE_VALUE) {
    destroy(w);
    return WATCH_ERR_IO;
  }
  w->buf = ui_mem_malloc(BUF_SIZE);
  w->stop = CreateEventW(NULL, TRUE, FALSE, NULL);
  w->io_event = CreateEventW(NULL, TRUE, FALSE, NULL);
  if (w->buf == NULL || w->stop == NULL || w->io_event == NULL) {
    destroy(w);
    return WATCH_ERR_NOMEM;
  }
  /* Check the folder can be watched before starting the thread. */
  if (!start_read(w)) {
    destroy(w);
    return WATCH_ERR_IO;
  }
  CancelIoEx(w->dir, &w->ov);
  DWORD bytes;
  GetOverlappedResult(w->dir, &w->ov, &bytes, TRUE);
  w->thread = CreateThread(NULL, 0, watch_thread, w, 0, NULL);
  if (w->thread == NULL) {
    destroy(w);
    return WATCH_ERR_NOMEM;
  }
  *out = w;
  return WATCH_OK;
}

void watch_destroy(watch *w) {
  if (w != NULL)
    destroy(w);
}

size_t watch_take(watch *w, const char *const **paths) {
  if (paths != NULL)
    *paths = NULL;
  if (w == NULL || paths == NULL)
    return 0;
  names_clear(&w->taken);
  AcquireSRWLockExclusive(&w->lock);
  names t = w->taken;
  w->taken = w->ready;
  w->ready = t; /* the emptied array, reused */
  ReleaseSRWLockExclusive(&w->lock);
  *paths = (const char *const *)w->taken.v;
  return w->taken.n;
}

const char *watch_status_str(watch_status s) {
  switch (s) {
  case WATCH_OK:
    return "ok";
  case WATCH_ERR_INVALID_ARG:
    return "invalid argument";
  case WATCH_ERR_NOMEM:
    return "out of memory";
  case WATCH_ERR_IO:
    return "I/O error";
  }
  return "unknown status";
}
