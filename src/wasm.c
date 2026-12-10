/*
 * WebAssembly-Brücke für den Designer in Home Assistant.
 *
 * render.c zeichnet über iv.*; hier werden diese Funktionen auf Importe
 * aus JavaScript (Canvas) abgebildet. So zeigt die Vorschau im Designer
 * exakt das, was das PocketBook zeichnet.
 *
 * Bauen: make wasm  ->  build/hassframe-wasm.js
 */
#include "iv.h"
#include "json.h"
#include "render.h"
#include <stdlib.h>
#include <string.h>

#define IMPORT(n) __attribute__((import_module("env"), import_name(#n)))
#define EXPORT(n) __attribute__((export_name(#n)))

IMPORT(js_clear) void js_clear(void);
IMPORT(js_fill) void js_fill(int x, int y, int w, int h, int c);
IMPORT(js_line) void js_line(int x1, int y1, int x2, int y2, int c);
IMPORT(js_text) void js_text(int x, int y, int w, int h, const char *s, int flags, int size, int bold, int color);
IMPORT(js_textw) int js_textw(const char *s, int size, int bold);

iv_api iv;

struct ifont_s { int size, bold; };
static const struct ifont_s *cur;
static int cur_color;
static int scr_w = 1072, scr_h = 1448;

static int w_width(void) { return scr_w; }
static int w_height(void) { return scr_h; }
static void w_fill(int x, int y, int w, int h, int c) { js_fill(x, y, w, h, c); }
static void w_line(int x1, int y1, int x2, int y2, int c) { js_line(x1, y1, x2, y2, c); }
static ifont *w_open(const char *name, int size, int aa)
{
    (void)aa;
    ifont *f = malloc(sizeof *f);
    if (f) { f->size = size; f->bold = strstr(name, "Bold") != NULL; }
    return f;
}
static void w_close(ifont *f) { free(f); }
static void w_set(const ifont *f, int c) { cur = f; cur_color = c; }
static char *w_text(int x, int y, int w, int h, const char *s, int flags)
{
    if (cur) js_text(x, y, w, h, s, flags, cur->size, cur->bold, cur_color);
    return NULL;
}
static int w_strw(const char *s) { return cur ? js_textw(s, cur->size, cur->bold) : 0; }

static void setup(int W, int H)
{
    scr_w = W; scr_h = H;
    if (iv.FillArea) return;
    iv.ScreenWidth = w_width;
    iv.ScreenHeight = w_height;
    iv.ClearScreen = js_clear;
    iv.FillArea = w_fill;
    iv.DrawLine = w_line;
    iv.OpenFont = w_open;
    iv.CloseFont = w_close;
    iv.SetFont = w_set;
    iv.DrawTextRect = w_text;
    iv.StringWidth = w_strw;
}

EXPORT(hf_alloc) void *hf_alloc(int n) { return malloc(n > 0 ? n : 1); }
EXPORT(hf_free) void hf_free(void *p) { free(p); }

/* Zeichnet den Bildschirm. Alle Zeichenketten: UTF-8, nullterminiert (JSON bzw. Text). */
EXPORT(hf_w_render)
void hf_w_render(int W, int H, const char *layout, const char *data, const char *fc,
                 int year, int mon, int mday, int hour, int min, int wday,
                 const char *status, const char *stand, int battery, int charging)
{
    setup(W, H);
    jv *l = layout ? json_parse(layout) : NULL;
    jv *d = data ? json_parse(data) : NULL;
    jv *f = fc ? json_parse(fc) : NULL;
    hf_scene s;
    memset(&s, 0, sizeof s);
    s.W = W; s.H = H;
    s.layout = l; s.data = d; s.forecasts = f;
    s.now.tm_year = year - 1900; s.now.tm_mon = mon - 1; s.now.tm_mday = mday;
    s.now.tm_hour = hour; s.now.tm_min = min; s.now.tm_wday = wday;
    s.status = status ? status : "";
    s.stand = stand;
    s.battery = battery;
    s.charging = charging;
    hf_draw(&s);
    json_free(l); json_free(d); json_free(f);
}

/* Template für alle Werte des Layouts (malloc; mit hf_free freigeben) */
EXPORT(hf_w_template)
char *hf_w_template(const char *layout)
{
    jv *l = json_parse(layout);
    char *t = hf_template(l, NULL);
    json_free(l);
    return t;
}

/* Rechteck einer Rasterposition: out[0..3] = x, y, w, h */
EXPORT(hf_w_cell)
void hf_w_cell(int W, int H, const char *layout, int x, int y, int w, int h, int *out)
{
    setup(W, H);
    jv *l = json_parse(layout);
    hf_scene s;
    memset(&s, 0, sizeof s);
    s.W = W; s.H = H; s.layout = l;
    hf_rect r = hf_cell(&s, x, y, w, h);
    out[0] = r.x; out[1] = r.y; out[2] = r.w; out[3] = r.h;
    json_free(l);
}

/* Wetter-Entitäten der Vorhersage-Widgets, durch Kommas getrennt (malloc) */
EXPORT(hf_w_forecasts)
char *hf_w_forecasts(const char *layout)
{
    jv *l = json_parse(layout);
    const char *e[16];
    int n = hf_forecast_entities(l, e, 16);
    size_t len = 1;
    for (int i = 0; i < n; i++) len += strlen(e[i]) + 1;
    char *out = malloc(len);
    if (out) {
        out[0] = 0;
        for (int i = 0; i < n; i++) { if (i) strcat(out, ","); strcat(out, e[i]); }
    }
    json_free(l);
    return out;
}
