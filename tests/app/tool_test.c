/*
 * tool_test.c - htmlui: code that is saved while the application runs goes
 * on with its data, code that does not compile is told and changes nothing,
 * and htmlui build makes a program that needs nothing of its folder.
 *
 * The first two are done by an application itself: it saves its own code.
 */
#include "tool_carry.h"
#include "tool_os.h"
#include "ui_mem.h"
#include "ui_os.h"
#include "ut.h"

#include <stdio.h>
#include <string.h>

#define NOT_RUN 77 /* no C compiler here */

static char dir[256];

static const char *in(const char *name) {
  static char path[4][512];
  static int next;
  char *p = path[next++ % 4];
  snprintf(p, sizeof path[0], "%s/%s", dir, name);
  return p;
}

static void save(const char *name, const char *text) {
  UT_ASSERT(tool_write(in(name), text, strlen(text), 0));
}

static const char *load(const char *path) {
  static char text[8192];
  char *data;
  size_t n;
  text[0] = '\0';
  if (os_read_file(path, sizeof text - 1, &data, &n) == OS_FILE_OK) {
    memcpy(text, data, n + 1);
    ui_mem_free(data);
  }
  return text;
}

/* htmlui a b --screenshot shot.ppm 120 40 ms; what it says goes to `said`. */
static char said[8192];
static int run(const char *program, const char *a, const char *ms) {
  const char *argv[10];
  int n = 0;
  char *out;
  argv[n++] = program;
  if (a != NULL) {
    argv[n++] = a;
    argv[n++] = dir;
  }
  if (ms != NULL) {
    argv[n++] = "--screenshot";
    argv[n++] = in("shot.ppm");
    argv[n++] = "120";
    argv[n++] = "40";
    argv[n++] = ms;
  }
  argv[n] = NULL;
  int code = tool_run(argv, &out);
  snprintf(said, sizeof said, "%s", out ? out : "");
  ui_mem_free(out);
  return code;
}

/* --- the data ------------------------------------------------------------- */

typedef struct old_row {
  int id;
  char title[8];
} old_row;
typedef struct new_row {
  char title[32];
  double id;
  int fresh;
} new_row;

#define FIELD(type, field, letter)                                             \
  { #field, letter, (int)sizeof((type *)0)->field, offsetof(type, field) }

UT_TEST(data_goes_over_by_name) {
  static old_row a[4] = {{1, "one"}, {2, "two"}, {3, "three"}};
  static new_row b[2];
  static int na = 3;
  static long long nb;
  static const html_field fa[] = {FIELD(old_row, id, 'i'),
                                  FIELD(old_row, title, 's')};
  static const html_field fb[] = {FIELD(new_row, title, 's'),
                                  FIELD(new_row, id, 'f'),
                                  FIELD(new_row, fresh, 'i')};
  html_table ta = {"rows", a, 0, sizeof *a, sizeof a, &na, 'i', sizeof na,
                   fa,     2, NULL};
  html_table tb = {"rows", b, 0, sizeof *b, sizeof b, &nb, 'i', sizeof nb,
                   fb,     3, NULL};
  html_module from = {NULL, NULL, &ta, NULL, NULL};
  html_module to = {NULL, NULL, &tb, NULL, NULL};
  html_carry(&from, &to);
  UT_ASSERT_EQ_INT(2, (int)nb); /* there is no room for the third */
  UT_ASSERT_EQ_STR("two", b[1].title);
  UT_ASSERT(b[1].id == 2.0);
  UT_ASSERT_EQ_INT(0, b[1].fresh);

  /* behind a pointer: the same items stay, others cannot */
  static old_row *pa = a, *pb;
  static int nc;
  ta.at = (void *)&pa;
  html_table tc = {"rows", (void *)&pb, 1, sizeof *a, sizeof pb, &nc, 'i',
                   sizeof nc, fa, 2, NULL};
  ta.is_pointer = 1;
  ta.size = sizeof pa;
  to.lists = &tc;
  html_carry(&from, &to);
  UT_ASSERT(pb == a);
  UT_ASSERT_EQ_INT(3, nc);
}

/* --- htmlui dev --------------------------------------------------------------- */

static const char k_page[] =
    "<!doctype html><link rel=stylesheet href=css/a.css><body>"
    "<p data-text=clicks>0</p>";

/* Saves broken code, then two.txt, as its own; html_after goes on by name. */
static const char k_one[] =
    "#include \"html.h\"\n#include <stdio.h>\n"
    "static struct { int clicks; char name[8]; int step; } app;\n"
    "HTML_STATE(app, clicks, name, step)\n"
    "static void become(const char *from, const char *to) {\n"
    "  char text[4096], path[600];\n"
    "  snprintf(path, sizeof path, \"%s/%s\", FOLDER, from);\n"
    "  FILE *f = fopen(path, \"rb\");\n"
    "  size_t n = fread(text, 1, sizeof text, f);\n"
    "  fclose(f);\n"
    "  snprintf(path, sizeof path, \"%s/%s\", FOLDER, to);\n"
    "  f = fopen(path, \"wb\");\n"
    "  fwrite(text, 1, n, f);\n"
    "  fclose(f);\n"
    "}\n"
    "HTML_START { app.clicks = 41; html_copy(app.name, \"Ama\");\n"
    "  html_after(50, \"look\"); }\n"
    "HTML_ACTION(look) {\n"
    "  ++app.step;\n"
    "  if (app.step == 1) { ++app.clicks; become(\"bad.txt\", \"app.c\"); }\n"
    "  if (app.step == 30) become(\"two.txt\", \"app.c\");\n"
    "  if (app.step < 400) html_after(50, \"look\");\n"
    "}\n";
static const char k_two[] =
    "#include \"html.h\"\n#include <stdio.h>\n"
    "static struct { double more; long clicks; char name[32]; } app;\n"
    "HTML_STATE(app, clicks, name, more)\n"
    "HTML_START { app.clicks = -1; }\n"
    "HTML_ACTION(look) {\n"
    "  FILE *f = fopen(FOLDER \"/found.txt\", \"wb\");\n"
    "  fprintf(f, \"%ld %s %g\", app.clicks, app.name, app.more);\n"
    "  fclose(f);\n"
    "  html_quit();\n"
    "}\n";

static void save_app(const char *name, const char *code) {
  char text[4096];
  snprintf(text, sizeof text, "#define FOLDER \"%s\"\n%s", dir, code);
  for (char *c = text; *c; ++c) /* a path in quotes */
    if (*c == '\\' && c < strchr(text, '\n'))
      *c = '/';
  save(name, text);
}

UT_TEST(dev_goes_on_with_new_code) {
  save("index.html", k_page);
  save_app("app.c", k_one);
  save_app("two.txt", k_two);
  save("bad.txt", "int wrong(void) { return nothing_there; }\n");
  run(HTMLUI, "dev", "20000");
  UT_ASSERT_EQ_STR("42 Ama 0", load(in("found.txt")));
  UT_ASSERT(strstr(said, "nothing_there") != NULL);
  UT_ASSERT(strstr(said, "reloaded") != NULL);
}

/* --- htmlui build ------------------------------------------------------------- */

UT_TEST(build_makes_one_program) {
  char program[600], moved[600];
  UT_ASSERT(tool_make_dir(in("css")) && tool_make_dir(in("music")));
  save("css/a.css", "body{margin:0;background:#ff0000}p{display:none}");
  save("music/a.wav", "not music");
  save_app("app.c", "#include \"html.h\"\n#include <stdio.h>\n"
                    "HTML_START { FILE *f = fopen(FOLDER \"/ran.txt\", \"wb\");"
                    " fputs(\"yes\", f); fclose(f); }\n");
  UT_ASSERT_EQ_INT(0, run(HTMLUI, "build", NULL));
  UT_ASSERT_EQ_STR("not music", load(in("dist/music/a.wav")));
  UT_ASSERT(!os_file_exists(in("dist/index.html")));
  UT_ASSERT(!os_file_exists(in("dist/app.c")));
  /* its page, style and code come from inside it */
  const char *name = strrchr(dir, '/');
  name = name != NULL && strrchr(name, '\\') == NULL ? name + 1
                                                     : strrchr(dir, '\\') + 1;
  snprintf(program, sizeof program, "%s/dist/%s" TOOL_PROGRAM_END, dir, name);
  snprintf(moved, sizeof moved, "%s/music/moved" TOOL_PROGRAM_END, dir);
  UT_ASSERT(rename(program, moved) == 0);
  save("css/a.css", "body{background:#00ff00}");
  UT_ASSERT_EQ_INT(0, run(moved, NULL, "50"));
  UT_ASSERT_EQ_STR("yes", load(in("ran.txt")));
  char *shot;
  size_t n;
  UT_ASSERT(os_read_file(in("shot.ppm"), 1 << 20, &shot, &n) == OS_FILE_OK);
  UT_ASSERT(n > 3 && (unsigned char)shot[n - 3] == 255 && shot[n - 2] == 0);
  ui_mem_free(shot);
}

UT_TEST(a_folder_may_end_with_a_slash) {
  char given[600], plain[512], full[512], program[600];
  UT_ASSERT(tool_full_path(dir, plain, sizeof plain));
  snprintf(given, sizeof given, "%s//", dir);
  UT_ASSERT(tool_full_path(given, full, sizeof full));
  UT_ASSERT_EQ_STR(plain, full);
#ifdef _WIN32
  snprintf(given, sizeof given, "%s\\", dir);
  UT_ASSERT(tool_full_path(given, full, sizeof full));
  UT_ASSERT_EQ_STR(plain, full);
  UT_ASSERT(tool_full_path("C:\\", full, sizeof full));
  UT_ASSERT_EQ_STR("C:\\", full);
#endif
  /* the program is called as the folder */
  const char *argv[] = {HTMLUI, "build", given, NULL};
  char *out;
  const char *name = plain;
  for (const char *c = plain; *c; ++c)
    if (*c == '/' || *c == '\\')
      name = c + 1;
  snprintf(program, sizeof program, "%s/dist/%s" TOOL_PROGRAM_END, plain,
           name);
  UT_ASSERT(!os_file_exists(program)); /* moved away above */
  UT_ASSERT_EQ_INT(0, tool_run(argv, &out));
  ui_mem_free(out);
  UT_ASSERT(os_file_exists(program));
}

UT_TEST(mistakes_are_told) {
  save("app.c", "int wrong(void) { return nothing_there; }\n");
  UT_ASSERT_EQ_INT(1, run(HTMLUI, "build", NULL));
  UT_ASSERT(strstr(said, "nothing_there") != NULL);
  UT_ASSERT_EQ_INT(2, run(HTMLUI, "biuld", NULL));
  os_remove_tree(dir);
  UT_ASSERT_EQ_INT(1, run(HTMLUI, "dev", NULL));
}

int main(void) {
  char *out;
  static const char *const version[] = {"cc", "--version", NULL};
  if (tool_run(version, &out) != 0) {
    puts("skipped: there is no C compiler");
    return NOT_RUN;
  }
  ui_mem_free(out);
  if (!os_make_temp_dir("tool_test", dir, sizeof dir))
    return 1;
  static const ut_case cases[] = {
      UT_CASE(data_goes_over_by_name), UT_CASE(dev_goes_on_with_new_code),
      UT_CASE(build_makes_one_program),
      UT_CASE(a_folder_may_end_with_a_slash), UT_CASE(mistakes_are_told)};
  int rc = ut_run("tool", cases, UT_COUNT(cases));
  os_remove_tree(dir);
  return rc;
}
