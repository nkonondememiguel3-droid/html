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

    domDocument *doc = nullptr;
    domStatus st = argc > 1 ? domLoadFile (argv[1], &doc)
                             : domParse (snippet, strlen (snippet), &doc);
    if (st == DOM_OK)
        st = domSerialize (domRoot (doc), write_stdout, NULL);

    if (st == DOM_OK && (fputc ('\n', stdout) == EOF || fflush (stdout) != 0))
        st = DOM_ERR_IO;

    if (st != DOM_OK)
        fprintf (stderr, "html: %s%s%s\n", argc > 1 ? argv[1] : "",
                 argc > 1 ? ": " : "", domStatusStr (st));

    domDestroy (doc);
    return st == DOM_OK ? 0 : 1;
}

