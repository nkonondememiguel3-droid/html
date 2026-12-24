/*
 * os_file.c - files by UTF-8 path (see ui_os.h).
 */
#include "ui_mem.h"
#include "ui_os.h"

/* "/a/b" -> "/a" */
static int cut_name(char *path) {
  char *cut = NULL;
  for (char *c = path; *c; ++c)
    if (*c == '/' || *c == '\\')
      cut = c;
  if (cut == NULL)
    return 0;
  *cut = '\0';
  return 1;
}

static os_find_fn g_find;
static void *g_find_ud;

void os_set_files(os_find_fn find, void *ud) {
  g_find = find;
  g_find_ud = ud;
}

/* 1: it is one of those not on disk, and *st says how it went. */
static int read_inside(const char *path, size_t max, char **data, size_t *len,
                       os_file_status *st) {
  const char *from;
  size_t n;
  if (g_find == NULL || !g_find(g_find_ud, path, &from, &n))
    return 0;
  *st = OS_FILE_ERROR;
  if (n > max)
    return 1;
  char *copy = ui_mem_malloc(n + 1);
  *st = OS_FILE_NOMEM;
  if (copy == NULL)
    return 1;
  memcpy(copy, from, n);
  copy[n] = '\0';
  *data = copy;
  *len = n;
  *st = OS_FILE_OK;
  return 1;
}

#ifdef _WIN32

os_file_status os_read_file(const char *path, size_t max, char **data,
                            size_t *len) {
  os_file_status inside;
  *data = NULL;
  *len = 0;
  if (read_inside(path, max, data, len, &inside))
    return inside;
  int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL,
                              0);
  if (n <= 0)
    return OS_FILE_NOT_FOUND;
  wchar_t *wpath = ui_mem_malloc((size_t)n * sizeof *wpath);
  if (wpath == NULL)
    return OS_FILE_NOMEM;
  MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, n);
  HANDLE h = CreateFileW(wpath, GENERIC_READ,
                         FILE_SHARE_READ | FILE_SHARE_WRITE |
                             FILE_SHARE_DELETE,
                         NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
  DWORD e = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
  ui_mem_free(wpath);
  if (h == INVALID_HANDLE_VALUE)
    return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND
               ? OS_FILE_NOT_FOUND
               : OS_FILE_ERROR;
  LARGE_INTEGER size;
  os_file_status st = OS_FILE_ERROR;
  if (GetFileSizeEx(h, &size) && size.QuadPart >= 0 &&
      (uint64_t)size.QuadPart <= max && size.QuadPart < MAXDWORD) {
    DWORD want = (DWORD)size.QuadPart, got = 0;
    char *buf = ui_mem_malloc((size_t)want + 1);
    if (buf == NULL) {
      st = OS_FILE_NOMEM;
    } else if (ReadFile(h, buf, want, &got, NULL) && got == want) {
      buf[got] = '\0';
      *data = buf;
      *len = got;
      st = OS_FILE_OK;
    } else {
      ui_mem_free(buf);
    }
  }
  CloseHandle(h);
  return st;
}

int os_file_exists(const char *path) {
  const char *data;
  size_t len;
  if (g_find != NULL && g_find(g_find_ud, path, &data, &len))
    return 1;
  wchar_t w[OS_PATH_MAX];
  if (MultiByteToWideChar(CP_UTF8, 0, path, -1, w, OS_PATH_MAX) == 0)
    return 0;
  DWORD a = GetFileAttributesW(w);
  return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

int os_program_folder(char *out, size_t cap) {
  wchar_t w[OS_PATH_MAX];
  DWORD n = GetModuleFileNameW(NULL, w, OS_PATH_MAX);
  return n > 0 && n < OS_PATH_MAX &&
         WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL) !=
             0 &&
         cut_name(out);
}

int os_list_folder(const char *path,
                   void (*fn)(const char *name, int is_folder, void *userdata),
                   void *userdata) {
  char pattern[OS_PATH_MAX], name[OS_PATH_MAX];
  wchar_t w[OS_PATH_MAX];
  snprintf(pattern, sizeof pattern, "%s\\*", path);
  if (MultiByteToWideChar(CP_UTF8, 0, pattern, -1, w, OS_PATH_MAX) == 0)
    return 0;
  WIN32_FIND_DATAW fd;
  HANDLE h = FindFirstFileW(w, &fd);
  if (h == INVALID_HANDLE_VALUE)
    return 0;
  do {
    if (wcscmp(fd.cFileName, L".") != 0 && wcscmp(fd.cFileName, L"..") != 0 &&
        WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, name, sizeof name,
                            NULL, NULL) != 0)
      fn(name, (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0,
         userdata);
  } while (FindNextFileW(h, &fd));
  FindClose(h);
  return 1;
}

#else

#include <fcntl.h>

os_file_status os_read_file(const char *path, size_t max, char **data,
                            size_t *len) {
  os_file_status inside;
  *data = NULL;
  *len = 0;
  if (read_inside(path, max, data, len, &inside))
    return inside;
  /* (a pipe is refused below, but opening one would wait for its writer) */
  int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
  if (fd < 0)
    return errno == ENOENT || errno == ENOTDIR ? OS_FILE_NOT_FOUND
                                               : OS_FILE_ERROR;
  struct stat info;
  os_file_status st = OS_FILE_ERROR;
  if (fstat(fd, &info) == 0 && S_ISREG(info.st_mode) &&
      (uint64_t)info.st_size <= max) {
    size_t want = (size_t)info.st_size, got = 0;
    char *buf = ui_mem_malloc(want + 1);
    if (buf == NULL) {
      close(fd);
      return OS_FILE_NOMEM;
    }
    while (got < want) {
      ssize_t n = read(fd, buf + got, want - got);
      if (n < 0 && errno == EINTR)
        continue;
      if (n <= 0)
        break;
      got += (size_t)n;
    }
    if (got == want) {
      buf[got] = '\0';
      *data = buf;
      *len = got;
      st = OS_FILE_OK;
    } else {
      ui_mem_free(buf); /* cut short while we read: it is being saved */
    }
  }
  close(fd);
  return st;
}

int os_file_exists(const char *path) {
  const char *data;
  size_t len;
  if (g_find != NULL && g_find(g_find_ud, path, &data, &len))
    return 1;
  struct stat info;
  return stat(path, &info) == 0 && !S_ISDIR(info.st_mode);
}

int os_program_folder(char *out, size_t cap) {
  ssize_t n = readlink("/proc/self/exe", out, cap);
  if (n <= 0 || (size_t)n >= cap)
    return 0;
  out[n] = '\0';
  return cut_name(out);
}

int os_list_folder(const char *path,
                   void (*fn)(const char *name, int is_folder, void *userdata),
                   void *userdata) {
  DIR *d = opendir(path);
  if (d == NULL)
    return 0;
  struct dirent *e;
  while ((e = readdir(d)) != NULL) {
    char child[OS_PATH_MAX];
    struct stat info;
    if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
      continue;
    snprintf(child, sizeof child, "%s/%s", path, e->d_name);
    fn(e->d_name, stat(child, &info) == 0 && S_ISDIR(info.st_mode), userdata);
  }
  closedir(d);
  return 1;
}

#endif
