/*
 * tool_dev.c - htmlui dev: runs an application, compiles its C code again
 * when it is saved and goes on with the new code and the data it had. The
 * HTML and the CSS are reloaded by the window itself (html_run.h).
 *
 * The compiler runs on a thread. Old code is never unloaded, because a
 * thread or a text of it may still be in use.
 */
#include "tool.h"
#include "tool_carry.h"

#include "ui_mem.h"

#include <stdio.h>
#include <string.h>

typedef struct dev {
  const char *folder;
  int serial; /* a new name each time: a loaded file is not loaded again */
  char path[OS_PATH_MAX * 2];
  int changed; /* code has been saved since the compiler was started */
  int compiling;
  html_module *module; /* running, or NULL */
  html_module *next;   /* to go on with, or NULL */
  html_running *running;

  /* the thread's, until `done` */
  os_thread thread;
  tool_compiled result;
  char *said;
  html_module *made;
  volatile long done; /* os_atomic_* */
} dev;

static void compile(dev *d) {
  const char *why;
  d->made = NULL;
  d->result = tool_compile(d->folder, d->path, 0, &d->said);
  if (d->result != TOOL_OK)
    return;
  tool_get_fn get =
      (tool_get_fn)(uintptr_t)tool_load(d->path, TOOL_GET, &why);
  if (get != NULL) {
    d->made = get();
    return;
  }
  d->result = TOOL_FAILED;
  ui_mem_free(d->said);
  d->said = ui_mem_strdup(why);
}

static void name_next(dev *d) {
  snprintf(d->path, sizeof d->path, "%s/" TOOL_FOLDER "/app-%lu-%d%s",
           d->folder, tool_process(), ++d->serial, TOOL_MODULE_END);
}

static OS_THREAD_FN(compile_thread, arg) {
  dev *d = arg;
  compile(d);
  os_atomic_swap(&d->done, 1);
  html_run_wake(d->running);
  return 0;
}

static int is_code(const char *path) {
  size_t n = strlen(path);
  return n > 2 && path[n - 2] == '.' && (path[n - 1] == 'c' || path[n - 1] == 'h');
}

static void on_saved(void *ud, const char *path) {
  dev *d = ud;
  if (strncmp(path, TOOL_FOLDER "/", sizeof TOOL_FOLDER) != 0 &&
      (is_code(path) || strcmp(path, "*") == 0))
    d->changed = 1;
}

/* What the compiler said, on the terminal and over the page. */
static void tell(dev *d, html_running *r) {
  if (d->said != NULL && d->said[0])
    fprintf(stderr, "%s%s", d->said,
            d->said[strlen(d->said) - 1] == '\n' ? "" : "\n");
  if (r != NULL)
    html_run_say(r, "The C code does not compile",
                 d->result != TOOL_FAILED        ? NULL
                 : d->said != NULL && d->said[0] ? d->said
                                                 : "the compiler has failed");
}

static void on_turn(void *ud, html_running *r) {
  dev *d = ud;
  if (d->running == NULL) { /* the first */
    d->running = r;
    if (d->result == TOOL_FAILED)
      tell(d, r);
  }
  if (d->compiling && os_atomic_load(&d->done)) {
    os_thread_join(d->thread);
    d->compiling = 0;
    tell(d, r);
    if (d->made != NULL)
      d->next = d->made;
  }
  if (!d->compiling && d->changed) {
    d->changed = 0;
    os_atomic_swap(&d->done, 0);
    ui_mem_free(d->said);
    d->said = NULL;
    name_next(d);
    d->compiling = os_thread_start(&d->thread, compile_thread, d);
  }
  if (d->next != NULL) {
    if (d->module != NULL)
      html_carry(d->module, d->next);
    if (html_run_swap(r, d->next)) { /* else at the next turn */
      if (d->module != NULL)
        fprintf(stderr, "reloaded\n");
      d->module = d->next;
      d->next = NULL;
    }
  }
}

/* Those of the last time. */
static void on_old(const char *name, int is_folder, void *ud) {
  const dev *d = ud;
  char path[OS_PATH_MAX * 2];
  if (is_folder || strncmp(name, "app-", 4) != 0)
    return;
  snprintf(path, sizeof path, "%s/" TOOL_FOLDER "/%s", d->folder, name);
  remove(path);
}

int tool_dev(const char *folder, int argc, char **argv) {
  static dev d; /* the code it loads outlives this function */
  char path[OS_PATH_MAX * 2];
  html_run_options o;
  memset(&d, 0, sizeof d);
  memset(&o, 0, sizeof o);
  d.folder = folder;
  snprintf(path, sizeof path, "%s/" TOOL_FOLDER, folder);
  os_list_folder(path, on_old, &d);
  name_next(&d);
  compile(&d);
  tell(&d, NULL);
  snprintf(path, sizeof path, "%s/index.html", folder);
  o.page = path;
  o.module = d.module = d.made;
  html_run_arguments(&o, argc, argv);
  o.developing = 1;
  o.saved = on_saved;
  o.turn = on_turn;
  o.userdata = &d;
  int rc = html_run(&o);
  if (d.compiling)
    os_thread_join(d.thread);
  ui_mem_free(d.said);
  return rc;
}
