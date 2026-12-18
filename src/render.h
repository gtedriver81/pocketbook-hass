/*
 * Zeichnen des Bildschirms aus Layout + Daten.
 *
 * Wird auf dem Gerät (main.c) UND im Browser (wasm.c, Designer in HA)
 * benutzt: Die Vorschau im Designer ist dadurch exakt dasselbe Bild.
 * Zeichnet ausschließlich über die iv.*-Grundfunktionen
 * (ClearScreen, FillArea, DrawLine, OpenFont, SetFont, DrawTextRect, StringWidth).
 *
 * Layout (JSON, im Designer gespeichert):
 * {
 *   "version": 1, "footer": true,
 *   "portrait":  { "cols": 6, "rows": 8, "widgets": [ ... ] },
 *   "landscape": { "cols": 8, "rows": 6, "widgets": [ ... ] }
 * }
 * Widget: { "id": "w1", "type": "clock|date|weather|forecast|entity|list|text|qr",
 *           "x": 0, "y": 0, "w": 6, "h": 2, ...Optionen je Typ }
 * qr: WLAN-QR-Code { ssid, password, security: WPA|WEP|nopass, hidden, caption, show_info }
 */
#ifndef RENDER_H
#define RENDER_H

#include "json.h"
#include <time.h>

typedef struct { int x, y, w, h; } hf_rect;

typedef struct {
    int W, H;               /* Bildschirmgröße in Pixeln */
    const jv *layout;       /* ganzes Layout (oder NULL) */
    const jv *data;         /* Ergebnis von hf_template() (oder NULL) */
    const jv *forecasts;    /* { "weather.x": [ Tage ... ] } (oder NULL) */
    struct tm now;          /* lokale Zeit */
    const char *status;     /* Fehlertext, "" = alles gut */
    const char *stand;      /* Uhrzeit des letzten erfolgreichen Abrufs, z.B. "12:34" */
    int battery;            /* Prozent, -1 = unbekannt (Designer) */
    int charging;
    const char *message;    /* statt Layout eine Meldung zeigen (oder NULL) */
} hf_scene;

/* Schriftnamen der Firmware (Standard / fett) */
void hf_set_fonts(const char *std, const char *bold);

/* die Layout-Seite für das aktuelle Format (W > H = Querformat) */
const jv *hf_page(const jv *layout, int W, int H);

/* Rechteck einer Rasterposition (für Designer-Overlay und Teil-Updates) */
hf_rect hf_cell(const hf_scene *s, int x, int y, int w, int h);
hf_rect hf_footer_rect(const hf_scene *s);

/* ganzen Bildschirm zeichnen (ohne Display-Update) */
void hf_draw(const hf_scene *s);

/* Rechtecke der Widgets, die sich jede Minute ändern (Uhr, Datum); Anzahl */
int hf_clock_rects(const hf_scene *s, hf_rect *out, int max);

/*
 * Baut das HA-Template, das alle Werte des Layouts als JSON liefert:
 * { "e": [ {e,n,v,u} ], "w": [ {e,c,ct,t,h,ws,wu} ], "t": { "<widget-id>": "Text" } <extra> }
 * extra: weitere Einträge für das Dict, z.B. ", 'light': states('x')" (oder NULL).
 * Rückgabe mit malloc, vom Aufrufer freizugeben.
 */
char *hf_template(const jv *layout, const char *extra);

/* Wetter-Entitäten, deren Vorhersage gebraucht wird (Widgets "forecast") */
int hf_forecast_entities(const jv *layout, const char **out, int max);

#endif
