/*
 * Minimaler WebSocket-Client für die HA-WebSocket-API (nur ws://, ohne TLS).
 * Nur für einen einzelnen Befehl pro Verbindung gedacht:
 * verbinden → auth → Befehl mit id 1 → Antwort lesen → schließen.
 */
#include "ws.h"
#include "http.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define MAX_MSG (1024 * 1024)

typedef struct {
    int fd;
    unsigned char buf[8192];
    size_t have, pos;   /* gelesene Bytes / Leseposition im Puffer */
} conn;

static int rd(conn *c, void *out, size_t n)
{
    unsigned char *o = out;
    while (n) {
        if (c->pos == c->have) {
            ssize_t r = recv(c->fd, c->buf, sizeof c->buf, 0);
            if (r <= 0) return -1;
            c->have = (size_t)r; c->pos = 0;
        }
        size_t k = c->have - c->pos < n ? c->have - c->pos : n;
        memcpy(o, c->buf + c->pos, k);
        c->pos += k; o += k; n -= k;
    }
    return 0;
}

static int send_all(int fd, const void *p, size_t n)
{
    const char *s = p;
    while (n) {
        ssize_t r = send(fd, s, n, MSG_NOSIGNAL);
        if (r <= 0) return -1;
        s += r; n -= (size_t)r;
    }
    return 0;
}

/* Textrahmen senden (Client → Server immer maskiert) */
static int send_text(int fd, const char *msg)
{
    size_t n = strlen(msg);
    unsigned char hdr[14];
    size_t h = 0;
    hdr[h++] = 0x81; /* FIN + Text */
    if (n < 126) hdr[h++] = 0x80 | (unsigned char)n;
    else if (n < 65536) { hdr[h++] = 0x80 | 126; hdr[h++] = n >> 8; hdr[h++] = n & 0xff; }
    else {
        hdr[h++] = 0x80 | 127;
        for (int i = 7; i >= 0; i--) hdr[h++] = (unsigned char)((unsigned long long)n >> (8 * i));
    }
    unsigned char mask[4];
    unsigned v = (unsigned)time(NULL) * 2654435761u ^ (unsigned)n;
    for (int i = 0; i < 4; i++) { mask[i] = (unsigned char)(v >> (8 * i)); hdr[h++] = mask[i]; }
    unsigned char *p = malloc(h + n);
    if (!p) return -1;
    memcpy(p, hdr, h);
    for (size_t i = 0; i < n; i++) p[h + i] = (unsigned char)msg[i] ^ mask[i & 3];
    int r = send_all(fd, p, h + n);
    free(p);
    return r;
}

/* eine vollständige Nachricht lesen (Fragmente zusammensetzen); malloc, NULL bei Fehler */
static char *read_msg(conn *c)
{
    char *msg = NULL;
    size_t len = 0;
    for (;;) {
        unsigned char h[2];
        if (rd(c, h, 2)) break;
        int fin = h[0] & 0x80, op = h[0] & 0x0f, masked = h[1] & 0x80;
        unsigned long long n = h[1] & 0x7f;
        if (n == 126) { unsigned char e[2]; if (rd(c, e, 2)) break; n = (e[0] << 8) | e[1]; }
        else if (n == 127) {
            unsigned char e[8]; if (rd(c, e, 8)) break;
            n = 0; for (int i = 0; i < 8; i++) n = (n << 8) | e[i];
        }
        unsigned char mk[4] = { 0 };
        if (masked && rd(c, mk, 4)) break;
        if (len + n + 1 > MAX_MSG) break;
        char *m = realloc(msg, len + n + 1);
        if (!m) break;
        msg = m;
        if (rd(c, msg + len, (size_t)n)) break;
        if (masked) for (size_t i = 0; i < n; i++) msg[len + i] ^= mk[i & 3];
        if (op == 8) break;                         /* Close */
        if (op == 9 || op == 10) { msg[len] = 0; continue; } /* Ping/Pong ignorieren */
        len += (size_t)n;
        msg[len] = 0;
        if (fin) return msg;
    }
    free(msg);
    return NULL;
}

char *ws_command(const char *base, const char *token, const char *cmd, char *err, size_t errlen)
{
    char host[300], path[1024];
    int fd = http_open(base, "/api/websocket", host, sizeof host, path, sizeof path, err, errlen);
    if (fd < 0) return NULL;
    conn c = { .fd = fd };
    char *res = NULL;

    char req[1600];
    int n = snprintf(req, sizeof req,
        "GET %s HTTP/1.1\r\nHost: %s\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
        "Sec-WebSocket-Key: aGFzc2ZyYW1lLXBvY2tldA==\r\nSec-WebSocket-Version: 13\r\n"
        "User-Agent: hassframe\r\n\r\n", path, host);
    if (send_all(fd, req, (size_t)n)) { snprintf(err, errlen, "WebSocket: Senden fehlgeschlagen"); goto out; }

    /* HTTP-Antwort bis zur Leerzeile lesen (Rest bleibt im Puffer) */
    char head[2048];
    size_t hl = 0;
    while (hl < sizeof head - 1) {
        if (rd(&c, head + hl, 1)) break;
        hl++;
        if (hl >= 4 && !memcmp(head + hl - 4, "\r\n\r\n", 4)) break;
    }
    head[hl] = 0;
    if (!strstr(head, " 101")) {
        int st = 0;
        sscanf(head, "HTTP/%*s %d", &st);
        snprintf(err, errlen, "WebSocket nicht verfügbar (HTTP %d)", st);
        goto out;
    }

    char *m = read_msg(&c);                    /* auth_required */
    int ok = m && strstr(m, "auth_required");
    free(m);
    if (!ok) { snprintf(err, errlen, "WebSocket: keine Anmeldeaufforderung"); goto out; }

    size_t al = strlen(token) + 64;
    char *auth = malloc(al);
    if (!auth) goto out;
    snprintf(auth, al, "{\"type\":\"auth\",\"access_token\":\"%s\"}", token);
    int sr = send_text(fd, auth);
    free(auth);
    if (sr) { snprintf(err, errlen, "WebSocket: Senden fehlgeschlagen"); goto out; }
    m = read_msg(&c);
    ok = m && strstr(m, "\"auth_ok\"");
    free(m);
    if (!ok) { snprintf(err, errlen, "WebSocket: Anmeldung abgelehnt (Token?)"); goto out; }

    if (send_text(fd, cmd)) { snprintf(err, errlen, "WebSocket: Senden fehlgeschlagen"); goto out; }
    for (int i = 0; i < 20 && !res; i++) {     /* evtl. andere Nachrichten überspringen */
        m = read_msg(&c);
        if (!m) { snprintf(err, errlen, "WebSocket: keine Antwort"); break; }
        if (strstr(m, "\"id\":1") || strstr(m, "\"id\": 1")) res = m;
        else free(m);
    }
out:
    close(fd);
    return res;
}
