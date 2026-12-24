/*
 * tool_os.c - see tool_os.h.
 */
#include "tool_os.h"

#include "ui_mem.h"
#include "ui_os.h"

#ifdef _WIN32
#include <direct.h>
#else
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/wait.h>
#endif

/* Appends to a growing text. */
static int append(char **s, size_t *len, size_t *cap, const char *more,
                  size_t n) {
  if (*len + n + 1 > *cap) {
    size_t c = (*len + n + 1) * 2;
    char *p = ui_mem_realloc(*s, c);
    if (p == NULL)
      return 0;
    *s = p;
    *cap = c;
  }
  memcpy(*s + *len, more, n);
  *len += n;
  (*s)[*len] = '\0';
  return 1;
}

#ifdef _WIN32

static int to_wide(const char *s, wchar_t *out, int cap) {
  return MultiByteToWideChar(CP_UTF8, 0, s, -1, out, cap) != 0;
}

/* An argument as the C runtime of the other program reads it. */
static void quote(char **line, size_t *len, size_t *cap, const char *arg) {
  append(line, len, cap, *len ? " \"" : "\"", *len ? 2 : 1);
  size_t slashes = 0;
  for (; *arg; ++arg) {
    if (*arg == '\\') {
      ++slashes;
    } else {
      if (*arg == '"')
        for (size_t i = 0; i <= slashes; ++i)
          append(line, len, cap, "\\", 1);
      slashes = 0;
    }
    append(line, len, cap, arg, 1);
  }
  while (slashes-- > 0)
    append(line, len, cap, "\\", 1);
  append(line, len, cap, "\"", 1);
}

int tool_run(const char *const *argv, char **output) {
  char *line = NULL, *out = NULL, buf[4096];
  size_t len = 0, cap = 0, n = 0, room = 0;
  static wchar_t wide[32768];
  *output = NULL;
  for (; *argv != NULL; ++argv)
    quote(&line, &len, &cap, *argv);
  int ok = line != NULL && to_wide(line, wide, 32768);
  ui_mem_free(line);
  SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, TRUE};
  HANDLE from, to;
  if (!ok || !CreatePipe(&from, &to, &sa, 0))
    return -1;
  SetHandleInformation(from, HANDLE_FLAG_INHERIT, 0);
  STARTUPINFOW si = {0};
  PROCESS_INFORMATION pi;
  si.cb = sizeof si;
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdOutput = si.hStdError = to;
  ok = CreateProcessW(NULL, wide, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL,
                      NULL, &si, &pi);
  CloseHandle(to);
  DWORD got, code = 1;
  while (ok && ReadFile(from, buf, sizeof buf, &got, NULL) && got > 0)
    append(&out, &n, &room, buf, got);
  CloseHandle(from);
  if (!ok)
    return -1;
  WaitForSingleObject(pi.hProcess, INFINITE);
  GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  *output = out;
  return (int)code;
}

void *tool_load(const char *path, const char *symbol, const char **why) {
  wchar_t w[OS_PATH_MAX];
  HMODULE m = to_wide(path, w, OS_PATH_MAX) ? LoadLibraryW(w) : NULL;
  FARPROC f = m != NULL ? GetProcAddress(m, symbol) : NULL;
  *why = f == NULL ? "it cannot be loaded" : NULL;
  return (void *)(uintptr_t)f;
}

void *tool_load_bytes(const char *data, size_t len, const char *symbol,
                      const char **why) {
  char dir[OS_PATH_MAX - 16], path[OS_PATH_MAX];
  *why = "there is no room for temporary files";
  if (!os_make_temp_dir("htmlui", dir, sizeof dir))
    return NULL;
  snprintf(path, sizeof path, "%s\\app.dll", dir);
  if (!tool_write(path, data, len, 0))
    return NULL;
  void *f = tool_load(path, symbol, why);
  /* (in use, it can only go when the system next starts) */
  MoveFileExA(path, NULL, MOVEFILE_DELAY_UNTIL_REBOOT);
  return f;
}

int tool_self(char *out, size_t cap) {
  wchar_t w[OS_PATH_MAX];
  DWORD n = GetModuleFileNameW(NULL, w, OS_PATH_MAX);
  return n > 0 && n < OS_PATH_MAX &&
         WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL) != 0;
}

int tool_full_path(const char *path, char *out, size_t cap) {
  wchar_t w[OS_PATH_MAX], full[OS_PATH_MAX];
  if (!to_wide(path, w, OS_PATH_MAX) ||
      _wfullpath(full, w, OS_PATH_MAX) == NULL)
    return 0;
  /* it keeps a \ at the end, which only "C:\" needs */
  size_t n = wcslen(full);
  while (n > 3 && (full[n - 1] == L'\\' || full[n - 1] == L'/'))
    full[--n] = L'\0';
  return WideCharToMultiByte(CP_UTF8, 0, full, -1, out, (int)cap, NULL,
                             NULL) != 0;
}

FILE *tool_open(const char *path) {
  wchar_t w[OS_PATH_MAX];
  return to_wide(path, w, OS_PATH_MAX) ? _wfopen(w, L"rb") : NULL;
}

FILE *tool_create(const char *path, int program) {
  wchar_t w[OS_PATH_MAX];
  (void)program;
  return to_wide(path, w, OS_PATH_MAX) ? _wfopen(w, L"wb") : NULL;
}

unsigned long tool_process(void) { return GetCurrentProcessId(); }

int tool_make_dir(const char *path) {
  wchar_t w[OS_PATH_MAX];
  return to_wide(path, w, OS_PATH_MAX) &&
         (CreateDirectoryW(w, NULL) || GetLastError() == ERROR_ALREADY_EXISTS);
}

#else

int tool_run(const char *const *argv, char **output) {
  int fd[2], status = 0;
  char *out = NULL, buf[4096];
  size_t n = 0, room = 0;
  *output = NULL;
  if (pipe2(fd, O_CLOEXEC) != 0)
    return -1;
  pid_t pid = fork();
  if (pid == 0) {
    dup2(fd[1], STDOUT_FILENO);
    dup2(fd[1], STDERR_FILENO);
    execvp(argv[0], (char *const *)(uintptr_t)argv);
    _exit(127); /* there is no such program */
  }
  close(fd[1]);
  for (;;) {
    ssize_t got = pid > 0 ? read(fd[0], buf, sizeof buf) : 0;
    if (got < 0 && errno == EINTR)
      continue;
    if (got <= 0)
      break;
    append(&out, &n, &room, buf, (size_t)got);
  }
  close(fd[0]);
  while (pid > 0 && waitpid(pid, &status, 0) < 0 && errno == EINTR) {
  }
  if (pid < 0 || (WIFEXITED(status) && WEXITSTATUS(status) == 127 && n == 0)) {
    ui_mem_free(out);
    return -1;
  }
  *output = out;
  return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

void *tool_load(const char *path, const char *symbol, const char **why) {
  void *m = dlopen(path, RTLD_NOW | RTLD_LOCAL);
  void *f = m != NULL ? dlsym(m, symbol) : NULL;
  *why = f == NULL ? dlerror() : NULL;
  return f;
}

void *tool_load_bytes(const char *data, size_t len, const char *symbol,
                      const char **why) {
  char path[64];
  *why = "there is no room for it in memory";
  int fd = memfd_create("app", MFD_CLOEXEC);
  for (size_t at = 0; fd >= 0 && at < len;) {
    ssize_t n = write(fd, data + at, len - at);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0) {
      close(fd);
      return NULL;
    }
    at += (size_t)n;
  }
  if (fd < 0)
    return NULL;
  snprintf(path, sizeof path, "/proc/self/fd/%d", fd);
  void *f = tool_load(path, symbol, why);
  close(fd);
  return f;
}

int tool_self(char *out, size_t cap) {
  ssize_t n = readlink("/proc/self/exe", out, cap);
  if (n <= 0 || (size_t)n >= cap)
    return 0;
  out[n] = '\0';
  return 1;
}

int tool_full_path(const char *path, char *out, size_t cap) {
  char *full = realpath(path, NULL);
  int ok = full != NULL && strlen(full) < cap;
  if (ok)
    strcpy(out, full);
  free(full);
  return ok;
}

FILE *tool_open(const char *path) { return fopen(path, "rbe"); }

FILE *tool_create(const char *path, int program) {
  /* (a new file: the old one may be a program that is running) */
  unlink(path);
  int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC,
                program ? 0755 : 0644);
  FILE *f = fd >= 0 ? fdopen(fd, "wb") : NULL;
  if (f == NULL && fd >= 0)
    close(fd);
  return f;
}

unsigned long tool_process(void) { return (unsigned long)getpid(); }

int tool_make_dir(const char *path) {
  return mkdir(path, 0755) == 0 || errno == EEXIST;
}

#endif

int tool_write(const char *path, const char *data, size_t len, int program) {
  FILE *f = tool_create(path, program);
  int ok = f != NULL && fwrite(data, 1, len, f) == len;
  return f != NULL && fclose(f) == 0 && ok;
}
