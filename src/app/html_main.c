/*
 * html_main.c - main() for applications written with html.h that are built
 * together with the library (CMake: html_add_app). Its page, index.html, is
 * looked for beside the program, then in the current folder.
 *
 *   app [file...]                      in a window; html_each_argument
 *   app --screenshot f.ppm [w h [ms]]  offscreen, after so long
 *   app --dev                          reloads the HTML and CSS when saved
 */
#include "html_run.h"

#include "ui_os.h"

#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
  char page[OS_PATH_MAX], folder[OS_PATH_MAX - 16];
  html_run_options o;
  memset(&o, 0, sizeof o);
  snprintf(page, sizeof page, "index.html");
  if (os_program_folder(folder, sizeof folder)) {
    char beside[OS_PATH_MAX];
    snprintf(beside, sizeof beside, "%s/index.html", folder);
    if (os_file_exists(beside))
      memcpy(page, beside, sizeof page);
  }
  o.page = page;
  o.module = &html__module;
  o.developing = argc >= 2 && strcmp(argv[1], "--dev") == 0;
  html_run_arguments(&o, argc - 1 - o.developing, argv + 1 + o.developing);
  return html_run(&o);
}
