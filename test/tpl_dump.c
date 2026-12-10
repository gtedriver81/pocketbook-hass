/* Gibt das HA-Template zu einem Layout aus (Test/Entwicklung). */
#include "../src/render.h"
#include "../src/iv.h"
#include <stdio.h>
#include <stdlib.h>
iv_api iv;
int main(int argc, char **argv)
{
    FILE *f = fopen(argc > 1 ? argv[1] : "test/layout.json", "r");
    if (!f) return 1;
    static char buf[65536];
    buf[fread(buf, 1, sizeof buf - 1, f)] = 0;
    jv *l = json_parse(buf);
    if (!l) { fprintf(stderr, "Layout ist kein gültiges JSON\n"); return 1; }
    char *t = hf_template(l, argc > 2 ? argv[2] : NULL);
    fputs(t, stdout);
    free(t); json_free(l);
    return 0;
}
