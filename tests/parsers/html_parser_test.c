#include "html_parser.h"
#include "ut.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Growable buffer that collects serializer output. */
typedef struct {
  char *data;
  size_t len, cap;
  int fail_after; /* >0: return an error on that call, for error-path tests */
  int calls;
} sink;

static int sink_write(const char *data, size_t len, void *userdata) {
  sink *s = userdata;
  if (s->fail_after > 0 && ++s->calls >= s->fail_after)
    return -1;
  if (s->len + len + 1 > s->cap) {
    size_t cap = s->cap ? s->cap : 64;
    while (cap < s->len + len + 1)
      cap *= 2;
    char *p = realloc(s->data, cap);
    if (p == NULL)
      return -1;
    s->data = p;
    s->cap = cap;
  }
  memcpy(s->data + s->len, data, len);
  s->len += len;
  s->data[s->len] = '\0';
  return 0;
}

static void sink_free(sink *s) {
  free(s->data);
  memset(s, 0, sizeof *s);
}

static const char *serialized(html_document *doc, sink *s) {
  UT_ASSERT_EQ_INT(HTML_OK, html_serialize(doc, sink_write, s));
  return s->data ? s->data : "";
}

UT_TEST(init_rejects_null_source) {
  html_document *doc = (html_document *)(uintptr_t)1;
  UT_ASSERT_EQ_INT(HTML_ERR_INVALID_ARG, html_init(NULL, 3, &doc));
  UT_ASSERT_NULL(doc);
}

UT_TEST(init_rejects_null_out) {
  UT_ASSERT_EQ_INT(HTML_ERR_INVALID_ARG, html_init("<p>", 3, NULL));
}

UT_TEST(parse_and_serialize_reject_null) {
  sink s = {0};
  UT_ASSERT_EQ_INT(HTML_ERR_INVALID_ARG, html_parse(NULL));
  UT_ASSERT_EQ_INT(HTML_ERR_INVALID_ARG, html_serialize(NULL, sink_write, &s));
  UT_ASSERT_EQ_INT(HTML_ERR_INVALID_ARG, html_dump(NULL, stdout));
}

UT_TEST(destroy_accepts_null) { html_destroy(NULL); }

UT_TEST(serialize_before_parse_is_an_error) {
  html_document *doc = NULL;
  sink s = {0};
  UT_ASSERT_EQ_INT(HTML_OK, html_init("<p>x</p>", 8, &doc));
  UT_ASSERT_EQ_INT(HTML_ERR_STATE, html_serialize(doc, sink_write, &s));
  html_destroy(doc);
}

/* Regression: html_parse used to feed the struct pointer to lexbor instead of
 * the source bytes, so the document never contained the markup. */
UT_TEST(parses_the_source_bytes) {
  static const char src[] = "<div>Hello, world!</div>";
  html_document *doc = NULL;
  sink s = {0};
  UT_ASSERT_EQ_INT(HTML_OK, html_init(src, strlen(src), &doc));
  UT_ASSERT_EQ_INT(HTML_OK, html_parse(doc));
  UT_ASSERT_EQ_STR(
      "<html><head></head><body><div>Hello, world!</div></body></html>",
      serialized(doc, &s));
  sink_free(&s);
  html_destroy(doc);
}

/* Regression: the source was printed with %s although it is not required to
 * be NUL-terminated. Only `size` bytes may be read. */
UT_TEST(reads_only_size_bytes_of_unterminated_source) {
  char src[14];
  memcpy(src, "<p>abc</p>XXXX", sizeof src); /* no terminator */
  html_document *doc = NULL;
  sink s = {0};
  UT_ASSERT_EQ_INT(HTML_OK, html_init(src, 10, &doc));
  UT_ASSERT_EQ_INT(HTML_OK, html_parse(doc));
  UT_ASSERT_EQ_STR("<html><head></head><body><p>abc</p></body></html>",
                   serialized(doc, &s));
  sink_free(&s);
  html_destroy(doc);
}

UT_TEST(init_copies_the_source) {
  char src[] = "<b>one</b>";
  html_document *doc = NULL;
  sink s = {0};
  UT_ASSERT_EQ_INT(HTML_OK, html_init(src, strlen(src), &doc));
  memcpy(src, "<i>two</i>", sizeof src); /* caller reuses its buffer */
  UT_ASSERT_EQ_INT(HTML_OK, html_parse(doc));
  UT_ASSERT_EQ_STR("<html><head></head><body><b>one</b></body></html>",
                   serialized(doc, &s));
  sink_free(&s);
  html_destroy(doc);
}

UT_TEST(empty_source_gives_empty_document) {
  html_document *doc = NULL;
  sink s = {0};
  UT_ASSERT_EQ_INT(HTML_OK, html_init("", 0, &doc));
  UT_ASSERT_EQ_INT(HTML_OK, html_parse(doc));
  UT_ASSERT_EQ_STR("<html><head></head><body></body></html>",
                   serialized(doc, &s));
  sink_free(&s);
  html_destroy(doc);
}

UT_TEST(parsing_twice_is_idempotent) {
  static const char src[] = "<ul><li>a<li>b</ul>";
  html_document *doc = NULL;
  sink first = {0}, second = {0};
  UT_ASSERT_EQ_INT(HTML_OK, html_init(src, strlen(src), &doc));
  UT_ASSERT_EQ_INT(HTML_OK, html_parse(doc));
  serialized(doc, &first);
  UT_ASSERT_EQ_INT(HTML_OK, html_parse(doc));
  UT_ASSERT_EQ_STR(first.data, serialized(doc, &second));
  sink_free(&first);
  sink_free(&second);
  html_destroy(doc);
}

UT_TEST(serialize_propagates_writer_errors) {
  html_document *doc = NULL;
  sink s = {0};
  s.fail_after = 1;
  UT_ASSERT_EQ_INT(HTML_OK, html_init("<p>x</p>", 8, &doc));
  UT_ASSERT_EQ_INT(HTML_OK, html_parse(doc));
  UT_ASSERT_EQ_INT(HTML_ERR_IO, html_serialize(doc, sink_write, &s));
  sink_free(&s);
  html_destroy(doc);
}

UT_TEST(dump_writes_to_stream) {
  html_document *doc = NULL;
  char buf[128] = {0};
  FILE *f = tmpfile();
  UT_ASSERT_NOT_NULL(f);
  UT_ASSERT_EQ_INT(HTML_OK, html_init("<p>x</p>", 8, &doc));
  UT_ASSERT_EQ_INT(HTML_OK, html_parse(doc));
  UT_ASSERT_EQ_INT(HTML_OK, html_dump(doc, f));
  rewind(f);
  size_t n = fread(buf, 1, sizeof buf - 1, f);
  fclose(f);
  html_destroy(doc);
  buf[n] = '\0';
  UT_ASSERT_EQ_STR("<html><head></head><body><p>x</p></body></html>\n", buf);
}

UT_TEST(status_strings_are_defined) {
  for (int st = HTML_OK; st <= HTML_ERR_IO; ++st) {
    const char *msg = html_status_str((html_status)st);
    UT_ASSERT_NOT_NULL(msg);
    UT_ASSERT(msg[0] != '\0');
  }
  UT_ASSERT_EQ_STR("unknown error", html_status_str((html_status)999));
}

int main(void) {
  static const ut_case cases[] = {
      UT_CASE(init_rejects_null_source),
      UT_CASE(init_rejects_null_out),
      UT_CASE(parse_and_serialize_reject_null),
      UT_CASE(destroy_accepts_null),
      UT_CASE(serialize_before_parse_is_an_error),
      UT_CASE(parses_the_source_bytes),
      UT_CASE(reads_only_size_bytes_of_unterminated_source),
      UT_CASE(init_copies_the_source),
      UT_CASE(empty_source_gives_empty_document),
      UT_CASE(parsing_twice_is_idempotent),
      UT_CASE(serialize_propagates_writer_errors),
      UT_CASE(dump_writes_to_stream),
      UT_CASE(status_strings_are_defined),
  };
  return ut_run("html_parser", cases, UT_COUNT(cases));
}
