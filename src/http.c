/*
 * HTTP-Client für die HA-REST-API.
 *  - http://  : eigene Socket-Implementierung (HTTP/1.0, keine Abhängigkeiten)
 *  - https:// : libcurl der PocketBook-Firmware per dlopen (falls vorhanden)
 */
#include "http.h"
#include <dlfcn.h>
#include <errno.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define TIMEOUT_S 15
#define MAX_BODY (1024 * 1024)

/* ---------- Puffer ---------- */
typedef struct { char *d; size_t n, cap; } buf;

static int buf_add(buf *b, const char *s, size_t n)
{
    if (b->n + n + 1 > MAX_BODY) return -1;
    if (b->n + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 4096;
        while (cap < b->n + n + 1) cap *= 2;
        char *d = realloc(b->d, cap);
        if (!d) return -1;
        b->d = d; b->cap = cap;
    }
    memcpy(b->d + b->n, s, n);
    b->n += n;
    b->d[b->n] = 0;
    return 0;
}

/* ---------- http:// über Sockets ---------- */
static int tcp_connect(const char *host, const char *port, char *err, size_t errlen)
{
    struct addrinfo hints = { 0 }, *ai = NULL;
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    int e = getaddrinfo(host, port, &hints, &ai);
    if (e) { snprintf(err, errlen, "DNS: %s", gai_strerror(e)); return -1; }

    int fd = -1;
    for (struct addrinfo *a = ai; a; a = a->ai_next) {
        fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (fd < 0) continue;
        struct timeval tv = { TIMEOUT_S, 0 };
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
        if (connect(fd, a->ai_addr, a->ai_addrlen) == 0) break;
        close(fd); fd = -1;
    }
    freeaddrinfo(ai);
    if (fd < 0) snprintf(err, errlen, "Verbindung fehlgeschlagen (%s)", strerror(errno));
    return fd;
}

static http_resp plain_request(const char *host, const char *port, const char *hosthdr,
                               const char *token, const char *path, const char *body)
{
    http_resp r = { 0 };
    int fd = tcp_connect(host, port, r.err, sizeof r.err);
    if (fd < 0) return r;

    size_t blen = body ? strlen(body) : 0;
    size_t hcap = strlen(path) + strlen(hosthdr) + strlen(token) + 256;
    char *req = malloc(hcap);
    if (!req) { close(fd); snprintf(r.err, sizeof r.err, "Speicher"); return r; }
    int hl = snprintf(req, hcap,
        "%s %s HTTP/1.0\r\nHost: %s\r\nAuthorization: Bearer %s\r\n"
        "Content-Type: application/json\r\nContent-Length: %zu\r\n"
        "User-Agent: hassframe\r\nConnection: close\r\n\r\n",
        body ? "POST" : "GET", path, hosthdr, token, blen);

    int ok = send(fd, req, hl, MSG_NOSIGNAL) == hl &&
             (!blen || send(fd, body, blen, MSG_NOSIGNAL) == (ssize_t)blen);
    free(req);
    if (!ok) { close(fd); snprintf(r.err, sizeof r.err, "Senden fehlgeschlagen"); return r; }

    buf b = { 0 };
    char tmp[4096];
    ssize_t n;
    while ((n = recv(fd, tmp, sizeof tmp, 0)) > 0)
        if (buf_add(&b, tmp, n)) break;
    close(fd);

    if (!b.d) { snprintf(r.err, sizeof r.err, "Keine Antwort"); return r; }
    if (sscanf(b.d, "HTTP/%*s %d", &r.status) != 1) {
        snprintf(r.err, sizeof r.err, "Ungültige Antwort");
        free(b.d); return r;
    }
    char *sep = strstr(b.d, "\r\n\r\n");
    r.body = strdup(sep ? sep + 4 : "");
    free(b.d);
    if (r.status != 200 && r.status != 201)
        snprintf(r.err, sizeof r.err, "HTTP %d%s", r.status, r.status == 401 ? " (Token falsch?)" : "");
    return r;
}

/* ---------- https:// über libcurl der Firmware ---------- */
#define CURLOPT_WRITEDATA       10001
#define CURLOPT_URL             10002
#define CURLOPT_POSTFIELDS      10015
#define CURLOPT_HTTPHEADER      10023
#define CURLOPT_TIMEOUT         13
#define CURLOPT_NOSIGNAL        99
#define CURLOPT_SSL_VERIFYPEER  64
#define CURLOPT_SSL_VERIFYHOST  81
#define CURLOPT_WRITEFUNCTION   20011
#define CURLINFO_RESPONSE_CODE  0x200002

static struct {
    int tried;
    void *(*init)(void);
    int (*setopt)(void *, int, ...);
    int (*perform)(void *);
    int (*getinfo)(void *, int, ...);
    void (*cleanup)(void *);
    void *(*slist_append)(void *, const char *);
    void (*slist_free_all)(void *);
    const char *(*strerror)(int);
} curl;

static int curl_load(void)
{
    if (curl.tried) return curl.init ? 0 : -1;
    curl.tried = 1;
    const char *names[] = { "libcurl.so.4", "libcurl.so", "/ebrmain/lib/libcurl.so", NULL };
    void *h = NULL;
    for (int i = 0; names[i] && !h; i++) h = dlopen(names[i], RTLD_NOW);
    if (!h) return -1;
    *(void **)&curl.setopt = dlsym(h, "curl_easy_setopt");
    *(void **)&curl.perform = dlsym(h, "curl_easy_perform");
    *(void **)&curl.getinfo = dlsym(h, "curl_easy_getinfo");
    *(void **)&curl.cleanup = dlsym(h, "curl_easy_cleanup");
    *(void **)&curl.slist_append = dlsym(h, "curl_slist_append");
    *(void **)&curl.slist_free_all = dlsym(h, "curl_slist_free_all");
    *(void **)&curl.strerror = dlsym(h, "curl_easy_strerror");
    *(void **)&curl.init = dlsym(h, "curl_easy_init");
    if (!curl.setopt || !curl.perform || !curl.getinfo || !curl.cleanup ||
        !curl.slist_append || !curl.slist_free_all) curl.init = NULL;
    return curl.init ? 0 : -1;
}

static size_t curl_write(char *p, size_t sz, size_t nm, void *ud)
{
    return buf_add(ud, p, sz * nm) ? 0 : sz * nm;
}

static http_resp curl_request(const char *base, const char *token, const char *path,
                              const char *body, int insecure)
{
    http_resp r = { 0 };
    if (curl_load()) { snprintf(r.err, sizeof r.err, "https nicht verfügbar – bitte http:// verwenden"); return r; }
    void *c = curl.init();
    if (!c) { snprintf(r.err, sizeof r.err, "curl init"); return r; }

    char url[1024], auth[1024];
    snprintf(url, sizeof url, "%s%s", base, path);
    snprintf(auth, sizeof auth, "Authorization: Bearer %s", token);
    void *hdr = curl.slist_append(NULL, auth);
    hdr = curl.slist_append(hdr, "Content-Type: application/json");
    buf b = { 0 };

    curl.setopt(c, CURLOPT_URL, url);
    curl.setopt(c, CURLOPT_HTTPHEADER, hdr);
    curl.setopt(c, CURLOPT_TIMEOUT, (long)TIMEOUT_S);
    curl.setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl.setopt(c, CURLOPT_WRITEFUNCTION, curl_write);
    curl.setopt(c, CURLOPT_WRITEDATA, &b);
    if (body) curl.setopt(c, CURLOPT_POSTFIELDS, body);
    if (insecure) {
        curl.setopt(c, CURLOPT_SSL_VERIFYPEER, 0L);
        curl.setopt(c, CURLOPT_SSL_VERIFYHOST, 0L);
    }
    int rc = curl.perform(c);
    long code = 0;
    curl.getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    curl.slist_free_all(hdr);
    curl.cleanup(c);

    if (rc) {
        snprintf(r.err, sizeof r.err, "curl: %s", curl.strerror ? curl.strerror(rc) : "Fehler");
        free(b.d); return r;
    }
    r.status = (int)code;
    r.body = b.d ? b.d : strdup("");
    if (r.status != 200 && r.status != 201)
        snprintf(r.err, sizeof r.err, "HTTP %d%s", r.status, r.status == 401 ? " (Token falsch?)" : "");
    return r;
}

/* ---------- Einstieg ---------- */
typedef struct { char host[256], port[16], hosthdr[300]; const char *rest; } url_parts;

/* http://host[:port][/präfix] zerlegen; IPv6 in [..] wird unterstützt */
static int split_url(const char *base, url_parts *u, char *err, size_t errlen)
{
    if (strncmp(base, "http://", 7)) { snprintf(err, errlen, "URL muss mit http:// beginnen"); return -1; }
    strcpy(u->port, "80");
    const char *h = base + 7, *end = h + strcspn(h, "/");
    const char *colon = NULL;
    if (*h == '[') {
        const char *rb = memchr(h, ']', end - h);
        if (!rb) { snprintf(err, errlen, "URL ungültig"); return -1; }
        snprintf(u->host, sizeof u->host, "%.*s", (int)(rb - h - 1), h + 1);
        if (rb[1] == ':') colon = rb + 1;
    } else {
        colon = memchr(h, ':', end - h);
        snprintf(u->host, sizeof u->host, "%.*s", (int)((colon ? colon : end) - h), h);
    }
    if (colon) snprintf(u->port, sizeof u->port, "%.*s", (int)(end - colon - 1), colon + 1);
    snprintf(u->hosthdr, sizeof u->hosthdr, "%.*s", (int)(end - h), h);
    u->rest = end; /* evtl. Pfad-Präfix (Reverse-Proxy) */
    return 0;
}

static void join_path(char *out, size_t n, const char *prefix, const char *path)
{
    snprintf(out, n, "%s%s", prefix, path);
    if (out[0] == '/' && out[1] == '/') memmove(out, out + 1, strlen(out));
}

http_resp http_request(const char *base, const char *token, const char *path,
                       const char *body, int insecure)
{
    http_resp r = { 0 };
    if (!strncmp(base, "https://", 8)) return curl_request(base, token, path, body, insecure);
    url_parts u;
    if (split_url(base, &u, r.err, sizeof r.err)) return r;
    char full[2048];
    join_path(full, sizeof full, u.rest, path);
    return plain_request(u.host, u.port, u.hosthdr, token, full, body);
}

int http_open(const char *base, const char *path, char *hosthdr, size_t hn,
              char *fullpath, size_t pn, char *err, size_t errlen)
{
    if (!strncmp(base, "https://", 8)) {
        snprintf(err, errlen, "Designer-Layout braucht eine http://-Adresse");
        return -1;
    }
    url_parts u;
    if (split_url(base, &u, err, errlen)) return -1;
    snprintf(hosthdr, hn, "%s", u.hosthdr);
    join_path(fullpath, pn, u.rest, path);
    return tcp_connect(u.host, u.port, err, errlen);
}
