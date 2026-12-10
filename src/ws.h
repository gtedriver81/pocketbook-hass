#ifndef WS_H
#define WS_H

#include <stddef.h>

/*
 * Schickt einen Befehl (JSON mit "id":1) über die HA-WebSocket-API und liefert
 * die Antwortnachricht (malloc, vom Aufrufer freizugeben) oder NULL + Fehlertext.
 * Nur http:// (ws://) – kein TLS.
 */
char *ws_command(const char *base, const char *token, const char *cmd, char *err, size_t errlen);

#endif
