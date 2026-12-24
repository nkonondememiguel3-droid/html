/*
 * html.h - what an application written in C includes, and all it needs.
 *
 * The page is index.html with its CSS. It says by name what it shows
 * (data-text="clicks") and what it does (data-do="add 1"). The application
 * is plain data and short functions with those names:
 *
 *   #include "html.h"
 *
 *   static struct { int clicks; } app;
 *   HTML_STATE(app, clicks)
 *
 *   HTML_ACTION(add) { app.clicks += (int)html_arg(); }
 *
 * After each action the library compares the data with what the page shows
 * and changes the page where they differ. There is no main(), nothing to
 * connect and nothing to redraw:
 *
 *   htmlui dev       runs the folder's page and *.c, and reloads either when
 *                    it is saved; the data stays
 *   htmlui build     makes one program of them
 *
 * Everything here is used from the thread that runs the page, unless it says
 * otherwise. C11; Visual C++ needs /Zc:preprocessor (htmlui passes it).
 */
#ifndef HTML_H
#define HTML_H

#include <stddef.h>

/* --- data ------------------------------------------------------------------ */

/* HTML_STATE(app, clicks, name, ...): the page may use these fields of the
 * variable `app`, a struct. Whole numbers, float, double, _Bool and text (a
 * char array, or a const char * that the page cannot change); 64 at most in
 * one HTML_STATE, of which there can be several. The names are one space for
 * the whole application.
 *
 * HTML_LIST(tracks, count, title, length, ...): the same for an array of
 * structs, or a pointer to one, of which the first `count` are in use. Both
 * are variables. data-each="tracks" shows them, and "tracks.count" is their
 * number.
 *
 * When the C code is reloaded, fields are carried over by name; the whole
 * variable is if the fields listed are still laid out the same. */
#define HTML_STATE(var, ...)                                                   \
  static const html_field html__f_##var[] = {                                  \
      HTML__EACH(var, __VA_ARGS__)};                                           \
  static html_table html__t_##var;                                             \
  HTML__AT_START(state_##var) {                                                \
    html__t_##var.name = #var;                                                 \
    html__t_##var.at = &var;                                                   \
    html__t_##var.stride = html__t_##var.size = sizeof var;                    \
    html__t_##var.fields = html__f_##var;                                      \
    html__t_##var.nfields = (int)(sizeof html__f_##var / sizeof(html_field));  \
    html__t_##var.next = html__module.states;                                  \
    html__module.states = &html__t_##var;                                      \
  }

#define HTML_LIST(var, used, ...)                                              \
  static const html_field html__f_##var[] = {                                  \
      HTML__EACH(var[0], __VA_ARGS__)};                                        \
  static html_table html__t_##var;                                             \
  HTML__AT_START(list_##var) {                                                 \
    html__t_##var.name = #var;                                                 \
    html__t_##var.at = (void *)&var;                                           \
    html__t_##var.is_pointer = (const void *)&var != (const void *)var;        \
    html__t_##var.stride = sizeof var[0];                                      \
    html__t_##var.size = sizeof var;                                           \
    html__t_##var.count = &used;                                               \
    html__t_##var.count_type = HTML__TYPE(used);                               \
    html__t_##var.count_size = (int)sizeof used;                               \
    html__t_##var.fields = html__f_##var;                                      \
    html__t_##var.nfields = (int)(sizeof html__f_##var / sizeof(html_field));  \
    html__t_##var.next = html__module.lists;                                   \
    html__module.lists = &html__t_##var;                                       \
  }

/* --- actions --------------------------------------------------------------- */

/* HTML_ACTION(play) { ... } is what data-do="play" runs. HTML_CALL(play)
 * runs it from C. */
#define HTML_ACTION(action)                                                    \
  static void html_action_##action(void);                                      \
  static html_entry html__a_##action;                                          \
  HTML__AT_START(action_##action) {                                            \
    html__a_##action.name = #action;                                           \
    html__a_##action.fn = html_action_##action;                                \
    html__a_##action.next = html__module.actions;                              \
    html__module.actions = &html__a_##action;                                  \
  }                                                                            \
  static void html_action_##action(void)
#define HTML_CALL(action) html_action_##action()

/* HTML_START { ... } runs once, when the page is there and before it is
 * shown. Not again when code or page are reloaded. */
#define HTML_START                                                             \
  static void html__start(void);                                               \
  HTML__AT_START(start) { html__module.start = html__start; }                  \
  static void html__start(void)

/* What follows the action's name in the page: data-do="jump -10". 0 and ""
 * if there is nothing. For data-on="wheel: ..." the number is multiplied by
 * the notches, up positive. */
#define html_arg() (html__module.api->arg())
#define html_arg_text() (html__module.api->arg_text())
/* The index of the list item the action happened in, or -1. */
#define html_row() (html__module.api->row())
/* Not for this action after all: the key or the wheel does what it would
 * have done without it. */
#define html_pass() (html__module.api->pass())

/* --- the page -------------------------------------------------------------- */

/* Values that only the page has (data-toggle, data-set, data-value with a
 * name that is not in C), "player.time", and those of HTML_STATE as well.
 * The text is good until the next call. */
#define html_number(name) (html__module.api->number(name))
#define html_text(name) (html__module.api->text(name))
#define html_set_number(name, x) (html__module.api->set_number(name, x))
#define html_set_text(name, s) (html__module.api->set_text(name, s))
/* Shows a message (as printf) in the element with this id, starting its CSS
 * animation again. */
#define html_flash(...) (html__module.api->flash(__VA_ARGS__))
/* Opens the <dialog> (modal) or the popover with this id, and closes it. */
#define html_show(id) (html__module.api->show(id, 1))
#define html_hide(id) (html__module.api->show(id, 0))
/* Runs an action after so many milliseconds. From any thread: a thread that
 * has finished some work calls html_after(0, "loaded"). */
#define html_after(ms, action) (html__module.api->after(ms, action))
/* Closes the window. */
#define html_quit() (html__module.api->quit())
/* The ui_app (ui_app.h) underneath, for what is not here. */
#define html_app() (html__module.api->app())

/* --- audio and video ------------------------------------------------------- */

typedef struct html_media {
  int ready;         /* the file is open, or failed to */
  const char *error; /* what is wrong with it; NULL: nothing */
  int playing, has_video;
  const char *title, *artist; /* as the file says, or "" */
  double duration, time;      /* seconds */
} html_media;

/* For the <audio> or <video> with this id. */
#define html_media_of(id) (html__module.api->media(id))
#define html_play(id) (html__module.api->play(id, 1))
#define html_pause(id) (html__module.api->play(id, 0))
#define html_seek(id, seconds) (html__module.api->seek(id, seconds))
/* Finds out what a file is without playing it, one file after the other;
 * fn(path, media) follows. */
#define html_probe(path, fn) (html__module.api->probe(path, fn))

/* --- files ----------------------------------------------------------------- */

/* Room for a path. */
#define HTML_PATH 1024
/* fn(path, nth) for each file. `types` are endings: "mp3 flac"; "" for all. */
/* The system's file dialog. The page goes on; fn comes when it is closed. */
#define html_pick_files(title, types, fn)                                      \
  (html__module.api->pick_files(title, types, fn))
/* The files of a folder beside the page, by name. */
#define html_folder(dir, types, fn) (html__module.api->folder(dir, types, fn))
/* The files the program was started with. */
#define html_each_argument(fn) (html__module.api->each_argument(fn))

/* --- text ------------------------------------------------------------------ */

/* 83.4 -> "1:23" as data-as="clock" writes it. Good for the next 8 calls. */
#define html_clock(seconds) (html__module.api->clock(seconds))
/* "/music/A song.mp3" -> "A song". Good for the next 8 calls. */
#define html_name(path) (html__module.api->name(path))
/* Is `part` in `text`, capitals or not? "" is in everything. */
#define html_contains(text, part) (html__module.api->contains(text, part))
/* Copies text into a char array, cut where it ends, never inside a
 * character. */
#define html_copy(array, text)                                                 \
  (html__module.api->copy(array, sizeof(array), text))

/* --- underneath: nothing to use directly ------------------------------------- */

typedef struct html_field {
  const char *name;
  char type; /* i: signed, u: unsigned, f: float or double, b: _Bool,
                s: char array, p: pointer to text */
  int size;
  size_t at;
} html_field;

typedef struct html_table {
  const char *name;
  void *at;
  int is_pointer; /* `at` is that of a pointer to the items */
  size_t stride, size;
  void *count;
  char count_type;
  int count_size;
  const html_field *fields;
  int nfields;
  struct html_table *next;
} html_table;

typedef struct html_entry {
  const char *name;
  void (*fn)(void);
  struct html_entry *next;
} html_entry;

typedef struct html_api {
  double (*arg)(void);
  const char *(*arg_text)(void);
  int (*row)(void);
  void (*pass)(void);
  double (*number)(const char *name);
  const char *(*text)(const char *name);
  void (*set_number)(const char *name, double x);
  void (*set_text)(const char *name, const char *s);
  void (*flash)(const char *id, const char *format, ...);
  void (*show)(const char *id, int on);
  void (*after)(int ms, const char *action);
  void (*quit)(void);
  struct ui_app *(*app)(void);
  html_media (*media)(const char *id);
  void (*play)(const char *id, int on);
  void (*seek)(const char *id, double seconds);
  void (*probe)(const char *path, void (*fn)(const char *path, html_media m));
  void (*pick_files)(const char *title, const char *types,
                     void (*fn)(const char *path, int nth));
  void (*folder)(const char *folder, const char *types,
                 void (*fn)(const char *path, int nth));
  void (*each_argument)(void (*fn)(const char *path, int nth));
  const char *(*clock)(double seconds);
  const char *(*name)(const char *path);
  int (*contains)(const char *text, const char *part);
  void (*copy)(char *out, size_t size, const char *text);
} html_api;

typedef struct html_module {
  const html_api *api;
  html_table *states, *lists;
  html_entry *actions;
  void (*start)(void);
} html_module;

/* One for all the C files of an application, and functions that run when it
 * is loaded, to fill it. */
#if defined(_MSC_VER) && !defined(__clang__)
extern __declspec(selectany) html_module html__module = {0};
#pragma section(".CRT$XCU", read)
#define HTML__AT_START(name)                                                   \
  static void html__on_##name(void);                                           \
  __declspec(allocate(".CRT$XCU")) void (*html__run_##name)(void) =            \
      html__on_##name;                                                         \
  __pragma(comment(linker, "/include:html__run_" #name))                       \
  static void html__on_##name(void)
#else
__attribute__((weak)) html_module html__module;
#define HTML__AT_START(name)                                                   \
  __attribute__((constructor)) static void html__on_##name(void)
#endif

/* The letter for a variable's type. Whether it is an array is seen by the
 * type of its address. */
#define HTML__TYPE(x)                                                          \
  _Generic(&(x), char **: 'p', const char **: 'p', default: _Generic((x),      \
      _Bool: 'b', float: 'f', double: 'f', char *: 's', const char *: 's',     \
      unsigned char: 'u', unsigned short: 'u', unsigned: 'u',                  \
      unsigned long: 'u', unsigned long long: 'u', default: 'i'))
#define HTML__FIELD(var, field)                                                \
  {#field, HTML__TYPE((var).field), (int)sizeof((var).field),                  \
   offsetof(__typeof__(var), field)},

#define HTML__PICK(_1, _2, _3, _4, _5, _6, _7, _8, _9, _10, _11, _12, _13, \
  _14, _15, _16, _17, _18, _19, _20, _21, _22, _23, _24, _25, _26, _27, _28, \
  _29, _30, _31, _32, _33, _34, _35, _36, _37, _38, _39, _40, _41, _42, _43, \
  _44, _45, _46, _47, _48, _49, _50, _51, _52, _53, _54, _55, _56, _57, _58, \
  _59, _60, _61, _62, _63, _64, n, ...) n
#define HTML__EACH(v, ...) HTML__PICK(__VA_ARGS__, HTML__E64, HTML__E63, \
  HTML__E62, HTML__E61, HTML__E60, HTML__E59, HTML__E58, HTML__E57, \
  HTML__E56, HTML__E55, HTML__E54, HTML__E53, HTML__E52, HTML__E51, \
  HTML__E50, HTML__E49, HTML__E48, HTML__E47, HTML__E46, HTML__E45, \
  HTML__E44, HTML__E43, HTML__E42, HTML__E41, HTML__E40, HTML__E39, \
  HTML__E38, HTML__E37, HTML__E36, HTML__E35, HTML__E34, HTML__E33, \
  HTML__E32, HTML__E31, HTML__E30, HTML__E29, HTML__E28, HTML__E27, \
  HTML__E26, HTML__E25, HTML__E24, HTML__E23, HTML__E22, HTML__E21, \
  HTML__E20, HTML__E19, HTML__E18, HTML__E17, HTML__E16, HTML__E15, \
  HTML__E14, HTML__E13, HTML__E12, HTML__E11, HTML__E10, HTML__E9, HTML__E8, \
  HTML__E7, HTML__E6, HTML__E5, HTML__E4, HTML__E3, HTML__E2, HTML__E1, \
  0)(v, __VA_ARGS__)
#define HTML__E1(v, f) HTML__FIELD(v, f)
#define HTML__E2(v, f, ...) HTML__FIELD(v, f) HTML__E1(v, __VA_ARGS__)
#define HTML__E3(v, f, ...) HTML__FIELD(v, f) HTML__E2(v, __VA_ARGS__)
#define HTML__E4(v, f, ...) HTML__FIELD(v, f) HTML__E3(v, __VA_ARGS__)
#define HTML__E5(v, f, ...) HTML__FIELD(v, f) HTML__E4(v, __VA_ARGS__)
#define HTML__E6(v, f, ...) HTML__FIELD(v, f) HTML__E5(v, __VA_ARGS__)
#define HTML__E7(v, f, ...) HTML__FIELD(v, f) HTML__E6(v, __VA_ARGS__)
#define HTML__E8(v, f, ...) HTML__FIELD(v, f) HTML__E7(v, __VA_ARGS__)
#define HTML__E9(v, f, ...) HTML__FIELD(v, f) HTML__E8(v, __VA_ARGS__)
#define HTML__E10(v, f, ...) HTML__FIELD(v, f) HTML__E9(v, __VA_ARGS__)
#define HTML__E11(v, f, ...) HTML__FIELD(v, f) HTML__E10(v, __VA_ARGS__)
#define HTML__E12(v, f, ...) HTML__FIELD(v, f) HTML__E11(v, __VA_ARGS__)
#define HTML__E13(v, f, ...) HTML__FIELD(v, f) HTML__E12(v, __VA_ARGS__)
#define HTML__E14(v, f, ...) HTML__FIELD(v, f) HTML__E13(v, __VA_ARGS__)
#define HTML__E15(v, f, ...) HTML__FIELD(v, f) HTML__E14(v, __VA_ARGS__)
#define HTML__E16(v, f, ...) HTML__FIELD(v, f) HTML__E15(v, __VA_ARGS__)
#define HTML__E17(v, f, ...) HTML__FIELD(v, f) HTML__E16(v, __VA_ARGS__)
#define HTML__E18(v, f, ...) HTML__FIELD(v, f) HTML__E17(v, __VA_ARGS__)
#define HTML__E19(v, f, ...) HTML__FIELD(v, f) HTML__E18(v, __VA_ARGS__)
#define HTML__E20(v, f, ...) HTML__FIELD(v, f) HTML__E19(v, __VA_ARGS__)
#define HTML__E21(v, f, ...) HTML__FIELD(v, f) HTML__E20(v, __VA_ARGS__)
#define HTML__E22(v, f, ...) HTML__FIELD(v, f) HTML__E21(v, __VA_ARGS__)
#define HTML__E23(v, f, ...) HTML__FIELD(v, f) HTML__E22(v, __VA_ARGS__)
#define HTML__E24(v, f, ...) HTML__FIELD(v, f) HTML__E23(v, __VA_ARGS__)
#define HTML__E25(v, f, ...) HTML__FIELD(v, f) HTML__E24(v, __VA_ARGS__)
#define HTML__E26(v, f, ...) HTML__FIELD(v, f) HTML__E25(v, __VA_ARGS__)
#define HTML__E27(v, f, ...) HTML__FIELD(v, f) HTML__E26(v, __VA_ARGS__)
#define HTML__E28(v, f, ...) HTML__FIELD(v, f) HTML__E27(v, __VA_ARGS__)
#define HTML__E29(v, f, ...) HTML__FIELD(v, f) HTML__E28(v, __VA_ARGS__)
#define HTML__E30(v, f, ...) HTML__FIELD(v, f) HTML__E29(v, __VA_ARGS__)
#define HTML__E31(v, f, ...) HTML__FIELD(v, f) HTML__E30(v, __VA_ARGS__)
#define HTML__E32(v, f, ...) HTML__FIELD(v, f) HTML__E31(v, __VA_ARGS__)
#define HTML__E33(v, f, ...) HTML__FIELD(v, f) HTML__E32(v, __VA_ARGS__)
#define HTML__E34(v, f, ...) HTML__FIELD(v, f) HTML__E33(v, __VA_ARGS__)
#define HTML__E35(v, f, ...) HTML__FIELD(v, f) HTML__E34(v, __VA_ARGS__)
#define HTML__E36(v, f, ...) HTML__FIELD(v, f) HTML__E35(v, __VA_ARGS__)
#define HTML__E37(v, f, ...) HTML__FIELD(v, f) HTML__E36(v, __VA_ARGS__)
#define HTML__E38(v, f, ...) HTML__FIELD(v, f) HTML__E37(v, __VA_ARGS__)
#define HTML__E39(v, f, ...) HTML__FIELD(v, f) HTML__E38(v, __VA_ARGS__)
#define HTML__E40(v, f, ...) HTML__FIELD(v, f) HTML__E39(v, __VA_ARGS__)
#define HTML__E41(v, f, ...) HTML__FIELD(v, f) HTML__E40(v, __VA_ARGS__)
#define HTML__E42(v, f, ...) HTML__FIELD(v, f) HTML__E41(v, __VA_ARGS__)
#define HTML__E43(v, f, ...) HTML__FIELD(v, f) HTML__E42(v, __VA_ARGS__)
#define HTML__E44(v, f, ...) HTML__FIELD(v, f) HTML__E43(v, __VA_ARGS__)
#define HTML__E45(v, f, ...) HTML__FIELD(v, f) HTML__E44(v, __VA_ARGS__)
#define HTML__E46(v, f, ...) HTML__FIELD(v, f) HTML__E45(v, __VA_ARGS__)
#define HTML__E47(v, f, ...) HTML__FIELD(v, f) HTML__E46(v, __VA_ARGS__)
#define HTML__E48(v, f, ...) HTML__FIELD(v, f) HTML__E47(v, __VA_ARGS__)
#define HTML__E49(v, f, ...) HTML__FIELD(v, f) HTML__E48(v, __VA_ARGS__)
#define HTML__E50(v, f, ...) HTML__FIELD(v, f) HTML__E49(v, __VA_ARGS__)
#define HTML__E51(v, f, ...) HTML__FIELD(v, f) HTML__E50(v, __VA_ARGS__)
#define HTML__E52(v, f, ...) HTML__FIELD(v, f) HTML__E51(v, __VA_ARGS__)
#define HTML__E53(v, f, ...) HTML__FIELD(v, f) HTML__E52(v, __VA_ARGS__)
#define HTML__E54(v, f, ...) HTML__FIELD(v, f) HTML__E53(v, __VA_ARGS__)
#define HTML__E55(v, f, ...) HTML__FIELD(v, f) HTML__E54(v, __VA_ARGS__)
#define HTML__E56(v, f, ...) HTML__FIELD(v, f) HTML__E55(v, __VA_ARGS__)
#define HTML__E57(v, f, ...) HTML__FIELD(v, f) HTML__E56(v, __VA_ARGS__)
#define HTML__E58(v, f, ...) HTML__FIELD(v, f) HTML__E57(v, __VA_ARGS__)
#define HTML__E59(v, f, ...) HTML__FIELD(v, f) HTML__E58(v, __VA_ARGS__)
#define HTML__E60(v, f, ...) HTML__FIELD(v, f) HTML__E59(v, __VA_ARGS__)
#define HTML__E61(v, f, ...) HTML__FIELD(v, f) HTML__E60(v, __VA_ARGS__)
#define HTML__E62(v, f, ...) HTML__FIELD(v, f) HTML__E61(v, __VA_ARGS__)
#define HTML__E63(v, f, ...) HTML__FIELD(v, f) HTML__E62(v, __VA_ARGS__)
#define HTML__E64(v, f, ...) HTML__FIELD(v, f) HTML__E63(v, __VA_ARGS__)

#endif /* HTML_H */
