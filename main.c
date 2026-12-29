#include "dom.h"

#include <stdio.h>
#include <string.h>

static int
write_stdout (const char data[static 1], size_t len,
              __attribute__ ((unused)) void *userdata)
{
    return fwrite (data, 1, len, stdout) == len ? 0 : -1;
}

int
main (int argc, char **argv)
{
    static const char snippet[] = "<div>Hello, world!</div>\n";

    dom_document *doc = nullptr;
    dom_status st = argc > 1 ? dom_load_file (argv[1], &doc)
                             : dom_parse (snippet, strlen (snippet), &doc);
    if (st == DOM_OK)
        st = dom_serialize (dom_root (doc), write_stdout, NULL);

    if (st == DOM_OK && (fputc ('\n', stdout) == EOF || fflush (stdout) != 0))
        st = DOM_ERR_IO;

    if (st != DOM_OK)
        fprintf (stderr, "html: %s%s%s\n", argc > 1 ? argv[1] : "",
                 argc > 1 ? ": " : "", dom_status_str (st));

    dom_destroy (doc);
    return st == DOM_OK ? 0 : 1;
}

