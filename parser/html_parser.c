#include "html_parser.h"

#include <lexbor/html/interfaces/document.h>
#include <lexbor/html/serialize.h>

#include <stdlib.h>
#include <string.h>

struct html_document {
  lxb_html_document_t *document;
  lxb_char_t *source; /* owned copy, NUL-terminated for convenience */
  size_t source_size;
  lxb_status_t backend_status; /* last failing lexbor status */
  int parsed;
};

html_status html_init(const char *source, size_t size, html_document **out) {
  if (out == NULL)
    return HTML_ERR_INVALID_ARG;
  *out = NULL;
  if (source == NULL)
    return HTML_ERR_INVALID_ARG;

  html_document *html = calloc(1, sizeof *html);
  if (html == NULL)
    return HTML_ERR_NOMEM;

  html->source = malloc(size + 1);
  if (html->source == NULL) {
    free(html);
    return HTML_ERR_NOMEM;
  }
  memcpy(html->source, source, size);
  html->source[size] = '\0';
  html->source_size = size;

  html->document = lxb_html_document_create();
  if (html->document == NULL) {
    free(html->source);
    free(html);
    return HTML_ERR_NOMEM;
  }

  *out = html;
  return HTML_OK;
}

static html_status fail(html_document *html, lxb_status_t status) {
  html->backend_status = status;
  html->parsed = 0;
  return status == LXB_STATUS_ERROR_MEMORY_ALLOCATION ? HTML_ERR_NOMEM
                                                      : HTML_ERR_PARSE;
}

html_status html_parse(html_document *html) {
  if (html == NULL)
    return HTML_ERR_INVALID_ARG;

  /* lexbor's parse resets a previously parsed document, so re-parsing is
   * safe. On failure the document stays owned by `html`; html_destroy frees
   * it exactly once. */
  lxb_status_t status = lxb_html_document_parse(html->document, html->source,
                                                html->source_size);
  if (status != LXB_STATUS_OK)
    return fail(html, status);

  html->backend_status = LXB_STATUS_OK;
  html->parsed = 1;
  return HTML_OK;
}

typedef struct {
  html_write_fn write;
  void *userdata;
} serialize_ctx;

static lxb_status_t serialize_cb(const lxb_char_t *data, size_t len,
                                 void *ctx) {
  serialize_ctx *c = ctx;
  return c->write((const char *)data, len, c->userdata) == 0
             ? LXB_STATUS_OK
             : LXB_STATUS_STOP;
}

html_status html_serialize(const html_document *html, html_write_fn write,
                           void *userdata) {
  if (html == NULL || write == NULL)
    return HTML_ERR_INVALID_ARG;
  if (!html->parsed)
    return HTML_ERR_STATE;

  serialize_ctx ctx = {write, userdata};
  lxb_status_t status = lxb_html_serialize_tree_cb(
      lxb_dom_interface_node(html->document), serialize_cb, &ctx);
  if (status == LXB_STATUS_STOP)
    return HTML_ERR_IO;
  return status == LXB_STATUS_OK ? HTML_OK : HTML_ERR_PARSE;
}

static int stream_write(const char *data, size_t len, void *userdata) {
  return fwrite(data, 1, len, (FILE *)userdata) == len ? 0 : -1;
}

html_status html_dump(const html_document *html, FILE *stream) {
  if (html == NULL || stream == NULL)
    return HTML_ERR_INVALID_ARG;
  html_status st = html_serialize(html, stream_write, stream);
  if (st != HTML_OK)
    return st;
  if (fputc('\n', stream) == EOF || fflush(stream) != 0)
    return HTML_ERR_IO;
  return HTML_OK;
}

unsigned int html_backend_status(const html_document *html) {
  return html ? (unsigned int)html->backend_status : 0u;
}

const char *html_status_str(html_status status) {
  switch (status) {
  case HTML_OK:
    return "ok";
  case HTML_ERR_INVALID_ARG:
    return "invalid argument";
  case HTML_ERR_NOMEM:
    return "out of memory";
  case HTML_ERR_STATE:
    return "document not parsed";
  case HTML_ERR_PARSE:
    return "parse error";
  case HTML_ERR_IO:
    return "write error";
  }
  return "unknown error";
}

void html_destroy(html_document *html) {
  if (html == NULL)
    return;
  lxb_html_document_destroy(html->document);
  free(html->source);
  free(html);
}
