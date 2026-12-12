/*
 * html_parser.h - parse an HTML document from memory.
 *
 * lexbor does the parsing but is an implementation detail: no lexbor type
 * appears in this header. All functions report errors through html_status and
 * never print or exit.
 */
#ifndef HTML_PARSER_H
#define HTML_PARSER_H

#include <stddef.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum html_status {
  HTML_OK = 0,
  HTML_ERR_INVALID_ARG, /* a required argument was NULL */
  HTML_ERR_NOMEM,       /* an allocation failed */
  HTML_ERR_STATE,       /* the call is not valid yet (e.g. not parsed) */
  HTML_ERR_PARSE,       /* the parser failed; see html_backend_status() */
  HTML_ERR_IO           /* the writer callback or stream reported an error */
} html_status;

/* Opaque document handle. */
typedef struct html_document html_document;

/* Output callback used by html_serialize. Return 0 to continue, any other
 * value to stop (html_serialize then returns HTML_ERR_IO). */
typedef int (*html_write_fn)(const char *data, size_t len, void *userdata);

/* Creates a document from `size` bytes of `source`. The bytes are copied, so
 * the caller may free or reuse `source` immediately; it does not need to be
 * NUL-terminated. On failure *out is set to NULL. */
html_status html_init(const char *source, size_t size, html_document **out);

/* Parses (or re-parses) the document's source. */
html_status html_parse(html_document *html);

/* Streams the parsed tree as HTML through `write`. */
html_status html_serialize(const html_document *html, html_write_fn write,
                           void *userdata);

/* Writes the parsed tree to `stream`, followed by a newline. */
html_status html_dump(const html_document *html, FILE *stream);

/* The parser backend's status code from the last failing call (0 when none).
 * For diagnostics only; values are backend specific. */
unsigned int html_backend_status(const html_document *html);

/* Human-readable description of a status code. Never NULL. */
const char *html_status_str(html_status status);

/* Frees the document. Accepts NULL. */
void html_destroy(html_document *html);

#ifdef __cplusplus
}
#endif

#endif /* HTML_PARSER_H */
