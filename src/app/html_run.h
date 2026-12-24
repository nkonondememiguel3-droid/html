/*
 * html_run.h - runs an application written with html.h: its page in a
 * window, tied to its data, until the window is closed.
 */
#ifndef HTML_RUN_H
#define HTML_RUN_H

#include "html.h"

typedef struct html_running html_running;

typedef struct html_run_options {
  const char *page;    /* path of the HTML file */
  html_module *module; /* NULL: an interface without C code */
  int argc;            /* html_each_argument, without the program's name */
  char **argv;
  /* Offscreen: runs for `settle_ms` or until html_quit, then saves what it
   * shows as a PPM picture. NULL: in a window. */
  const char *screenshot;
  int settle_ms;
  int width, height; /* 0: as <meta name="window"> says, or 1000 x 700 */
  /* The page's folder is watched and mistakes are shown over the page. */
  int developing;
  /* With `developing`, may be NULL: called when any file there has been
   * saved, and at every turn; see htmlui dev (dev.c). */
  void (*saved)(void *userdata, const char *path);
  void (*turn)(void *userdata, html_running *running);
  void *userdata;
} html_run_options;

/* What a program was started with, without its name:
 *   [file...]                       for html_each_argument
 *   --screenshot f.ppm [w h [ms]]   offscreen */
void html_run_arguments(html_run_options *options, int argc, char **argv);
/* The program's exit code. */
int html_run(const html_run_options *options);

/* For `turn`: other code from now on, once nothing of the old is waited
 * for (0 then: try again). */
int html_run_swap(html_running *running, html_module *module);
/* Shown over the page until it is replaced; NULL: nothing. */
void html_run_say(html_running *running, const char *title, const char *text);
/* Makes `turn` be called soon. From any thread. */
void html_run_wake(html_running *running);

#endif /* HTML_RUN_H */
