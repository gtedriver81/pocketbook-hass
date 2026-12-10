#include "json.h"
#include <stdlib.h>
#include <string.h>

typedef struct { const char *p; int depth; } P;

static void ws(P *p) { while (*p->p == ' ' || *p->p == '\t' || *p->p == '\n' || *p->p == '\r') p->p++; }

static jv *mk(int type) { jv *v = calloc(1, sizeof(jv)); if (v) v->type = type; return v; }

static int hex4(const char *s, unsigned *out)
{
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        char c = s[i]; v <<= 4;
        if (c >= '0' && c <= '9') v |= c - '0';
        else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
        else return -1;
    }
    *out = v; return 0;
}

static int put_utf8(char *o, unsigned cp)
{
    if (cp < 0x80) { o[0] = cp; return 1; }
    if (cp < 0x800) { o[0] = 0xC0 | (cp >> 6); o[1] = 0x80 | (cp & 0x3F); return 2; }
    if (cp < 0x10000) { o[0] = 0xE0 | (cp >> 12); o[1] = 0x80 | ((cp >> 6) & 0x3F); o[2] = 0x80 | (cp & 0x3F); return 3; }
    o[0] = 0xF0 | (cp >> 18); o[1] = 0x80 | ((cp >> 12) & 0x3F); o[2] = 0x80 | ((cp >> 6) & 0x3F); o[3] = 0x80 | (cp & 0x3F); return 4;
}

static char *pstring(P *p)
{
    if (*p->p != '"') return NULL;
    p->p++;
    /* Ergebnis ist nie länger als die Quelle */
    const char *e = p->p; size_t n = 0;
    while (*e && *e != '"') { if (*e == '\\' && e[1]) e++; e++; n++; }
    char *out = malloc(4 * n + 8), *o = out;
    if (!out) return NULL;
    while (*p->p && *p->p != '"') {
        char c = *p->p++;
        if (c != '\\') { *o++ = c; continue; }
        c = *p->p++;
        switch (c) {
        case 'n': *o++ = '\n'; break;
        case 't': *o++ = '\t'; break;
        case 'r': *o++ = '\r'; break;
        case 'b': *o++ = '\b'; break;
        case 'f': *o++ = '\f'; break;
        case 'u': {
            unsigned cp, lo;
            if (hex4(p->p, &cp)) { free(out); return NULL; }
            p->p += 4;
            if (cp >= 0xD800 && cp < 0xDC00 && p->p[0] == '\\' && p->p[1] == 'u' && !hex4(p->p + 2, &lo)) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                p->p += 6;
            }
            o += put_utf8(o, cp);
            break;
        }
        case 0: free(out); return NULL;
        default: *o++ = c;
        }
    }
    if (*p->p != '"') { free(out); return NULL; }
    p->p++;
    *o = 0;
    return out;
}

static jv *pvalue(P *p);

static jv *pcontainer(P *p, int obj)
{
    jv *v = mk(obj ? J_OBJ : J_ARR), **tail;
    if (!v) return NULL;
    tail = &v->child;
    p->p++; ws(p);
    if (*p->p == (obj ? '}' : ']')) { p->p++; return v; }
    for (;;) {
        char *key = NULL;
        ws(p);
        if (obj) {
            key = pstring(p);
            if (!key) goto fail;
            ws(p);
            if (*p->p != ':') { free(key); goto fail; }
            p->p++;
        }
        jv *c = pvalue(p);
        if (!c) { free(key); goto fail; }
        c->key = key;
        *tail = c; tail = &c->next;
        ws(p);
        if (*p->p == ',') { p->p++; continue; }
        if (*p->p == (obj ? '}' : ']')) { p->p++; return v; }
        goto fail;
    }
fail:
    json_free(v);
    return NULL;
}

static jv *pvalue(P *p)
{
    ws(p);
    if (++p->depth > 64) return NULL;
    jv *v = NULL;
    const char *s = p->p;
    if (*s == '{' || *s == '[') v = pcontainer(p, *s == '{');
    else if (*s == '"') { char *str = pstring(p); if (str && (v = mk(J_STR))) v->str = str; else free(str); }
    else if (!strncmp(s, "true", 4)) { v = mk(J_BOOL); if (v) v->num = 1; p->p += 4; }
    else if (!strncmp(s, "false", 5)) { v = mk(J_BOOL); p->p += 5; }
    else if (!strncmp(s, "null", 4)) { v = mk(J_NULL); p->p += 4; }
    else if (*s == '-' || (*s >= '0' && *s <= '9')) {
        char *end; double d = strtod(s, &end);
        if (end != s && (v = mk(J_NUM))) { v->num = d; p->p = end; }
    }
    p->depth--;
    return v;
}

jv *json_parse(const char *text)
{
    if (!text) return NULL;
    P p = { text, 0 };
    jv *v = pvalue(&p);
    if (!v) return NULL;
    ws(&p);
    if (*p.p) { json_free(v); return NULL; }
    return v;
}

void json_free(jv *v)
{
    while (v) {
        jv *n = v->next;
        json_free(v->child);
        free(v->str); free(v->key); free(v);
        v = n;
    }
}

jv *json_get(const jv *o, const char *key)
{
    if (!o || o->type != J_OBJ) return NULL;
    for (jv *c = o->child; c; c = c->next) if (c->key && !strcmp(c->key, key)) return c;
    return NULL;
}

jv *json_at(const jv *a, int i)
{
    if (!a || (a->type != J_ARR && a->type != J_OBJ)) return NULL;
    jv *c = a->child;
    while (c && i-- > 0) c = c->next;
    return c;
}

int json_len(const jv *a)
{
    int n = 0;
    if (a && (a->type == J_ARR || a->type == J_OBJ)) for (jv *c = a->child; c; c = c->next) n++;
    return n;
}

const char *json_str(const jv *v, const char *def)
{
    return (v && v->type == J_STR) ? v->str : def;
}

int json_isnum(const jv *v)
{
    if (!v) return 0;
    if (v->type == J_NUM) return 1;
    if (v->type == J_STR && v->str[0]) { char *e; strtod(v->str, &e); return *e == 0; }
    return 0;
}

double json_num(const jv *v, double def)
{
    if (!v) return def;
    if (v->type == J_NUM || v->type == J_BOOL) return v->num;
    if (json_isnum(v)) return strtod(v->str, NULL);
    return def;
}

void json_escape(char *buf, int cap, const char *s)
{
    int n = strlen(buf);
    #define PUT(c) do { if (n < cap - 1) buf[n++] = (c); } while (0)
    PUT('"');
    for (; *s; s++) {
        unsigned char c = *s;
        if (c == '"' || c == '\\') { PUT('\\'); PUT(c); }
        else if (c == '\n') { PUT('\\'); PUT('n'); }
        else if (c == '\r') { PUT('\\'); PUT('r'); }
        else if (c == '\t') { PUT('\\'); PUT('t'); }
        else if (c < 0x20) { /* weglassen */ }
        else PUT(c);
    }
    PUT('"');
    buf[n] = 0;
    #undef PUT
}
