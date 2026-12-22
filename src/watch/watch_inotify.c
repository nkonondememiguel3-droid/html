/*
 * watch_inotify.c - inotify on Linux.
 *
 * inotify watches single folders, so the tree is walked once and folders
 * that appear later are added as they come. Files already in a new folder
 * are reported too: they may have been written before its watch existed.
 */
#include "ui_mem.h"
#include "watch_internal.h"

#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>

#define MASK                                                                   \
  (IN_CREATE | IN_MODIFY | IN_CLOSE_WRITE | IN_DELETE | IN_MOVED_FROM |        \
   IN_MOVED_TO | IN_ONLYDIR | IN_EXCL_UNLINK)

typedef struct folder {
  int wd;
  char *rel; /* "" for the root, else "css/" */
} folder;

typedef struct ino_watch {
  int fd, stop;
  char *root;
  folder *f;
  size_t n, cap;
} ino_watch;

static char *join(const char *a, const char *b, const char *c) {
  size_t la = strlen(a), lb = strlen(b), lc = strlen(c);
  char *s = ui_mem_malloc(la + lb + lc + 1);
  if (s != NULL) {
    memcpy(s, a, la);
    memcpy(s + la, b, lb);
    memcpy(s + la + lb, c, lc + 1);
  }
  return s;
}

static void forget(ino_watch *w, size_t i) {
  ui_mem_free(w->f[i].rel);
  w->f[i] = w->f[--w->n];
}

/* Watches root/rel (rel: "" or "css/", taken over) and its subfolders;
 * `seen` receives the files found on the way unless NULL. Returns 0 if
 * the folder itself cannot be watched. */
static int add_tree(ino_watch *w, char *rel, names *seen) {
  char *path = rel != NULL ? join(w->root, "/", rel) : NULL;
  int wd = path != NULL ? inotify_add_watch(w->fd, path, MASK) : -1;
  if (wd >= 0) {
    /* a folder moved within the tree keeps its descriptor */
    for (size_t i = 0; i < w->n; ++i)
      if (w->f[i].wd == wd)
        forget(w, i--);
    if (w->n == w->cap) {
      size_t cap = w->cap ? w->cap * 2 : 16;
      folder *f = ui_mem_realloc(w->f, cap * sizeof *f);
      if (f != NULL) {
        w->f = f;
        w->cap = cap;
      }
    }
  }
  if (wd < 0 || w->n == w->cap) {
    if (wd >= 0)
      inotify_rm_watch(w->fd, wd);
    ui_mem_free(path);
    ui_mem_free(rel);
    return 0;
  }
  w->f[w->n].wd = wd;
  w->f[w->n++].rel = rel;
  /* rel may be freed by the recursion (a folder moved meanwhile) */
  rel = ui_mem_strdup(rel);
  DIR *d = rel != NULL ? opendir(path) : NULL;
  struct dirent *e;
  while (d != NULL && (e = readdir(d)) != NULL) {
    if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
      continue;
    char *child = join(path, "/", e->d_name);
    struct stat st;
    if (child != NULL && lstat(child, &st) == 0) { /* links: not followed */
      if (S_ISDIR(st.st_mode)) {
        add_tree(w, join(rel, e->d_name, "/"), seen);
      } else if (seen != NULL) {
        char *name = join(rel, e->d_name, "");
        if (name != NULL)
          watch_add(seen, name, 1);
      }
    }
    ui_mem_free(child);
  }
  if (d != NULL)
    closedir(d);
  ui_mem_free(rel);
  ui_mem_free(path);
  return 1;
}

/* The folder rel ("css/") left: its watches would report stale paths. */
static void remove_tree(ino_watch *w, const char *rel) {
  size_t len = strlen(rel);
  for (size_t i = 0; i < w->n; ++i)
    if (strncmp(w->f[i].rel, rel, len) == 0) {
      inotify_rm_watch(w->fd, w->f[i].wd);
      forget(w, i--);
    }
}

static void on_event(watch *base, const struct inotify_event *e) {
  ino_watch *w = base->os;
  if (e->mask & IN_Q_OVERFLOW) { /* changes were lost, new folders too */
    watch_add(&base->pending, "*", 0);
    add_tree(w, ui_mem_strdup(""), NULL);
    return;
  }
  size_t i = 0;
  while (i < w->n && w->f[i].wd != e->wd)
    ++i;
  if (i == w->n)
    return;
  if (e->mask & IN_IGNORED) { /* the folder was deleted */
    forget(w, i);
    return;
  }
  if (e->len == 0)
    return;
  if (e->mask & IN_ISDIR) {
    char *rel = join(w->f[i].rel, e->name, "/");
    if (rel != NULL && (e->mask & IN_MOVED_FROM))
      remove_tree(w, rel);
    if (rel != NULL && (e->mask & (IN_CREATE | IN_MOVED_TO)))
      add_tree(w, rel, &base->pending); /* takes rel */
    else
      ui_mem_free(rel);
    /* a removed or changed folder: find its entry again below */
    for (i = 0; i < w->n && w->f[i].wd != e->wd;)
      ++i;
    if (i == w->n)
      return;
  }
  if (e->mask & IN_MOVED_FROM)
    return; /* a rename is reported by its new name */
  char *name = join(w->f[i].rel, e->name, "");
  if (name != NULL)
    watch_add(&base->pending, name, 1);
}

void watch_os_run(watch *base) {
  ino_watch *w = base->os;
  uint64_t deadline = 0; /* 0: nothing pending */
  struct pollfd fds[2] = {{w->stop, POLLIN, 0}, {w->fd, POLLIN, 0}};
  _Alignas(struct inotify_event) char buf[16 * 1024];
  for (;;) {
    int timeout = -1;
    if (deadline != 0) {
      uint64_t now = os_ticks_ms();
      timeout = now >= deadline ? 0 : (int)(deadline - now);
    }
    int r = poll(fds, 2, timeout);
    if (r < 0) {
      if (errno == EINTR)
        continue;
      break;
    }
    if (fds[0].revents != 0)
      break; /* stop */
    if (fds[1].revents != 0) {
      ssize_t n = read(w->fd, buf, sizeof buf);
      if (n <= 0) {
        if (n < 0 && (errno == EINTR || errno == EAGAIN))
          continue;
        break;
      }
      for (char *p = buf; p < buf + n;) {
        const struct inotify_event *e = (const struct inotify_event *)(void *)p;
        on_event(base, e);
        p += sizeof *e + e->len;
      }
      if (base->pending.n > 0)
        deadline = os_ticks_ms() + base->debounce;
    } else if (r == 0 && deadline != 0) {
      deadline = 0;
      watch_publish(base);
    }
  }
}

void watch_os_stop(watch *base) {
  uint64_t one = 1;
  /* cannot fail: the counter is far from full */
  if (write(((ino_watch *)base->os)->stop, &one, sizeof one) < 0) {
  }
}

void watch_os_close(watch *base) {
  ino_watch *w = base->os;
  if (w == NULL)
    return;
  if (w->fd >= 0)
    close(w->fd); /* and every watch with it */
  if (w->stop >= 0)
    close(w->stop);
  while (w->n > 0)
    forget(w, w->n - 1);
  ui_mem_free(w->f);
  ui_mem_free(w->root);
  ui_mem_free(w);
  base->os = NULL;
}

watch_status watch_os_open(watch *base, const char *dir) {
  ino_watch *w = base->os = ui_mem_calloc(1, sizeof *w);
  if (w == NULL)
    return WATCH_ERR_NOMEM;
  w->fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
  w->stop = eventfd(0, EFD_CLOEXEC);
  w->root = ui_mem_strdup(dir);
  if (w->fd < 0 || w->stop < 0)
    return WATCH_ERR_IO;
  if (w->root == NULL)
    return WATCH_ERR_NOMEM;
  return add_tree(w, ui_mem_strdup(""), NULL) ? WATCH_OK : WATCH_ERR_IO;
}
