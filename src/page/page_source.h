/*
 * page_source.h - the HTML file as it is on disk now, to say where in it a
 * mistake is. Internal.
 */
#ifndef UI_PAGE_SOURCE_H
#define UI_PAGE_SOURCE_H

#include "page.h"

/* Its text, to free with ui_mem_free, or NULL; *name is the file's name. */
char *page__source(const page *page, const char **name);

#endif /* UI_PAGE_SOURCE_H */
