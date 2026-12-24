/*
 * tool_os.h - what the htmlui program needs of the system besides ui_os.h:
 * running the C compiler, loading what it made, and writing files.
 */
#ifndef TOOL_OS_H
#define TOOL_OS_H

#include <stddef.h>
#include <stdio.h>

#ifdef _WIN32
#define TOOL_MODULE_END ".dll"
#define TOOL_PROGRAM_END ".exe"
#else
#define TOOL_MODULE_END ".so"
#define TOOL_PROGRAM_END ""
#endif

/* Runs a program and waits for it. *output is all it wrote, to free with
 * ui_mem_free. Returns its exit code, or -1 if it could not be started. */
int tool_run(const char *const *argv, char **output);
/* A shared library's function, or NULL (*why says so then). It is never
 * unloaded. */
void *tool_load(const char *path, const char *symbol, const char **why);
/* The same for one that is in memory. */
void *tool_load_bytes(const char *data, size_t len, const char *symbol,
                      const char **why);
/* Path of the running program. */
int tool_self(char *out, size_t cap);
/* The path without "..", links and the like, or a / at its end. */
int tool_full_path(const char *path, char *out, size_t cap);
/* fopen, by UTF-8 path. */
FILE *tool_open(const char *path);
FILE *tool_create(const char *path, int program);
int tool_write(const char *path, const char *data, size_t len, int program);
int tool_make_dir(const char *path); /* 1 too if it is there */

unsigned long tool_process(void); /* this one's number */

#endif /* TOOL_OS_H */
