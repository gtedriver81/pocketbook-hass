/*
 * Bildschirm zeichnen: Raster-Layout mit Widgets (siehe render.h).
 * Läuft auf dem PocketBook und – als WebAssembly – im Designer in HA.
 */
#include "render.h"
#include "iv.h"
#include "qrcodegen.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern iv_api iv;

static double S = 1.0;      /* Skalierung relativ zu 1072 px (Touch HD) */
static int sc(double v) { return (int)(v * S + 0.5); }
static int imin(int a, int b) { return a < b ? a : b; }
static int imax(int a, int b) { return a > b ? a : b; }

/* ======================================================================
 * Schrift / Text
 * ==================================================================== */
static struct { int size, bold; ifont *f; } fonts[64];
static int nfonts, font_next;  /* font_next: nächster Platz zum Ersetzen, wenn voll */
static char font_std[128] = "LiberationSans", font_bold[128] = "LiberationSans-Bold";

void hf_set_fonts(const char *std, const char *bold)
{
    if (std && *std) snprintf(font_std, sizeof font_std, "%s", std);
    if (bold && *bold) snprintf(font_bold, sizeof font_bold, "%s", bold);
    for (int i = 0; i < nfonts; i++) if (iv.CloseFont) iv.CloseFont(fonts[i].f);
    nfonts = font_next = 0;
}

static ifont *font(int size, int bold)
{
    if (size < 8) size = 8;
    for (int i = 0; i < nfonts; i++)
        if (fonts[i].size == size && fonts[i].bold == bold) return fonts[i].f;
    ifont *f = iv.OpenFont(bold ? font_bold : font_std, size, 1);
    int max = (int)(sizeof fonts / sizeof fonts[0]), i;
    if (nfonts < max) i = nfonts++;
    else { /* voll: ältesten Eintrag schließen und ersetzen */
        i = font_next;
        font_next = (font_next + 1) % max;
        if (iv.CloseFont) iv.CloseFont(fonts[i].f);
    }
    fonts[i].size = size; fonts[i].bold = bold; fonts[i].f = f;
    return f;
}

static void text(int x, int y, int w, int h, const char *s, int size, int bold, int color, int flags)
{
    if (w <= 0 || h <= 0 || !s) return;
    iv.SetFont(font(size, bold), color);
    iv.DrawTextRect(x, y, w, h, s, flags);
}

static int text_width(const char *s, int size, int bold)
{
    iv.SetFont(font(size, bold), BLACK);
    return iv.StringWidth(s);
}

/* größte Schriftgröße <= size, bei der s in w passt */
static int fit_size(const char *s, int size, int bold, int w)
{
    while (size > 12 && text_width(s, size, bold) > w) size = size * 9 / 10;
    return size;
}

/* ======================================================================
 * Grafik
 * ==================================================================== */
static void fill_circle(int cx, int cy, int r, int col)
{
    if (r <= 0) return;
    for (int dy = -r; dy <= r; dy++) {
        int dx = 0;
        while ((dx + 1) * (dx + 1) + dy * dy <= r * r) dx++;
        iv.FillArea(cx - dx, cy + dy, 2 * dx + 1, 1, col);
    }
}

static void thick_line(int x1, int y1, int x2, int y2, int t, int col)
{
    int steep = abs(y2 - y1) > abs(x2 - x1);
    for (int o = -t / 2; o <= t / 2; o++) {
        if (steep) iv.DrawLine(x1 + o, y1, x2 + o, y2, col);
        else iv.DrawLine(x1, y1 + o, x2, y2 + o, col);
    }
    fill_circle(x1, y1, t / 2, col);
    fill_circle(x2, y2, t / 2, col);
}

static void frame(hf_rect r)
{
    int t = imax(1, sc(2));
    iv.FillArea(r.x, r.y, r.w, t, DGRAY);
    iv.FillArea(r.x, r.y + r.h - t, r.w, t, DGRAY);
    iv.FillArea(r.x, r.y, t, r.h, DGRAY);
    iv.FillArea(r.x + r.w - t, r.y, t, r.h, DGRAY);
}

/* ======================================================================
 * Wettersymbole (Vektor, skaliert auf Kantenlänge s)
 * ==================================================================== */
static const double DIR8[8][2] = { {1,0}, {.7071,.7071}, {0,1}, {-.7071,.7071},
                                   {-1,0}, {-.7071,-.7071}, {0,-1}, {.7071,-.7071} };

static void sun(int cx, int cy, int r, int col)
{
    fill_circle(cx, cy, r, col);
    int t = r / 4 > 2 ? r / 4 : 2;
    for (int i = 0; i < 8; i++)
        thick_line(cx + DIR8[i][0] * r * 1.45, cy + DIR8[i][1] * r * 1.45,
                   cx + DIR8[i][0] * r * 1.95, cy + DIR8[i][1] * r * 1.95, t, col);
}

static void cloud_shape(int cx, int cy, int s, int col, int in)
{
    fill_circle(cx - s * 22 / 100, cy + s * 2 / 100, s * 17 / 100 - in, col);
    fill_circle(cx + s * 2 / 100, cy - s * 8 / 100, s * 24 / 100 - in, col);
    fill_circle(cx + s * 25 / 100, cy + s * 5 / 100, s * 15 / 100 - in, col);
    int x0 = cx - s * 22 / 100, x1 = cx + s * 25 / 100;
    int y0 = cy + s * 2 / 100, y1 = cy + s * 19 / 100 - in;
    if (y1 > y0) iv.FillArea(x0, y0, x1 - x0, y1 - y0, col);
}

static void cloud(int cx, int cy, int s, int fill)
{
    int st = s / 22 > 2 ? s / 22 : 2;
    cloud_shape(cx, cy, s, BLACK, 0);
    cloud_shape(cx, cy, s, fill, st);
}

static void drops(int x, int y, int s, int n, int kind)
{
    /* kind 0 = Regen, 1 = Schnee, 2 = Hagel, 3 = Schneeregen */
    int t = s / 26 > 2 ? s / 26 : 2;
    for (int i = 0; i < n; i++) {
        int px = x + s * (30 + 40 * i / (n > 1 ? n - 1 : 1)) / 100;
        int py = y + s * 70 / 100;
        int k = kind == 3 ? (i % 2) : kind;
        if (k == 0) thick_line(px + s / 30, py, px - s / 30, py + s * 18 / 100, t, BLACK);
        else if (k == 1) { fill_circle(px, py + s * 4 / 100, s / 28, BLACK); fill_circle(px - s / 20, py + s * 16 / 100, s / 28, BLACK); }
        else { fill_circle(px, py + s * 6 / 100, s / 18, BLACK); fill_circle(px - s / 22, py + s * 18 / 100, s / 18, BLACK); }
    }
}

static void weather_icon(const char *c, int x, int y, int s)
{
    int cx = x + s / 2, t = s / 24 > 2 ? s / 24 : 2;
    if (!c) c = "";
    if (!strcmp(c, "sunny")) { sun(cx, y + s / 2, s * 22 / 100, BLACK); return; }
    if (!strcmp(c, "clear-night")) {
        fill_circle(cx, y + s / 2, s * 30 / 100, BLACK);
        fill_circle(cx + s * 14 / 100, y + s * 40 / 100, s * 27 / 100, WHITE);
        return;
    }
    if (!strcmp(c, "partlycloudy")) {
        sun(x + s * 36 / 100, y + s * 36 / 100, s * 14 / 100, BLACK);
        cloud(x + s * 56 / 100, y + s * 60 / 100, s * 78 / 100, WHITE);
        return;
    }
    if (!strcmp(c, "cloudy")) {
        cloud(x + s * 62 / 100, y + s * 40 / 100, s * 62 / 100, LGRAY);
        cloud(x + s * 45 / 100, y + s * 58 / 100, s * 82 / 100, WHITE);
        return;
    }
    if (!strcmp(c, "fog")) {
        cloud(cx, y + s * 36 / 100, s * 80 / 100, WHITE);
        for (int i = 0; i < 3; i++)
            thick_line(x + s * (14 + 8 * (i % 2)) / 100, y + s * (66 + 11 * i) / 100,
                       x + s * (84 - 8 * (i % 2)) / 100, y + s * (66 + 11 * i) / 100, t, BLACK);
        return;
    }
    if (!strcmp(c, "windy") || !strcmp(c, "windy-variant")) {
        int top = 30;
        if (c[5]) { cloud(cx, y + s * 32 / 100, s * 70 / 100, WHITE); top = 62; }
        for (int i = 0; i < 3; i++) {
            int len = (i == 1) ? 70 : 50;
            int yy = y + s * (top + 12 * i) / 100;
            thick_line(x + s * 12 / 100, yy, x + s * (12 + len) / 100, yy, t, BLACK);
            fill_circle(x + s * (12 + len) / 100, yy - s / 25, s / 25, BLACK);
            fill_circle(x + s * (12 + len) / 100, yy - s / 25, s / 25 - t, WHITE);
        }
        return;
    }
    if (!strcmp(c, "exceptional")) {
        int ty = y + s * 15 / 100, by = y + s * 85 / 100;
        thick_line(cx, ty, x + s * 12 / 100, by, t, BLACK);
        thick_line(cx, ty, x + s * 88 / 100, by, t, BLACK);
        thick_line(x + s * 12 / 100, by, x + s * 88 / 100, by, t, BLACK);
        thick_line(cx, y + s * 40 / 100, cx, y + s * 64 / 100, t * 3 / 2, BLACK);
        fill_circle(cx, y + s * 74 / 100, t, BLACK);
        return;
    }
    if (!*c) return; /* unbekannt / keine Daten: kein Symbol */
    /* alles mit Niederschlag: Wolke oben, darunter Tropfen/Flocken/Blitz */
    cloud(cx, y + s * 38 / 100, s * 82 / 100, WHITE);
    if (!strcmp(c, "rainy")) drops(x, y, s, 3, 0);
    else if (!strcmp(c, "pouring")) drops(x, y, s, 5, 0);
    else if (!strcmp(c, "snowy")) drops(x, y, s, 3, 1);
    else if (!strcmp(c, "snowy-rainy")) drops(x, y, s, 4, 3);
    else if (!strcmp(c, "hail")) drops(x, y, s, 3, 2);
    else if (!strncmp(c, "lightning", 9)) {
        int bt = t * 3 / 2;
        thick_line(x + s * 54 / 100, y + s * 62 / 100, x + s * 44 / 100, y + s * 78 / 100, bt, BLACK);
        thick_line(x + s * 44 / 100, y + s * 78 / 100, x + s * 58 / 100, y + s * 78 / 100, bt, BLACK);
        thick_line(x + s * 58 / 100, y + s * 78 / 100, x + s * 48 / 100, y + s * 95 / 100, bt, BLACK);
        if (c[9]) { /* lightning-rainy */
            thick_line(x + s * 28 / 100, y + s * 66 / 100, x + s * 24 / 100, y + s * 82 / 100, t, BLACK);
            thick_line(x + s * 74 / 100, y + s * 66 / 100, x + s * 70 / 100, y + s * 82 / 100, t, BLACK);
        }
    }
}

/* ======================================================================
 * Texte / Formatierung
 * ==================================================================== */
static const char *WD_SHORT[] = { "So", "Mo", "Di", "Mi", "Do", "Fr", "Sa" };
static const char *WD_LONG[] = { "Sonntag", "Montag", "Dienstag", "Mittwoch", "Donnerstag", "Freitag", "Samstag" };
static const char *MONTHS[] = { "Januar", "Februar", "März", "April", "Mai", "Juni", "Juli",
                                "August", "September", "Oktober", "November", "Dezember" };

static int weekday(int y, int m, int d) /* 0 = Sonntag */
{
    static const int t[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (m < 3) y--;
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}

/* Zahl mit deutschem Komma */
static void fmt_num(char *out, size_t n, double v, int decimals)
{
    snprintf(out, n, "%.*f", decimals, v);
    if (!strcmp(out, "-0")) strcpy(out, "0");
    char *dot = strchr(out, '.');
    if (dot) *dot = ',';
}

/* ======================================================================
 * Layout-Zugriff
 * ==================================================================== */
static const char *opt_str(const jv *w, const char *k, const char *def)
{
    const jv *v = json_get(w, k);
    return v && v->type == J_STR && v->str[0] ? v->str : def;
}

static int opt_int(const jv *w, const char *k, int def)
{
    const jv *v = json_get(w, k);
    return json_isnum(v) || (v && v->type == J_BOOL) ? (int)json_num(v, def) : def;
}

static int opt_bool(const jv *w, const char *k, int def)
{
    const jv *v = json_get(w, k);
    if (!v) return def;
    if (v->type == J_BOOL || v->type == J_NUM) return v->num != 0;
    return def;
}

const jv *hf_page(const jv *layout, int W, int H)
{
    const jv *p = json_get(layout, W > H ? "landscape" : "portrait");
    if (!p || p->type != J_OBJ) p = json_get(layout, W > H ? "portrait" : "landscape");
    return p && p->type == J_OBJ ? p : NULL;
}

static void set_scale(const hf_scene *s) { S = (s->W < s->H ? s->W : s->H) / 1072.0; }

static int footer_on(const hf_scene *s) { return opt_bool(s->layout, "footer", 1); }

hf_rect hf_footer_rect(const hf_scene *s)
{
    set_scale(s);
    int m = sc(24), foot = sc(46);
    return (hf_rect){ m, s->H - foot, s->W - 2 * m, foot - sc(8) };
}

hf_rect hf_cell(const hf_scene *s, int x, int y, int w, int h)
{
    set_scale(s);
    const jv *p = hf_page(s->layout, s->W, s->H);
    int cols = imax(1, opt_int(p, "cols", s->W > s->H ? 8 : 6));
    int rows = imax(1, opt_int(p, "rows", s->W > s->H ? 6 : 8));
    int m = sc(24), gap = sc(14);
    int gx = m, gy = m, gw = s->W - 2 * m, gh = s->H - 2 * m;
    if (footer_on(s)) gh = s->H - m - sc(46) - sc(4);
    /* Kanten gleichmäßig verteilen: (Breite + gap) / cols pro Spalte */
    double cw = (gw + gap) / (double)cols, ch = (gh + gap) / (double)rows;
    int x0 = gx + (int)(x * cw + 0.5), x1 = gx + (int)((x + w) * cw + 0.5) - gap;
    int y0 = gy + (int)(y * ch + 0.5), y1 = gy + (int)((y + h) * ch + 0.5) - gap;
    return (hf_rect){ x0, y0, imax(1, x1 - x0), imax(1, y1 - y0) };
}

static hf_rect widget_rect(const hf_scene *s, const jv *w)
{
    return hf_cell(s, opt_int(w, "x", 0), opt_int(w, "y", 0), imax(1, opt_int(w, "w", 1)), imax(1, opt_int(w, "h", 1)));
}

static hf_rect inset(hf_rect r, int d)
{
    return (hf_rect){ r.x + d, r.y + d, imax(1, r.w - 2 * d), imax(1, r.h - 2 * d) };
}

/* Daten zu einer Entität / Wetter-Entität suchen */
static const jv *find_by_e(const jv *list, const char *e)
{
    if (!e) return NULL;
    for (const jv *it = list && list->type == J_ARR ? list->child : NULL; it; it = it->next)
        if (!strcmp(json_str(json_get(it, "e"), ""), e)) return it;
    return NULL;
}

/* ======================================================================
 * Widgets
 * ==================================================================== */
static void w_clock(const hf_scene *s, const jv *w, hf_rect r)
{
    char t[16], d[96];
    snprintf(t, sizeof t, "%02d:%02d", s->now.tm_hour, s->now.tm_min);
    int show_date = opt_bool(w, "date", 1) && r.h >= sc(150);
    int th = show_date ? r.h * 72 / 100 : r.h;
    text(r.x, r.y, r.w, th, t, fit_size("00:00", th * 92 / 100, 1, r.w), 1, BLACK, ALIGN_CENTER | VALIGN_MIDDLE);
    if (show_date) {
        snprintf(d, sizeof d, "%s, %d. %s %d", WD_LONG[s->now.tm_wday % 7], s->now.tm_mday,
                 MONTHS[s->now.tm_mon % 12], s->now.tm_year + 1900);
        text(r.x, r.y + th, r.w, r.h - th, d, fit_size(d, (r.h - th) * 62 / 100, 0, r.w), 0, DGRAY,
             ALIGN_CENTER | VALIGN_MIDDLE);
    }
}

static void w_date(const hf_scene *s, const jv *w, hf_rect r)
{
    char d[96];
    const char *fmt = opt_str(w, "format", "long");
    int align = !strcmp(opt_str(w, "align", "center"), "left") ? ALIGN_LEFT
              : !strcmp(opt_str(w, "align", "center"), "right") ? ALIGN_RIGHT : ALIGN_CENTER;
    if (!strcmp(fmt, "short"))
        snprintf(d, sizeof d, "%s, %d.%d.", WD_SHORT[s->now.tm_wday % 7], s->now.tm_mday, s->now.tm_mon + 1);
    else if (!strcmp(fmt, "weekday"))
        snprintf(d, sizeof d, "%s", WD_LONG[s->now.tm_wday % 7]);
    else
        snprintf(d, sizeof d, "%s, %d. %s %d", WD_LONG[s->now.tm_wday % 7], s->now.tm_mday,
                 MONTHS[s->now.tm_mon % 12], s->now.tm_year + 1900);
    int size = fit_size(d, imin(r.h * 60 / 100, sc(90)), 0, r.w);
    if (strcmp(fmt, "short") && strcmp(fmt, "weekday")) {
        /* hohe/schmale Kachel: Wochentag, groß der Tag, Monat in drei Zeilen,
         * wenn die Schrift dadurch deutlich größer wird als in einer Zeile */
        char wd[32], day[8], my[48];
        snprintf(wd, sizeof wd, "%s", WD_LONG[s->now.tm_wday % 7]);
        snprintf(day, sizeof day, "%d.", s->now.tm_mday);
        snprintf(my, sizeof my, "%s", MONTHS[s->now.tm_mon % 12]);
        int pad = sc(10), iw = r.w - 2 * pad;
        int h1 = r.h * 24 / 100, h2 = r.h * 46 / 100, h3 = r.h - h1 - h2;
        int s1 = fit_size(wd, h1 * 80 / 100, 0, iw), s3 = fit_size(my, h3 * 80 / 100, 0, iw);
        int small = imin(s1, s3);
        s1 = s3 = small;  /* Wochentag und Monat gleich groß */
        if (small > size * 13 / 10) {
            int s2 = fit_size(day, h2 * 92 / 100, 1, iw);
            int tx = r.x + pad;
            text(tx, r.y, iw, h1, wd, s1, 0, DGRAY, align | VALIGN_BOTTOM);
            text(tx, r.y + h1, iw, h2, day, s2, 1, BLACK, align | VALIGN_MIDDLE);
            text(tx, r.y + h1 + h2, iw, h3, my, s3, 0, BLACK, align | VALIGN_TOP);
            return;
        }
    }
    text(r.x, r.y, r.w, r.h, d, size, 0, BLACK, align | VALIGN_MIDDLE);
}

static void w_weather(const hf_scene *s, const jv *w, hf_rect r)
{
    const char *e = opt_str(w, "entity", NULL);
    const jv *d = find_by_e(json_get(s->data, "w"), e);
    char temp[48], line[160], num[32];
    jv *tv = json_get(d, "t");
    if (json_isnum(tv)) { fmt_num(num, sizeof num, json_num(tv, 0), 1); snprintf(temp, sizeof temp, "%s°", num); }
    else snprintf(temp, sizeof temp, "–");
    const char *ct = json_str(json_get(d, "ct"), json_str(json_get(d, "c"), e ? "" : "Wetter-Entität wählen"));

    if (r.w < r.h * 17 / 10) { /* schmal: Symbol oben, Temperatur darunter */
        int is = imin(r.w, r.h * 58 / 100);
        weather_icon(json_str(json_get(d, "c"), ""), r.x + (r.w - is) / 2, r.y, is);
        int ty = r.y + is, rest = r.h - is;
        text(r.x, ty, r.w, rest * 62 / 100, temp, fit_size(temp, rest * 55 / 100, 1, r.w), 1, BLACK, ALIGN_CENTER | VALIGN_MIDDLE);
        text(r.x, ty + rest * 62 / 100, r.w, rest * 38 / 100, ct, fit_size(ct, rest * 26 / 100, 0, r.w), 0, DGRAY,
             ALIGN_CENTER | VALIGN_MIDDLE | DOTS);
        return;
    }
    int is = imin(r.h, r.w * 40 / 100);
    weather_icon(json_str(json_get(d, "c"), ""), r.x, r.y + (r.h - is) / 2, is);
    int tx = r.x + is + sc(24), tw = r.x + r.w - tx;
    int details = opt_bool(w, "details", 1);
    int th = details ? r.h * 52 / 100 : r.h * 66 / 100;
    text(tx, r.y, tw, th, temp, fit_size(temp, th * 88 / 100, 1, tw), 1, BLACK, ALIGN_LEFT | VALIGN_MIDDLE);
    int ch = details ? r.h * 24 / 100 : r.h - th;
    text(tx, r.y + th, tw, ch, ct, fit_size(ct, imin(ch * 72 / 100, r.h * 17 / 100), 0, tw), 0, BLACK,
         ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
    if (!details) return;
    line[0] = 0;
    jv *h = json_get(d, "h"), *ws = json_get(d, "ws");
    if (json_isnum(h)) { fmt_num(num, sizeof num, json_num(h, 0), 0); snprintf(line, sizeof line, "Feuchte %s %%", num); }
    if (json_isnum(ws)) {
        fmt_num(num, sizeof num, json_num(ws, 0), 0);
        size_t l = strlen(line);
        snprintf(line + l, sizeof line - l, "%sWind %s %s", l ? "   ·   " : "", num, json_str(json_get(d, "wu"), "km/h"));
    }
    text(tx, r.y + th + ch, tw, r.h - th - ch, line, fit_size(line, r.h * 12 / 100, 0, tw), 0, DGRAY,
         ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
}

static void w_forecast(const hf_scene *s, const jv *w, hf_rect r)
{
    const char *e = opt_str(w, "entity", NULL);
    const jv *fc = e ? json_get(s->forecasts, e) : NULL;
    int n = json_len(fc);
    int want = opt_int(w, "days", 0);
    int fit = imax(1, r.w / sc(150));
    if (want <= 0 || want > fit) want = fit;
    if (want > 7) want = 7;
    if (n > want) n = want;
    if (n <= 0) {
        text(r.x, r.y, r.w, r.h, e ? "Vorhersage wird geladen …" : "Wetter-Entität wählen", sc(26), 0, DGRAY,
             ALIGN_CENTER | VALIGN_MIDDLE);
        return;
    }
    int cw = r.w / n;
    for (int i = 0; i < n; i++) {
        jv *d = json_at(fc, i);
        int x = r.x + i * cw, y = r.y;
        const char *dt = json_str(json_get(d, "datetime"), "");
        int yy = 0, mm = 0, dd = 0;
        char wd[16] = "";
        if (sscanf(dt, "%d-%d-%d", &yy, &mm, &dd) == 3 && mm >= 1 && mm <= 12) {
            if (yy == s->now.tm_year + 1900 && mm == s->now.tm_mon + 1 && dd == s->now.tm_mday) strcpy(wd, "Heute");
            else snprintf(wd, sizeof wd, "%s", WD_SHORT[weekday(yy, mm, dd)]);
        }
        text(x, y, cw, r.h * 16 / 100, wd, fit_size(wd, r.h * 13 / 100, 1, cw - sc(6)), 1, BLACK, ALIGN_CENTER | VALIGN_MIDDLE);
        int is = imin(r.h * 44 / 100, cw - sc(10));
        weather_icon(json_str(json_get(d, "condition"), ""), x + (cw - is) / 2, y + r.h * 17 / 100 + (r.h * 44 / 100 - is) / 2, is);

        char hi[16] = "–", lo[16] = "", line[48];
        jv *th = json_get(d, "temperature"), *tl = json_get(d, "templow");
        if (json_isnum(th)) fmt_num(hi, sizeof hi, json_num(th, 0), 0);
        if (json_isnum(tl)) fmt_num(lo, sizeof lo, json_num(tl, 0), 0);
        if (lo[0]) snprintf(line, sizeof line, "%s° / %s°", hi, lo);
        else snprintf(line, sizeof line, "%s°", hi);
        text(x, y + r.h * 64 / 100, cw, r.h * 17 / 100, line, fit_size(line, r.h * 13 / 100, 0, cw - sc(8)), 0, BLACK,
             ALIGN_CENTER | VALIGN_MIDDLE);

        jv *pr = json_get(d, "precipitation");
        if (json_isnum(pr) && json_num(pr, 0) > 0.05) {
            char num[16];
            fmt_num(num, sizeof num, json_num(pr, 0), 1);
            snprintf(line, sizeof line, "%s mm", num);
            text(x, y + r.h * 82 / 100, cw, r.h * 15 / 100, line, fit_size(line, r.h * 11 / 100, 0, cw - sc(8)), 0, DGRAY,
                 ALIGN_CENTER | VALIGN_MIDDLE);
        }
    }
}

static void w_entity(const hf_scene *s, const jv *w, hf_rect r)
{
    const char *e = opt_str(w, "entity", NULL);
    const jv *d = find_by_e(json_get(s->data, "e"), e);
    const char *name = opt_str(w, "name", json_str(json_get(d, "n"), e ? e : "Entität wählen"));
    const char *val = json_str(json_get(d, "v"), "–");
    const char *unit = json_str(json_get(d, "u"), "");
    int pad = imin(sc(18), r.h / 8);
    int th = r.h;
    int nh = opt_bool(w, "show_name", 1) ? th * 34 / 100 : 0;
    if (nh)
        text(r.x + pad, r.y + pad / 2, r.w - 2 * pad, nh, name, imin(th < sc(120) ? th * 20 / 100 : th * 15 / 100, sc(44)), 0,
             DGRAY, ALIGN_LEFT | VALIGN_TOP | DOTS);
    int vy = r.y + nh + pad / 2, vh = th - nh - pad;
    int us = imin(th * 18 / 100, sc(56));
    int uw = unit[0] ? text_width(unit, us, 0) + sc(10) : 0;
    int maxv = nh ? th * 40 / 100 : th * 55 / 100;
    int vs = fit_size(val, imin(maxv, sc(150)), 1, r.w - 2 * pad - uw);
    int vw = text_width(val, vs, 1);
    int center = !strcmp(opt_str(w, "align", "left"), "center");
    int x0 = center ? r.x + (r.w - vw - uw) / 2 : r.x + pad;
    text(x0, vy, vw + sc(4), vh, val, vs, 1, BLACK, ALIGN_LEFT | VALIGN_MIDDLE);
    if (unit[0])
        text(x0 + vw + sc(10), vy, r.x + r.w - pad - (x0 + vw + sc(10)), vh, unit, us, 0, BLACK, ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
}

static void w_list(const hf_scene *s, const jv *w, hf_rect r)
{
    const jv *ents = json_get(w, "entities");
    int n = json_len(ents);
    const char *title = opt_str(w, "title", NULL);
    int pad = imin(sc(16), r.h / 10);
    hf_rect in = inset(r, pad);
    if (title) {
        int ts = imin(sc(34), in.h / 6);
        text(in.x, in.y, in.w, ts * 13 / 10, title, ts, 1, BLACK, ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
        in.y += ts * 15 / 10; in.h -= ts * 15 / 10;
    }
    if (n <= 0) {
        text(in.x, in.y, in.w, in.h, "Entitäten wählen", sc(26), 0, DGRAY, ALIGN_CENTER | VALIGN_MIDDLE);
        return;
    }
    int rh = imin(in.h / n, sc(150));
    int fs = imax(sc(18), imin(rh * 46 / 100, sc(54)));
    for (int i = 0; i < n; i++) {
        const jv *it = json_at(ents, i);
        const char *e = it->type == J_STR ? it->str : opt_str(it, "entity", NULL);
        const jv *d = find_by_e(json_get(s->data, "e"), e);
        const char *name = it->type == J_OBJ ? opt_str(it, "name", NULL) : NULL;
        if (!name) name = json_str(json_get(d, "n"), e ? e : "?");
        char val[128];
        const char *u = json_str(json_get(d, "u"), "");
        snprintf(val, sizeof val, "%s%s%s", json_str(json_get(d, "v"), "–"), u[0] ? " " : "", u);
        int y = in.y + i * rh;
        int vw = imin(text_width(val, fs, 1) + sc(16), in.w * 60 / 100);
        text(in.x, y, in.w - vw - sc(8), rh, name, fs, 0, DGRAY, ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
        text(in.x + in.w - vw, y, vw, rh, val, fs, 1, BLACK, ALIGN_RIGHT | VALIGN_MIDDLE | DOTS);
        if (i < n - 1 && opt_bool(w, "lines", 1)) iv.FillArea(in.x, y + rh - 1, in.w, 1, LGRAY);
    }
}

static int size_px(const char *sz, int h)
{
    if (!strcmp(sz, "s")) return sc(28);
    if (!strcmp(sz, "m")) return sc(40);
    if (!strcmp(sz, "l")) return sc(64);
    if (!strcmp(sz, "xl")) return sc(110);
    return h; /* auto */
}

static void w_text(const hf_scene *s, const jv *w, hf_rect r)
{
    const char *id = opt_str(w, "id", "");
    const char *raw = opt_str(w, "text", "");
    /* ohne Daten: einfachen Text direkt zeigen, ein Template aber nicht roh */
    const char *t = json_str(json_get(json_get(s->data, "t"), id),
                             strstr(raw, "{{") || strstr(raw, "{%") ? "" : raw);
    const char *sz = opt_str(w, "size", "auto");
    int bold = opt_bool(w, "bold", 0);
    const char *al = opt_str(w, "align", "center");
    int align = !strcmp(al, "left") ? ALIGN_LEFT : !strcmp(al, "right") ? ALIGN_RIGHT : ALIGN_CENTER;
    int color = !strcmp(opt_str(w, "color", "black"), "gray") ? DGRAY : BLACK;
    int size = size_px(sz, 0);
    if (!size) { /* auto: längste Zeile passt in die Breite, max. 70 % der Höhe pro Zeile */
        int lines = 1;
        for (const char *p = t; *p; p++) if (*p == '\n') lines++;
        size = imin(r.h * 70 / 100 / lines, sc(160));
        char line[256];
        for (const char *p = t; *p;) {
            const char *nl = strchr(p, '\n');
            size_t l = nl ? (size_t)(nl - p) : strlen(p);
            if (l >= sizeof line) l = sizeof line - 1;
            memcpy(line, p, l); line[l] = 0;
            if (l) size = fit_size(line, size, bold, r.w);
            p += l + (nl ? 1 : 0);
        }
    }
    text(r.x, r.y, r.w, r.h, t, size, bold, color, align | VALIGN_MIDDLE | DOTS);
}

/* WLAN-Text für den QR-Code: \ ; , : " werden mit \ maskiert */
static void wifi_esc(char *out, size_t n, const char *in)
{
    size_t o = 0;
    for (; *in && o + 2 < n; in++) {
        if (strchr("\\;,:\"", *in)) out[o++] = '\\';
        out[o++] = *in;
    }
    out[o] = 0;
}

static void w_qr(const hf_scene *s, const jv *w, hf_rect r)
{
    const char *ssid = opt_str(w, "ssid", "");
    const char *pw = opt_str(w, "password", "");
    const char *sec = opt_str(w, "security", "WPA");
    const char *cap = opt_str(w, "caption", "");
    int info = opt_bool(w, "show_info", 1), open = !strcmp(sec, "nopass");
    if (!ssid[0]) {
        text(r.x, r.y, r.w, r.h, "WLAN-Name fehlt", fit_size("WLAN-Name fehlt", sc(36), 0, r.w), 0, DGRAY,
             ALIGN_CENTER | VALIGN_MIDDLE | DOTS);
        return;
    }
    char es[200], ep[200], payload[480];
    wifi_esc(es, sizeof es, ssid);
    wifi_esc(ep, sizeof ep, pw);
    if (open) snprintf(payload, sizeof payload, "WIFI:T:nopass;S:%s;%s;", es, opt_bool(w, "hidden", 0) ? "H:true;" : "");
    else snprintf(payload, sizeof payload, "WIFI:T:%s;S:%s;P:%s;%s;", sec, es, ep, opt_bool(w, "hidden", 0) ? "H:true;" : "");

    static uint8_t qr[qrcodegen_BUFFER_LEN_FOR_VERSION(15)], tmp[qrcodegen_BUFFER_LEN_FOR_VERSION(15)];
    if (!qrcodegen_encodeText(payload, tmp, qr, qrcodegen_Ecc_MEDIUM, 1, 15, qrcodegen_Mask_AUTO, 1)) {
        text(r.x, r.y, r.w, r.h, "Text zu lang", sc(30), 0, DGRAY, ALIGN_CENTER | VALIGN_MIDDLE);
        return;
    }
    int n = qrcodegen_getSize(qr), quiet = 2;

    /* Beschriftung: Titel, darunter Netz und Passwort */
    char lines[600] = "";
    int nl = 0;
    if (cap[0]) { snprintf(lines, sizeof lines, "%s", cap); nl++; }
    if (info) {
        size_t l = strlen(lines);
        snprintf(lines + l, sizeof lines - l, "%sNetz: %s", nl ? "\n" : "", ssid); nl++;
        if (!open && pw[0]) { l = strlen(lines); snprintf(lines + l, sizeof lines - l, "\nPasswort: %s", pw); nl++; }
    }
    int side_by_side = nl && r.w >= r.h * 3 / 2;
    int fs = imax(sc(20), imin(sc(36), (side_by_side ? r.h / 6 : r.h / 14)));
    int th = nl ? nl * fs * 13 / 10 + sc(6) : 0;
    int qs = side_by_side ? imin(r.h, r.w * 55 / 100) : imin(r.w, r.h - th);
    int m = qs / (n + 2 * quiet);
    if (m < 2) {   /* zu klein zum Scannen: lieber Hinweis als unlesbarer Code */
        text(r.x, r.y, r.w, r.h, "Kachel zu klein", fit_size("Kachel zu klein", sc(30), 0, r.w), 0, DGRAY,
             ALIGN_CENTER | VALIGN_MIDDLE | DOTS);
        return;
    }
    int box = m * (n + 2 * quiet);
    int bx, by;
    if (side_by_side) { bx = r.x; by = r.y + (r.h - box) / 2; }
    else { bx = r.x + (r.w - box) / 2; by = r.y + (r.h - th - box) / 2; }
    int ox = bx + m * quiet, oy = by + m * quiet;
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n;) {     /* zusammenhängende schwarze Module als ein Rechteck */
            if (!qrcodegen_getModule(qr, x, y)) { x++; continue; }
            int x0 = x;
            while (x < n && qrcodegen_getModule(qr, x, y)) x++;
            iv.FillArea(ox + x0 * m, oy + y * m, (x - x0) * m, m, BLACK);
        }
    if (!nl) return;
    if (side_by_side) {
        int tx = bx + box + sc(10);
        text(tx, r.y, r.x + r.w - tx, r.h, lines, fs, 0, BLACK, ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
    } else {
        text(r.x, by + box, r.w, th, lines, fs, 0, BLACK, ALIGN_CENTER | VALIGN_TOP | DOTS);
    }
}

static void draw_widget(const hf_scene *s, const jv *w)
{
    const char *type = opt_str(w, "type", "");
    hf_rect r = widget_rect(s, w);
    int fr_def = !strcmp(type, "entity") || !strcmp(type, "list");
    int fr = opt_bool(w, "frame", fr_def);
    iv.FillArea(r.x, r.y, r.w, r.h, WHITE);
    if (fr) { frame(r); r = inset(r, sc(4)); }
    if (!strcmp(type, "clock")) w_clock(s, w, r);
    else if (!strcmp(type, "date")) w_date(s, w, r);
    else if (!strcmp(type, "weather")) w_weather(s, w, fr ? inset(r, sc(10)) : r);
    else if (!strcmp(type, "forecast")) w_forecast(s, w, fr ? inset(r, sc(8)) : r);
    else if (!strcmp(type, "entity")) w_entity(s, w, r);
    else if (!strcmp(type, "list")) w_list(s, w, r);
    else if (!strcmp(type, "text")) w_text(s, w, fr ? inset(r, sc(10)) : r);
    else if (!strcmp(type, "qr")) w_qr(s, w, fr ? inset(r, sc(8)) : r);
}

static void draw_footer(const hf_scene *s)
{
    hf_rect r = hf_footer_rect(s);
    char left[256], right[64];
    iv.FillArea(r.x, r.y - sc(4), r.w, r.h + sc(4), WHITE);
    const char *st = s->stand && s->stand[0] ? s->stand : "–";
    if (s->status && s->status[0]) snprintf(left, sizeof left, "Fehler: %s  ·  Stand %s", s->status, st);
    else snprintf(left, sizeof left, "Stand %s", st);
    right[0] = 0;
    if (s->battery >= 0) snprintf(right, sizeof right, "Akku %d %%%s", s->battery, s->charging ? " (lädt)" : "");
    int fs = r.h * 50 / 100;
    int rw = right[0] ? text_width(right, fs, 0) + sc(10) : 0;
    text(r.x, r.y, r.w - rw, r.h, left, fs, 0, s->status && s->status[0] ? BLACK : DGRAY, ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
    if (rw) text(r.x + r.w - rw, r.y, rw, r.h, right, fs, 0, DGRAY, ALIGN_RIGHT | VALIGN_MIDDLE);
}

void hf_draw(const hf_scene *s)
{
    set_scale(s);
    iv.ClearScreen();
    const jv *p = hf_page(s->layout, s->W, s->H);
    const jv *ws = json_get(p, "widgets");
    if (s->message || !p) {
        int m = sc(60);
        const char *msg = s->message ? s->message
            : "Noch kein Layout.\n\nIn Home Assistant im Dashboard »Pocketbook« auf dem Tab »Designer« ein Layout anlegen und speichern.";
        text(m, s->H / 5, s->W - 2 * m, s->H * 3 / 5, msg, sc(34), 0, DGRAY, ALIGN_CENTER | VALIGN_MIDDLE);
    } else {
        for (const jv *w = ws && ws->type == J_ARR ? ws->child : NULL; w; w = w->next)
            if (w->type == J_OBJ) draw_widget(s, w);
    }
    /* Statuszeile: immer bei Fehlern, sonst nach Layout-Einstellung */
    if (footer_on(s) || (s->status && s->status[0])) draw_footer(s);
}

int hf_clock_rects(const hf_scene *s, hf_rect *out, int max)
{
    const jv *ws = json_get(hf_page(s->layout, s->W, s->H), "widgets");
    int n = 0;
    for (const jv *w = ws && ws->type == J_ARR ? ws->child : NULL; w && n < max; w = w->next) {
        const char *t = opt_str(w, "type", "");
        if (!strcmp(t, "clock") || !strcmp(t, "date")) out[n++] = widget_rect(s, w);
    }
    return n;
}

/* ======================================================================
 * Template für Home Assistant
 * ==================================================================== */
typedef struct { char *d; size_t n, cap; } sb;

static void sb_add(sb *b, const char *s)
{
    size_t l = strlen(s);
    if (b->n + l + 1 > b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 4096;
        while (cap < b->n + l + 1) cap *= 2;
        char *d = realloc(b->d, cap);
        if (!d) return;
        b->d = d; b->cap = cap;
    }
    memcpy(b->d + b->n, s, l + 1);
    b->n += l;
}

/* nur sichere Entitäts-IDs (domain.object_id) in das Template übernehmen */
static int valid_eid(const char *e)
{
    if (!e || !*e || strlen(e) > 200 || !strchr(e, '.')) return 0;
    for (const char *p = e; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '_' || *p == '.')) return 0;
    return 1;
}

static int valid_id(const char *s)
{
    if (!s || !*s || strlen(s) > 40) return 0;
    for (const char *p = s; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_' || *p == '-'))
            return 0;
    return 1;
}

#define MAXE 128
typedef struct { const char *v[MAXE]; int n; } strset;

static void set_add(strset *s, const char *e)
{
    if (!valid_eid(e) || s->n >= MAXE) return;
    for (int i = 0; i < s->n; i++) if (!strcmp(s->v[i], e)) return;
    s->v[s->n++] = e;
}

static void list_literal(sb *b, const strset *s)
{
    sb_add(b, "[");
    for (int i = 0; i < s->n; i++) { sb_add(b, i ? ",'" : "'"); sb_add(b, s->v[i]); sb_add(b, "'"); }
    sb_add(b, "]");
}

/* alle Widgets beider Formate durchlaufen */
#define FOR_WIDGETS(layout, w) \
    for (int _p = 0; _p < 2; _p++) \
        for (const jv *_ws = json_get(json_get(layout, _p ? "landscape" : "portrait"), "widgets"), \
                      *w = _ws && _ws->type == J_ARR ? _ws->child : NULL; w; w = w->next)

char *hf_template(const jv *layout, const char *extra)
{
    strset ents = { 0 }, weathers = { 0 };
    FOR_WIDGETS(layout, w) {
        const char *t = opt_str(w, "type", "");
        if (!strcmp(t, "entity")) set_add(&ents, opt_str(w, "entity", NULL));
        else if (!strcmp(t, "weather")) set_add(&weathers, opt_str(w, "entity", NULL));
        else if (!strcmp(t, "list")) {
            const jv *l = json_get(w, "entities");
            for (const jv *it = l && l->type == J_ARR ? l->child : NULL; it; it = it->next)
                set_add(&ents, it->type == J_STR ? it->str : opt_str(it, "entity", NULL));
        }
    }
    sb b = { 0 };
    sb_add(&b, "{%- set ns = namespace(e=[], w=[]) -%}");
    sb_add(&b, "{%- for e in "); list_literal(&b, &ents); sb_add(&b, " -%}"
        "{%- set s = states[e] -%}"
        "{%- if s is none -%}{%- set ns.e = ns.e + [{'e': e, 'n': e, 'v': '–', 'u': ''}] -%}"
        "{%- else -%}"
        "{%- if e.startswith('climate.') -%}{%- set c = s.attributes.current_temperature -%}"
        "{%- set v = '–' if c is none else (c | string) | replace('.', ',') -%}{%- set u = '°C' -%}"
        "{%- elif is_number(s.state) -%}{%- set v = states(e, rounded=True) | replace('.', ',') -%}"
        "{%- set u = s.attributes.unit_of_measurement | default('', true) -%}"
        "{%- else -%}{%- set v = state_translated(e) -%}{%- set u = '' -%}{%- endif -%}"
        "{%- set ns.e = ns.e + [{'e': e, 'n': s.name, 'v': v, 'u': u}] -%}"
        "{%- endif -%}{%- endfor -%}");
    sb_add(&b, "{%- for e in "); list_literal(&b, &weathers); sb_add(&b, " -%}"
        "{%- set s = states[e] -%}{%- if s is not none -%}"
        "{%- set ns.w = ns.w + [{'e': e, 'c': s.state, 'ct': state_translated(e),"
        " 't': s.attributes.temperature, 'h': s.attributes.humidity,"
        " 'ws': s.attributes.wind_speed, 'wu': s.attributes.wind_speed_unit}] -%}"
        "{%- endif -%}{%- endfor -%}");
    /* Text-Widgets: Inhalt darf selbst ein Template sein */
    int nt = 0;
    char var[32];
    FOR_WIDGETS(layout, w) {
        if (strcmp(opt_str(w, "type", ""), "text") || !valid_id(opt_str(w, "id", NULL))) continue;
        snprintf(var, sizeof var, "t_%d", nt++);
        sb_add(&b, "{%- set "); sb_add(&b, var); sb_add(&b, " %}");
        sb_add(&b, opt_str(w, "text", ""));
        sb_add(&b, "{% endset -%}");
    }
    sb_add(&b, "{{ {'e': ns.e, 'w': ns.w, 't': {");
    nt = 0;
    FOR_WIDGETS(layout, w) {
        if (strcmp(opt_str(w, "type", ""), "text") || !valid_id(opt_str(w, "id", NULL))) continue;
        snprintf(var, sizeof var, "t_%d", nt);
        sb_add(&b, nt ? ", '" : "'"); sb_add(&b, opt_str(w, "id", "")); sb_add(&b, "': ");
        sb_add(&b, var); sb_add(&b, " | trim");
        nt++;
    }
    sb_add(&b, "}");
    if (extra) sb_add(&b, extra);
    sb_add(&b, "} | to_json }}");
    return b.d;
}

int hf_forecast_entities(const jv *layout, const char **out, int max)
{
    strset s = { 0 };
    FOR_WIDGETS(layout, w)
        if (!strcmp(opt_str(w, "type", ""), "forecast")) set_add(&s, opt_str(w, "entity", NULL));
    int n = imin(s.n, max);
    for (int i = 0; i < n; i++) out[i] = s.v[i];
    return n;
}
