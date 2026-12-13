/*
 * textedit.h - the editing model of a text field: UTF-8 text, a caret
 * and a selection (anchor .. caret), edits and caret moves by character
 * (a code point with the combining marks, variation selectors and
 * zero-width joins that follow it) or by word.
 *
 * Positions are byte offsets, always on a character boundary. Edits
 * replace the selection. A single-line model turns line breaks and tabs
 * in inserted text into spaces and drops other control characters.
 */
#ifndef UI_TEXTEDIT_H
#define UI_TEXTEDIT_H

#include <stddef.h>

typedef struct textedit {
  char *text; /* NUL-terminated */
  size_t len, cap;
  size_t caret, anchor; /* the selection is between them */
  size_t max_chars;     /* code points; 0: no limit */
  int multiline;
} textedit;

void te_init(textedit *te, int multiline);
void te_free(textedit *te);

/* Replaces the text; the caret goes to the end, nothing selected.
 * Returns 0 when out of memory (the text is unchanged). */
int te_set(textedit *te, const char *utf8, size_t len);

/* Replaces the selection with `utf8` (cut to fit max_chars); returns 1
 * if the text changed. Invalid UTF-8 bytes become U+FFFD. */
int te_insert(textedit *te, const char *utf8, size_t len);

/* Backspace (dir -1) or Delete (+1): the selection if there is one, else
 * the character (or word) before / after the caret. Returns 1 if the
 * text changed. */
int te_delete(textedit *te, int dir, int word);

/* Moves the caret one character (or word) left (-1) or right (+1).
 * Without `extend` an existing selection collapses to its start / end. */
void te_move(textedit *te, int dir, int word, int extend);
/* Puts the caret at `pos` (snapped to a character boundary). */
void te_set_caret(textedit *te, size_t pos, int extend);
void te_select_all(textedit *te);

/* The selection [*start, *end); 0 when it is empty. */
int te_selection(const textedit *te, size_t *start, size_t *end);

/* Character boundaries next to `pos`. */
size_t te_next(const textedit *te, size_t pos);
size_t te_prev(const textedit *te, size_t pos);

/* Code points in the text. */
size_t te_chars(const textedit *te);

#endif /* UI_TEXTEDIT_H */
