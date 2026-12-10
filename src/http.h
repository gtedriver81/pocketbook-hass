#ifndef HTTP_H
#define HTTP_H

#include <stddef.h>

typedef struct {
    int status;      /* HTTP-Status, 0 = keine Verbindung */
    char *body;      /* nullterminiert, vom Aufrufer mit free() freigeben */
    char err[128];   /* Klartext-Fehler für die Anzeige */
} http_resp;

/*
 * Führt einen Request gegen Home Assistant aus.
 * base:  "http://192.168.1.10:8123" (https nur, wenn die Firmware libcurl hat)
 * path:  "/api/template"
 * body:  NULL = GET, sonst POST mit JSON
 */
http_resp http_request(const char *base, const char *token, const char *path,
                       const char *body, int insecure);

/*
 * Öffnet eine TCP-Verbindung zum Server einer http://-Basis-URL (für den WebSocket).
 * Liefert den Socket (mit Timeouts) oder -1 und einen Fehlertext.
 * hosthdr: Wert für den Host-Header, fullpath: path inkl. evtl. Präfix der Basis-URL.
 */
int http_open(const char *base, const char *path, char *hosthdr, size_t hn,
              char *fullpath, size_t pn, char *err, size_t errlen);

#endif
