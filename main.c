#include "html_parser.h"

#include <stdio.h>
#include <string.h>

int main(void) {
  static const char source[] = "<div>Hello, world!</div>";

  html_document *html = NULL;
  html_status status = html_init(source, strlen(source), &html);
  if (status == HTML_OK)
    status = html_parse(html);
  if (status == HTML_OK)
    status = html_dump(html, stdout);

  if (status != HTML_OK)
    fprintf(stderr, "html: %s (backend status %u)\n", html_status_str(status),
            html_backend_status(html));

  html_destroy(html);
  return status == HTML_OK ? 0 : 1;
}
