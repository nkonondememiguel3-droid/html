/*
 * tool_build.c - compiles an application (see tool.h), and htmlui build.
 */
#include "tool.h"

#include "ui_mem.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_ARGS 512
/* More than any page, picture or program here. */
#define MAX_SIZE 0x3fffffff

/* html.h, made by CMake; ends with a 0 */
extern const char k_html_h[];
extern const size_t k_html_h_size;

/* --- compiling ------------------------------------------------------------------ */

static const char k_get_c[] =
    "/* Made by htmlui: how it finds the application's data and actions. */\n"
    "#include \"html.h\"\n"
    "#ifdef _WIN32\n"
    "__declspec(dllexport)\n"
    "#else\n"
    "__attribute__((visibility(\"default\")))\n"
    "#endif\n"
    "html_module *html__get(void);\n"
    "html_module *html__get(void) { return &html__module; }\n";

typedef struct args {
  const char *v[MAX_ARGS + 1];
  char *made[MAX_ARGS]; /* to free */
  int n, nmade;
} args;

static void arg(args *a, const char *s) {
  if (a->n < MAX_ARGS)
    a->v[a->n++] = s;
}

static void arg_made(args *a, const char *before, const char *s) {
  size_t n = strlen(before) + strlen(s) + 1;
  char *p = a->nmade < MAX_ARGS ? ui_mem_malloc(n) : NULL;
  if (p == NULL)
    return;
  snprintf(p, n, "%s%s", before, s);
  a->made[a->nmade++] = p;
  arg(a, p);
}

/* The words of a variable, such as $CFLAGS. How many. */
static int arg_words(args *a, const char *variable) {
  const char *s = getenv(variable);
  char word[OS_PATH_MAX];
  int found = 0;
  while (s != NULL && *(s += strspn(s, " \t"))) {
    size_t n = strcspn(s, " \t");
    snprintf(word, sizeof word, "%.*s", (int)n, s);
    arg_made(a, "", word);
    s += n;
    ++found;
  }
  return found;
}

static void free_args(args *a) {
  for (int i = 0; i < a->nmade; ++i)
    ui_mem_free(a->made[i]);
}

static int ends_with(const char *s, const char *end) {
  size_t n = strlen(s), m = strlen(end);
  if (n < m)
    return 0;
  for (size_t i = 0; i < m; ++i)
    if (tolower((unsigned char)s[n - m + i]) != end[i])
      return 0;
  return 1;
}

typedef struct sources {
  const char *folder;
  args *a;
  int n;
} sources;

static void on_source(const char *name, int is_folder, void *ud) {
  sources *s = ud;
  char path[OS_PATH_MAX * 2];
  if (is_folder || name[0] == '.' || !ends_with(name, ".c"))
    return;
  ++s->n;
  if (s->a != NULL) {
    snprintf(path, sizeof path, "%s/%s", s->folder, name);
    arg_made(s->a, "", path);
  }
}

/* Is it Visual C++ (or clang-cl)? They take other options. */
static int is_cl(const char *compiler) {
  return ends_with(compiler, "cl") || ends_with(compiler, "cl.exe");
}

static void compiler_line(args *a, const char *compiler, const char *folder,
                          const char *mine, const char *out, int release) {
  char path[OS_PATH_MAX * 2];
  sources s = {folder, a, 0};
  memset(a, 0, sizeof *a);
  if (compiler != NULL)
    arg(a, compiler);
  else
    arg_words(a, "CC");
  if (is_cl(a->v[0])) {
    arg(a, "/nologo");
    arg(a, "/std:c11");
    arg(a, "/Zc:preprocessor");
    arg(a, "/utf-8");
    arg(a, "/W3");
    arg(a, "/MD");
    arg(a, "/LD");
    arg(a, release ? "/O2" : "/Zi");
    arg_made(a, "/I", mine);
    arg_made(a, "/Fe:", out);
    /* (its other files; the slash says it is a folder) */
    snprintf(path, sizeof path, "%s/", mine);
    arg_made(a, "/Fo:", path);
    arg_made(a, "/Fd:", path);
  } else {
    arg(a, "-std=gnu11");
    arg(a, "-Wall");
    arg(a, "-shared");
#ifndef _WIN32
    arg(a, "-fPIC");
    arg(a, "-Wl,-Bsymbolic"); /* never the names of an earlier version */
#endif
    arg(a, release ? "-O2" : "-g");
    arg_made(a, "-I", mine);
    arg(a, "-o");
    arg(a, out);
  }
  arg_words(a, "CFLAGS");
  os_list_folder(folder, on_source, &s);
  snprintf(path, sizeof path, "%s/get.c", mine);
  arg_made(a, "", path);
  if (is_cl(a->v[0])) {
    arg(a, "/link");
  } else {
#ifndef _WIN32
    arg(a, "-pthread");
#endif
    arg(a, "-lm");
  }
  arg_words(a, "LDFLAGS");
  a->v[a->n] = NULL;
}

tool_compiled tool_compile(const char *folder, const char *out, int release,
                           char **said) {
  static const char *const k_compilers[] = {
#ifdef _WIN32
      "cl", "clang", "gcc"
#else
      "cc", "gcc", "clang"
#endif
  };
  char mine[OS_PATH_MAX], path[OS_PATH_MAX + 16];
  sources s = {folder, NULL, 0};
  *said = NULL;
  os_list_folder(folder, on_source, &s);
  if (s.n == 0)
    return TOOL_NO_CODE;
  snprintf(mine, sizeof mine, "%s/" TOOL_FOLDER, folder);
  int ok = tool_make_dir(mine);
  snprintf(path, sizeof path, "%s/.gitignore", mine);
  ok = ok && tool_write(path, "*\n", 2, 0);
  snprintf(path, sizeof path, "%s/html.h", mine);
  ok = ok && tool_write(path, k_html_h, k_html_h_size, 0);
  snprintf(path, sizeof path, "%s/get.c", mine);
  ok = ok && tool_write(path, k_get_c, sizeof k_get_c - 1, 0);
  if (!ok) {
    snprintf(path, sizeof path, "%.900s cannot be written", mine);
    *said = ui_mem_strdup(path);
    return TOOL_FAILED;
  }
  const char *given = getenv("CC");
  int own = given != NULL && given[strspn(given, " \t")] != '\0', code = -1;
  size_t tries = own ? 1 : sizeof k_compilers / sizeof *k_compilers;
  for (size_t i = 0; code < 0 && i < tries; ++i) {
    args *a = ui_mem_malloc(sizeof *a);
    if (a == NULL)
      break;
    compiler_line(a, own ? NULL : k_compilers[i], folder, mine, out, release);
    code = tool_run(a->v, said);
    free_args(a);
    ui_mem_free(a);
  }
  if (code < 0) {
    snprintf(path, sizeof path,
             own ? "The C compiler $CC (%.200s) cannot be run."
                 : "There is no C compiler here%.0s. "
#ifdef _WIN32
                   "Install the Visual Studio Build Tools and start htmlui "
                   "from their \"Developer Command Prompt\", or put clang or "
                   "gcc on the PATH.",
#else
                   "Install gcc or clang (on Debian and Ubuntu: sudo apt "
                   "install gcc).",
#endif
             own ? given : "");
    *said = ui_mem_strdup(path);
  }
  return code == 0 ? TOOL_OK : TOOL_FAILED;
}

/* --- htmlui build --------------------------------------------------------------- */

/* What the library reads by itself (os_read_file) goes inside the program;
 * the rest, such as music, goes beside it. */
static int goes_inside(const char *name) {
  static const char *const k_ends[] = {".html", ".htm",  ".css", ".png",
                                       ".jpg",  ".jpeg", ".svg", ".gif",
                                       ".bmp",  ".webp", ".ico"};
  for (size_t i = 0; i < sizeof k_ends / sizeof *k_ends; ++i)
    if (ends_with(name, k_ends[i]))
      return 1;
  return 0;
}

static int left_out(const char *name) {
  static const char *const k_ends[] = {".c", ".h", ".o", ".obj", ".md"};
  if (name[0] == '.' || strcmp(name, "CMakeLists.txt") == 0)
    return 1;
  for (size_t i = 0; i < sizeof k_ends / sizeof *k_ends; ++i)
    if (ends_with(name, k_ends[i]))
      return 1;
  return 0;
}

typedef struct building {
  const char *folder;
  char dist[OS_PATH_MAX];
  char rel[OS_PATH_MAX]; /* the folder being read: "" or "icons/" */
  char *data;            /* the program */
  size_t size, cap;
  int failed, beside;
} building;

static void fail(building *b, const char *what, const char *path) {
  fprintf(stderr, "htmlui: %s: %s\n", path, what);
  b->failed = 1;
}

static void put(building *b, const void *data, size_t n) {
  if (b->size + n > b->cap) {
    size_t cap = (b->size + n) * 3 / 2;
    char *p = ui_mem_realloc(b->data, cap);
    if (p == NULL) {
      fail(b, "out of memory", b->folder);
      return;
    }
    b->data = p;
    b->cap = cap;
  }
  memcpy(b->data + b->size, data, n);
  b->size += n;
}

static void put_file(building *b, const char *name, const char *path) {
  char *data;
  size_t n;
  if (os_read_file(path, MAX_SIZE, &data, &n) != OS_FILE_OK) {
    fail(b, "cannot be read", path);
    return;
  }
  tool_file f = {n, strlen(name)};
  put(b, &f, sizeof f);
  put(b, name, strlen(name));
  put(b, data, n);
  ui_mem_free(data);
}

static void copy_beside(building *b, const char *rel, const char *path) {
  char to[OS_PATH_MAX * 2], buf[65536];
  snprintf(to, sizeof to, "%s/%s", b->dist, rel);
  /* its folders */
  for (char *c = to + strlen(b->dist) + 1; *c; ++c)
    if (*c == '/') {
      *c = '\0';
      tool_make_dir(to);
      *c = '/';
    }
  FILE *in = tool_open(path), *out = tool_create(to, 0);
  size_t n = 0;
  int ok = in != NULL && out != NULL;
  while (ok && (n = fread(buf, 1, sizeof buf, in)) > 0)
    ok = fwrite(buf, 1, n, out) == n;
  ok = ok && !ferror(in);
  if (in != NULL)
    fclose(in);
  if (out != NULL && fclose(out) != 0)
    ok = 0;
  if (!ok)
    fail(b, "cannot be copied", path);
  ++b->beside;
}

static void on_file(const char *name, int is_folder, void *ud) {
  building *b = ud;
  char rel[OS_PATH_MAX], path[OS_PATH_MAX * 2];
  size_t n = strlen(b->rel);
  if (b->failed || left_out(name) ||
      (is_folder && n == 0 && strcmp(name, "dist") == 0))
    return;
  if (n + strlen(name) + 2 > sizeof rel) {
    fail(b, "the path is too long", name);
    return;
  }
  snprintf(rel, sizeof rel, "%s%s", b->rel, name);
  snprintf(path, sizeof path, "%s/%s", b->folder, rel);
  if (is_folder) {
    snprintf(b->rel, sizeof b->rel, "%s/", rel);
    os_list_folder(path, on_file, b);
    b->rel[n] = '\0';
  } else if (goes_inside(name)) {
    put_file(b, rel, path);
  } else {
    copy_beside(b, rel, path);
  }
}

/* Windows: a program with a window and no console (in the file, the word
 * that says so is 92 bytes after "PE"). */
static void without_console(char *exe, size_t size) {
  uint32_t pe;
  if (size < 64 || memcmp(exe, "MZ", 2) != 0)
    return;
  memcpy(&pe, exe + 60, sizeof pe);
  if (pe < size && size - pe > 94 && memcmp(exe + pe, "PE\0\0", 4) == 0)
    exe[pe + 92] = 2;
}

int tool_build(const char *folder) {
  building b = {0};
  char path[OS_PATH_MAX * 2], *said;
  const char *name = folder;
  b.folder = folder;
  for (const char *c = folder; *c; ++c)
    if ((*c == '/' || *c == '\\') && c[1] != '\0')
      name = c + 1;
  snprintf(b.dist, sizeof b.dist, "%s/dist", folder);

  snprintf(path, sizeof path, "%s/" TOOL_FOLDER "/build" TOOL_MODULE_END,
           folder);
  tool_compiled c = tool_compile(folder, path, 1, &said);
  if (said != NULL)
    fputs(said, stderr);
  if (c == TOOL_FAILED && said != NULL && said[strlen(said) - 1] != '\n')
    fputc('\n', stderr);
  ui_mem_free(said);
  if (c == TOOL_FAILED)
    return 1;

  char self[OS_PATH_MAX];
  if (!tool_self(self, sizeof self) ||
      os_read_file(self, MAX_SIZE, &b.data, &b.size) != OS_FILE_OK) {
    fprintf(stderr, "htmlui cannot read its own program\n");
    return 1;
  }
  b.cap = b.size;
  without_console(b.data, b.size);
  size_t start = b.size;
  if (!tool_make_dir(b.dist))
    fail(&b, "cannot be made", b.dist);
  if (c == TOOL_OK)
    put_file(&b, TOOL_CODE, path);
  os_list_folder(folder, on_file, &b);
  tool_tail tail = {b.size - start, TOOL_MAGIC};
  put(&b, &tail, sizeof tail);
  snprintf(path, sizeof path, "%s/%s" TOOL_PROGRAM_END, b.dist, name);
  if (!b.failed && !tool_write(path, b.data, b.size, 1))
    fail(&b, "cannot be written", path);
  if (!b.failed) {
    printf("%s (%.1f MB)\n", path, (double)b.size / 1e6);
    if (b.beside > 0)
      printf("%d other file%s beside it, to be kept with it\n", b.beside,
             b.beside == 1 ? "" : "s");
  }
  ui_mem_free(b.data);
  return b.failed;
}
