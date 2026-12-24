/*
 * tool.h - the parts of the htmlui program: htmlui dev (tool_dev.c), htmlui
 * build (tool_build.c), and running what the latter made (tool_main.c).
 */
#ifndef TOOL_H
#define TOOL_H

#include "html_run.h"
#include "tool_os.h"
#include "ui_os.h"

/* What a compiled application gives its module with. */
#define TOOL_GET "html__get"
typedef html_module *(*tool_get_fn)(void);

/* Where htmlui keeps its own files, in the application's folder. */
#define TOOL_FOLDER ".htmlui"

/* The *.c files of `folder`. Compiles them into the shared library `out`
 * (a path without quotes). *said is what the compiler said, to free with
 * ui_mem_free. TOOL_NO_CODE: there are none. */
typedef enum tool_compiled { TOOL_OK, TOOL_NO_CODE, TOOL_FAILED } tool_compiled;
tool_compiled tool_compile(const char *folder, const char *out, int release,
                           char **said);

/* Runs the application in `folder` and reloads what is saved. */
int tool_dev(const char *folder, int argc, char **argv);
/* Makes dist/<name> in it. */
int tool_build(const char *folder);

/* A program made by htmlui build is this one, followed by the application's
 * files and a tool_tail. Each file: a tool_file, its name (relative, '/'),
 * its bytes. The compiled code is the one named TOOL_CODE. */
#define TOOL_CODE ".code"
#define TOOL_MAGIC "html.h app"
typedef struct tool_file {
  uint64_t size;
  uint64_t name; /* its length */
} tool_file;
typedef struct tool_tail {
  uint64_t size; /* of all the files */
  char magic[16];
} tool_tail;

#endif /* TOOL_H */
