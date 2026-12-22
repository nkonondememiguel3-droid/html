/*
 * watch_win32.c - ReadDirectoryChangesW with an overlapped read.
 */
#include "ui_mem.h"
#include "watch_internal.h"

#include <stdlib.h>
#include <string.h>

#define BUF_SIZE (64 * 1024)

typedef struct win_watch {
  HANDLE dir, stop, io_event;
  OVERLAPPED ov;
  DWORD *buf; /* DWORD-aligned, as ReadDirectoryChangesW needs */
} win_watch;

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

static int start_read(win_watch *w) {
  memset(&w->ov, 0, sizeof w->ov);
  w->ov.hEvent = w->io_event;
  return ReadDirectoryChangesW(
             w->dir, w->buf, BUF_SIZE, TRUE,
             FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                 FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE,
             NULL, &w->ov, NULL) != 0;
}

static void collect(watch *base, DWORD bytes) {
  win_watch *w = base->os;
  if (bytes == 0) { /* the system buffer overflowed: changes were lost */
    watch_add(&base->pending, "*", 0);
    return;
  }
  const unsigned char *p = (const unsigned char *)w->buf;
  for (;;) {
    const FILE_NOTIFY_INFORMATION *fi = (const FILE_NOTIFY_INFORMATION *)p;
    if (fi->Action != FILE_ACTION_RENAMED_OLD_NAME) {
      char *name = utf8_from_wide(fi->FileName,
                                  (int)(fi->FileNameLength / sizeof(WCHAR)));
      if (name != NULL)
        watch_add(&base->pending, name, 1);
    }
    if (fi->NextEntryOffset == 0)
      break;
    p += fi->NextEntryOffset;
  }
}

void watch_os_run(watch *base) {
  win_watch *w = base->os;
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
        collect(base, bytes);
      else
        watch_add(&base->pending, "*", 0);
      deadline = GetTickCount64() + base->debounce;
      reading = start_read(w);
    } else if (r == WAIT_TIMEOUT && deadline != 0) {
      deadline = 0;
      if (base->pending.n > 0)
        watch_publish(base);
    } else if (r == WAIT_FAILED) {
      break;
    }
  }
  if (reading) {
    CancelIoEx(w->dir, &w->ov);
    DWORD bytes;
    GetOverlappedResult(w->dir, &w->ov, &bytes, TRUE);
  }
}

void watch_os_stop(watch *base) { SetEvent(((win_watch *)base->os)->stop); }

void watch_os_close(watch *base) {
  win_watch *w = base->os;
  if (w == NULL)
    return;
  if (w->dir != INVALID_HANDLE_VALUE && w->dir != NULL)
    CloseHandle(w->dir);
  if (w->stop != NULL)
    CloseHandle(w->stop);
  if (w->io_event != NULL)
    CloseHandle(w->io_event);
  ui_mem_free(w->buf);
  ui_mem_free(w);
  base->os = NULL;
}

watch_status watch_os_open(watch *base, const char *dir) {
  int wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, dir, -1,
                                 NULL, 0);
  if (wlen <= 0)
    return WATCH_ERR_INVALID_ARG;
  win_watch *w = base->os = ui_mem_calloc(1, sizeof *w);
  wchar_t *wdir = ui_mem_malloc((size_t)wlen * sizeof *wdir);
  if (w == NULL || wdir == NULL) {
    ui_mem_free(wdir);
    return WATCH_ERR_NOMEM;
  }
  MultiByteToWideChar(CP_UTF8, 0, dir, -1, wdir, wlen);
  w->dir = CreateFileW(wdir, FILE_LIST_DIRECTORY,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       NULL, OPEN_EXISTING,
                       FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED,
                       NULL);
  ui_mem_free(wdir);
  if (w->dir == INVALID_HANDLE_VALUE)
    return WATCH_ERR_IO;
  w->buf = ui_mem_malloc(BUF_SIZE);
  w->stop = CreateEventW(NULL, TRUE, FALSE, NULL);
  w->io_event = CreateEventW(NULL, TRUE, FALSE, NULL);
  if (w->buf == NULL || w->stop == NULL || w->io_event == NULL)
    return WATCH_ERR_NOMEM;
  /* Check the folder can be watched before starting the thread. */
  if (!start_read(w))
    return WATCH_ERR_IO;
  CancelIoEx(w->dir, &w->ov);
  DWORD bytes;
  GetOverlappedResult(w->dir, &w->ov, &bytes, TRUE);
  return WATCH_OK;
}
