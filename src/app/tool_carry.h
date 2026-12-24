/*
 * tool_carry.h - takes the data of an application over to its newly compiled
 * code (htmlui dev).
 */
#ifndef TOOL_CARRY_H
#define TOOL_CARRY_H

#include "html.h"

/* For each HTML_STATE and HTML_LIST of `to` that `from` has too: all of the
 * variable if the fields listed are laid out the same, else field by field,
 * by name. A list behind a pointer whose items have changed starts empty.
 * `from` must stay loaded: its texts may be pointed to. */
void html_carry(const html_module *from, html_module *to);

#endif /* TOOL_CARRY_H */
