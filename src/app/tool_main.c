/*
 * tool_main.c - the htmlui program, for applications written with html.h:
 *
 *   htmlui dev [folder [file...]]   runs the page and the *.c of a folder,
 *                                   and reloads what is saved
 *   htmlui build [folder]           makes one program of them, in dist
 *
 * That program is a copy of this one with the application at its end: it
 * runs it instead.
 */
#include "tool.h"

#include "ui_mem.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --- an application inside ---------------------------------------------------- */

typedef struct bundle {
  char *data;
  size_t size;
  char folder[OS_PATH_MAX]; /* the program's: its files seem to be there */
} bundle;

/* The next file at *at; 0: no more. */
static int next_file(const bundle *b, size_t *at, const char **name,
                     size_t *name_len, const char **data, size_t *size) {
  tool_file f;
  if (b->size - *at < sizeof f)
    return 0;
  memcpy(&f, b->data + *at, sizeof f);
  *at += sizeof f;
  if (f.name > b->size - *at || f.size > b->size - *at - f.name)
    return 0;
  *name = b->data + *at;
  *name_len = (size_t)f.name;
  *data = *name + f.name;
  *size = (size_t)f.size;
  *at += (size_t)(f.name + f.size);
  return 1;
}

static int find_named(const bundle *b, const char *want, const char **data,
                      size_t *size) {
  const char *name;
  size_t at = 0, n;
  while (next_file(b, &at, &name, &n, data, size))
    if (n == strlen(want) && memcmp(name, want, n) == 0)
      return 1;
  return 0;
}

/* "css/./../icons//a.png" -> "icons/a.png". 0: it leaves the folder. */
static int tidy(const char *path, char *out, size_t cap) {
  size_t n = 0;
  out[0] = '\0';
  while (*path) {
    size_t len = strcspn(path, "/\\");
    if (len == 2 && memcmp(path, "..", 2) == 0) {
      if (n == 0)
        return 0;
      while (n > 0 && out[--n] != '/') {
      }
      out[n] = '\0';
    } else if (len > 0 && !(len == 1 && *path == '.')) {
      if (n + len + 2 > cap)
        return 0;
      if (n > 0)
        out[n++] = '/';
      memcpy(out + n, path, len);
      out[n += len] = '\0';
    }
    path += len + (path[len] != '\0');
  }
  return 1;
}

static int find_file(void *ud, const char *path, const char **data,
                     size_t *size) {
  const bundle *b = ud;
  char name[OS_PATH_MAX];
  size_t n = strlen(b->folder);
  return strncmp(path, b->folder, n) == 0 &&
         (path[n] == '/' || path[n] == '\\') &&
         tidy(path + n + 1, name, sizeof name) &&
         find_named(b, name, data, size);
}

/* The application at the end of this program; 0: there is none. */
static int read_bundle(bundle *b) {
  char self[OS_PATH_MAX];
  tool_tail tail;
  b->data = NULL;
  if (!tool_self(self, sizeof self) ||
      !os_program_folder(b->folder, sizeof b->folder))
    return 0;
  FILE *f = tool_open(self);
  if (f == NULL)
    return 0;
  if (fseek(f, -(long)sizeof tail, SEEK_END) == 0 &&
      fread(&tail, sizeof tail, 1, f) == 1 &&
      memcmp(tail.magic, TOOL_MAGIC, sizeof TOOL_MAGIC) == 0 &&
      tail.size < INT32_MAX / 2 &&
      fseek(f, -(long)(sizeof tail + tail.size), SEEK_END) == 0) {
    b->size = (size_t)tail.size;
    b->data = ui_mem_malloc(b->size + 1);
    if (b->data != NULL && fread(b->data, 1, b->size, f) != b->size) {
      ui_mem_free(b->data);
      b->data = NULL;
    }
  }
  fclose(f);
  return b->data != NULL;
}

static int run_bundle(bundle *b, int argc, char **argv) {
  html_run_options o;
  char page[OS_PATH_MAX + 16];
  const char *code, *why;
  size_t size;
  memset(&o, 0, sizeof o);
  os_set_files(find_file, b);
  snprintf(page, sizeof page, "%s/index.html", b->folder);
  o.page = page;
  if (find_named(b, TOOL_CODE, &code, &size)) {
    tool_get_fn get =
        (tool_get_fn)(uintptr_t)tool_load_bytes(code, size, TOOL_GET, &why);
    if (get == NULL) {
      fprintf(stderr, "the program's code cannot be loaded: %s\n", why);
      return 1;
    }
    o.module = get();
  }
  html_run_arguments(&o, argc - 1, argv + 1);
  int rc = html_run(&o);
  os_set_files(NULL, NULL);
  ui_mem_free(b->data);
  return rc;
}

/* --- htmlui ----------------------------------------------------------------------- */

static int usage(FILE *to) {
  fputs("htmlui dev [folder [file...]]  runs the application in a folder (its\n"
        "                               index.html and *.c) and reloads what\n"
        "                               is saved\n"
        "htmlui build [folder]          makes one program of it, in dist\n"
        "\n"
        "Without a folder: the current one. The C compiler is $CC, or the\n"
        "first of cc, gcc, clang (cl on Windows) that is there; $CFLAGS and\n"
        "$LDFLAGS are passed to it.\n",
        to);
  return to == stderr ? 2 : 0;
}

/* Is there an application in this folder? */
static int full_folder(const char *given, char *out, size_t cap) {
  char page[OS_PATH_MAX + 16];
  if (!tool_full_path(given, out, cap)) {
    fprintf(stderr, "htmlui: there is no folder %s\n", given);
    return 0;
  }
  snprintf(page, sizeof page, "%s/index.html", out);
  if (!os_file_exists(page)) {
    fprintf(stderr, "htmlui: there is no index.html in %s\n", out);
    return 0;
  }
  return 1;
}

int main(int argc, char **argv) {
  bundle b;
  char folder[OS_PATH_MAX - 16];
  if (read_bundle(&b))
    return run_bundle(&b, argc, argv);
  if (argc < 2)
    return usage(stderr);
  if (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "help") == 0)
    return usage(stdout);
  int dev = strcmp(argv[1], "dev") == 0;
  if (!dev && (strcmp(argv[1], "build") != 0 || argc > 3))
    return usage(stderr);
  if (!full_folder(argc >= 3 ? argv[2] : ".", folder, sizeof folder))
    return 1;
  return dev ? tool_dev(folder, argc > 3 ? argc - 3 : 0, argv + 3)
             : tool_build(folder);
}
