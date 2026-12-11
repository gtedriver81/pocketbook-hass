/*
 * hassframe – Home-Assistant-Display für PocketBook-E-Reader
 *
 * Was wo angezeigt wird, legt der Designer in Home Assistant fest
 * (Dashboard "pocketbook-display", Karte custom:hassframe-designer).
 * Die App holt das Layout über die WebSocket-API, die Werte über ein
 * daraus gebautes Template (render.c) und zeichnet mit render.c.
 * Hintergrundbeleuchtung: input_boolean.pocketbook_licht + input_number.pocketbook_helligkeit
 * Ausrichtung: input_select.pocketbook_ausrichtung
 * Akku: wird als sensor.pocketbook_akku / binary_sensor.pocketbook_ladt an HA gemeldet.
 */
#include "http.h"
#include "iv.h"
#include "json.h"
#include "render.h"
#include "ws.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* ======================================================================
 * Konfiguration
 * ==================================================================== */
static struct {
    char url[512];
    char token[1024];
    char dashboard[128];  /* Dashboard mit der Designer-Karte */
    char light[128];
    char brightness[128];
    char refresh[128];   /* input_number: Aktualisierungsintervall in Minuten */
    char lightpoll[128]; /* input_number: Lichtabfrage in Sekunden */
    char orientation[128]; /* input_select: Ausrichtung */
    char sleepmethod[128]; /* input_select: Schlafmethode (Test: Standard / GoSleep / GoSleep tief) */
    char powersave[128];   /* input_boolean: Energiesparen (Schlafen zwischen den Abfragen) */
    char battery[128];
    char charging[128];
    int poll;           /* s, Abfrage der Lichtsteuerung */
    int interval;       /* s, Abfrage aller Daten */
    int forecast_min;   /* min, Abfrage der Vorhersage */
    int battery_min;    /* min, Akku-Meldung an HA */
    int flash_min;      /* min, volles Neuzeichnen (gegen Geisterbilder) */
    int insecure;
    char cfgpath[512];
    char cachepath[600]; /* letztes Layout, für Start ohne Netz */
} cfg;

static void cfg_defaults(void)
{
    strcpy(cfg.dashboard, "pocketbook-display");
    strcpy(cfg.light, "input_boolean.pocketbook_licht");
    strcpy(cfg.brightness, "input_number.pocketbook_helligkeit");
    strcpy(cfg.refresh, "input_number.pocketbook_intervall");
    strcpy(cfg.lightpoll, "input_number.pocketbook_lichtabfrage");
    strcpy(cfg.orientation, "input_select.pocketbook_ausrichtung");
    strcpy(cfg.powersave, "input_boolean.pocketbook_energiesparen");
    strcpy(cfg.sleepmethod, "input_select.pocketbook_schlafmethode");
    strcpy(cfg.battery, "sensor.pocketbook_akku");
    strcpy(cfg.charging, "binary_sensor.pocketbook_ladt");
    cfg.poll = 15;
    cfg.interval = 60;
    cfg.forecast_min = 30;
    cfg.battery_min = 5;
    cfg.flash_min = 60;
}

static char *trim(char *s)
{
    while (*s == ' ' || *s == '\t') s++;
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) *--e = 0;
    if (e - s >= 2 && ((s[0] == '"' && e[-1] == '"') || (s[0] == '\'' && e[-1] == '\''))) { e[-1] = 0; s++; }
    return s;
}

static int cfg_load_file(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char line[2048];
    while (fgets(line, sizeof line, f)) {
        char *l = trim(line);
        if (!*l || *l == '#' || *l == ';' || *l == '[') continue;
        char *eq = strchr(l, '=');
        if (!eq) continue;
        *eq = 0;
        char *k = trim(l), *v = trim(eq + 1);
#define S(name) if (!strcmp(k, #name)) snprintf(cfg.name, sizeof cfg.name, "%s", v)
#define I(name) if (!strcmp(k, #name)) cfg.name = atoi(v)
        S(url); S(token); S(dashboard); S(light); S(brightness); S(refresh); S(lightpoll); S(orientation); S(powersave); S(sleepmethod);
        S(battery); S(charging);
        I(poll); I(interval); I(forecast_min); I(battery_min); I(flash_min); I(insecure);
#undef S
#undef I
    }
    fclose(f);
    size_t n = strlen(cfg.url);
    while (n && cfg.url[n - 1] == '/') cfg.url[--n] = 0;
    if (cfg.poll < 5) cfg.poll = 5;
    if (cfg.interval < cfg.poll) cfg.interval = cfg.poll;
    snprintf(cfg.cfgpath, sizeof cfg.cfgpath, "%s", path);
    /* Layout-Cache neben der Konfiguration */
    const char *slash = strrchr(path, '/');
    snprintf(cfg.cachepath, sizeof cfg.cachepath, "%.*shassframe.layout.json",
             slash ? (int)(slash - path + 1) : 0, path);
    return 0;
}

static void cfg_load(const char *argv0)
{
    cfg_defaults();
    char p[600];
    const char *env = getenv("HASSFRAME_CONFIG");
    if (env && !cfg_load_file(env)) return;
    const char *slash = argv0 ? strrchr(argv0, '/') : NULL;
    if (slash) {
        snprintf(p, sizeof p, "%.*s/hassframe.cfg", (int)(slash - argv0), argv0);
        if (!cfg_load_file(p)) return;
    }
    if (!cfg_load_file("/mnt/ext1/applications/hassframe.cfg")) return;
    cfg_load_file("/mnt/ext1/system/config/hassframe.cfg");
}

/* ======================================================================
 * Zustand
 * ==================================================================== */
static jv *layout_doc;      /* ganze Antwort von lovelace/config */
static const jv *layout;    /* Layout der Designer-Karte darin */
static char *layout_raw;
static jv *data;            /* Ergebnis des Templates */
static char *data_raw;
static jv *forecasts;       /* { "weather.x": [Tage] } */
static char *forecast_raw;  /* für die Signatur */
static char forecast_keys[512]; /* für welche Entitäten forecasts gilt */
static char shown_sig[64];  /* was zuletzt gezeichnet wurde */
static time_t last_fetch, last_forecast, last_battery, last_ok, last_flash;
static int last_batt = -1, last_chg = -1, shown_mday = -1;
static int light_on = -1, light_bri = -1;  /* zuletzt angewendet */
static int orient = -1;     /* zuletzt angewendete Ausrichtung */
static int force_fetch = 1;
static char status_err[160];
static char message[1200];  /* statt Layout anzeigen (z.B. fehlende Konfiguration) */
static char conn_msg[600];  /* Meldung, solange noch kein Layout da ist */

/* ======================================================================
 * Zeichnen
 * ==================================================================== */
static void make_scene(hf_scene *s, char *stand, size_t sn)
{
    memset(s, 0, sizeof *s);
    s->W = iv.ScreenWidth();
    s->H = iv.ScreenHeight();
    s->layout = layout;
    s->data = data;
    s->forecasts = forecasts;
    time_t now = time(NULL);
    localtime_r(&now, &s->now);
    s->status = status_err;
    if (last_ok) {
        struct tm tm;
        localtime_r(&last_ok, &tm);
        snprintf(stand, sn, "%02d:%02d", tm.tm_hour, tm.tm_min);
    } else snprintf(stand, sn, "–");
    s->stand = stand;
    s->battery = iv.GetBatteryPower();
    s->charging = iv.IsCharging();
    if (message[0]) s->message = message;
    else if (!layout) {
        if (status_err[0])
            snprintf(conn_msg, sizeof conn_msg, "Keine Verbindung zu Home Assistant.\n%s\n\nAdresse: %.300s", status_err, cfg.url);
        else snprintf(conn_msg, sizeof conn_msg, "Verbinde …");
        s->message = conn_msg;
    }
}

static void draw_all(void)
{
    hf_scene s;
    char stand[16];
    make_scene(&s, stand, sizeof stand);
    hf_draw(&s);
    shown_mday = s.now.tm_mday;
    time_t now = time(NULL);
    if (now - last_flash >= cfg.flash_min * 60) { iv.FullUpdate(); last_flash = now; }
    else iv.SoftUpdate();
}

/* alles neu in den Bildspeicher zeichnen, aber nur Teile aufs Display bringen */
static void draw_partial(int footer, int clocks)
{
    hf_scene s;
    char stand[16];
    make_scene(&s, stand, sizeof stand);
    hf_draw(&s);
    if (s.message) { iv.PartialUpdate(0, 0, s.W, s.H); return; }
    if (footer) {
        hf_rect r = hf_footer_rect(&s);
        iv.PartialUpdate(r.x, r.y, r.w, r.h);
    }
    if (clocks) {
        hf_rect r[16];
        int n = hf_clock_rects(&s, r, 16);
        for (int i = 0; i < n; i++) iv.PartialUpdate(r[i].x, r[i].y, r[i].w, r[i].h);
    }
}

/* ======================================================================
 * Home Assistant
 * ==================================================================== */
static http_resp ha(const char *path, const char *body)
{
    return http_request(cfg.url, cfg.token, path, body, cfg.insecure);
}

static int ha_interval; /* s, aus HA (input_number.pocketbook_intervall), 0 = nicht gesetzt */
static int ha_poll;     /* s, aus HA (input_number.pocketbook_lichtabfrage), 0 = nicht gesetzt */

/* Takt der Lichtabfrage; zugleich der Grundtakt aller Abfragen */
static int poll_interval(void)
{
    return ha_poll > 0 ? ha_poll : cfg.poll;
}

static int fetch_interval(void)
{
    int s = ha_interval > 0 ? ha_interval : cfg.interval;
    return s < poll_interval() ? poll_interval() : s;
}

/* Minuten aus HA; 0/ungültig -> cfg.interval aus hassframe.cfg */
static void set_interval(int min)
{
    ha_interval = min > 0 ? (min > 1440 ? 1440 : min) * 60 : 0;
}

/* Sekunden aus HA; 0/ungültig -> poll aus hassframe.cfg */
static void set_poll(int sec)
{
    ha_poll = sec > 0 ? (sec < 5 ? 5 : sec > 3600 ? 3600 : sec) : 0;
}

/* Energiesparen: an, außer der Helfer steht ausdrücklich auf "off".
 * An = das Gerät schläft zwischen den Abfragen (Hard-Timer wecken es), bei
 * Abfragen ab einer Minute Abstand wird das WLAN dazwischen getrennt.
 * Aus = altes Verhalten: Schlaf verboten, WLAN bleibt verbunden. */
static int powersave = 1;
static void set_powersave(const char *state)
{
    powersave = strcmp(state ? state : "", "off") != 0;
}

/* Wie eingeschlafen wird (zum Messen umschaltbar): 0 = ForcingSleep (Firmware schläft,
 * sobald sie will), 1 = GoSleep(ms, 0), 2 = GoSleep(ms, 1). Unbekannt/fehlt = 0. */
static int sleepmethod;
static void set_sleepmethod(const char *state)
{
    const char *s = state ? state : "";
    sleepmethod = !strcmp(s, "GoSleep tief") ? 2 : !strcmp(s, "GoSleep") ? 1 : 0;
}

static void set_err(http_resp *r)
{
    snprintf(status_err, sizeof status_err, "%s", r->err[0] ? r->err : "Fehler");
}

static http_resp render_template(const char *tpl)
{
    size_t cap = strlen(tpl) * 2 + 64;
    char *body = malloc(cap);
    if (!body) { http_resp r = { 0 }; strcpy(r.err, "Speicher"); return r; }
    strcpy(body, "{\"template\":");
    json_escape(body, cap - 2, tpl);
    strcat(body, "}");
    http_resp r = ha("/api/template", body);
    free(body);
    return r;
}

static void apply_light(const char *state, int bri)
{
    int on = !strcmp(state, "on") ? 1 : !strcmp(state, "off") ? 0 : -1;
    if (on < 0) return; /* Helfer fehlt / unavailable: Licht nicht anfassen */
    if (bri < 0 || bri > 100) bri = light_bri > 0 ? light_bri : 40;
    if (on == light_on && (!on || bri == light_bri)) return;

    if (on) {
        if (iv.SetFrontlightState) iv.SetFrontlightState(bri);
        else if (iv.SetFrontlightStateEx) iv.SetFrontlightStateEx(bri, 0);
        if (iv.SetFrontlightEnabled) iv.SetFrontlightEnabled(1);
    } else {
        if (iv.SetFrontlightEnabled) iv.SetFrontlightEnabled(0);
        else if (iv.SetFrontlightStateEx) iv.SetFrontlightStateEx(-1, 0);
        else if (iv.SetFrontlightState) iv.SetFrontlightState(0);
    }
    light_on = on;
    light_bri = bri;
}

/* Ausrichtung aus input_select; liefert 1, wenn sie sich geändert hat */
static int apply_orientation(const char *o)
{
    if (!o || !iv.SetOrientation) return 0;
    int n = !strcmp(o, "Hochformat") || !strcmp(o, "portrait") ? 0
          : !strcmp(o, "Querformat") || !strcmp(o, "landscape") ? 1
          : !strcmp(o, "Querformat (gedreht)") ? 2
          : !strcmp(o, "Hochformat (gedreht)") ? 3 : -1;
    if (n < 0 || n == orient) return 0;
    iv.SetOrientation(n);
    orient = n;
    return 1;
}

static void poll_light(void)
{
    char tpl[1024];
    snprintf(tpl, sizeof tpl, "{{ states('%s') }}|{{ states('%s') | float(-1) | int }}|{{ states('%s') | float(0) | int }}"
             "|{{ states('%s') | float(0) | int }}|{{ states('%s') }}|{{ states('%s') }}|{{ states('%s') }}",
             cfg.light, cfg.brightness, cfg.refresh, cfg.lightpoll, cfg.orientation, cfg.powersave, cfg.sleepmethod);
    http_resp r = render_template(tpl);
    if (r.status == 200 && r.body) {
        char *f[7] = { r.body };
        int n = 1;
        for (char *p = r.body; *p && n < 7; p++) if (*p == '|') { *p = 0; f[n++] = p + 1; }
        if (n >= 2) apply_light(f[0], atoi(f[1]));
        if (n >= 3) set_interval(atoi(f[2]));
        if (n >= 4) set_poll(atoi(f[3]));
        if (n >= 5 && apply_orientation(f[4])) force_fetch = 1; /* gleich neu zeichnen */
        if (n >= 6) set_powersave(f[5]);
        if (n >= 7) set_sleepmethod(f[6]);
    }
    free(r.body);
}

/* ---------- Layout (Designer-Karte im Dashboard) ---------- */
static const jv *find_designer(const jv *v)
{
    if (!v) return NULL;
    if (v->type == J_OBJ) {
        const char *t = json_str(json_get(v, "type"), "");
        const jv *l = json_get(v, "layout");
        if (!strcmp(t, "custom:hassframe-designer") && l && l->type == J_OBJ) return l;
    }
    if (v->type == J_OBJ || v->type == J_ARR)
        for (const jv *c = v->child; c; c = c->next) {
            const jv *r = find_designer(c);
            if (r) return r;
        }
    return NULL;
}

/* übernimmt raw (malloc); 0 = Layout gefunden */
static int use_layout(char *raw, int save)
{
    if (layout_raw && !strcmp(raw, layout_raw)) { free(raw); return 0; }
    jv *doc = json_parse(raw);
    const jv *l = find_designer(json_get(doc, "result"));
    if (!l) {
        if (doc && json_get(doc, "success") && !json_num(json_get(doc, "success"), 0))
            snprintf(status_err, sizeof status_err, "Dashboard »%s« nicht gefunden", cfg.dashboard);
        else
            snprintf(status_err, sizeof status_err, "Keine Designer-Karte in »%s«", cfg.dashboard);
        json_free(doc); free(raw);
        return -1;
    }
    json_free(layout_doc); free(layout_raw);
    layout_doc = doc; layout = l; layout_raw = raw;
    forecast_keys[0] = 1; /* Vorhersagen neu bestimmen */
    if (save && cfg.cachepath[0]) {
        FILE *f = fopen(cfg.cachepath, "w");
        if (f) { fputs(raw, f); fclose(f); }
    }
    return 0;
}

static void load_layout_cache(void)
{
    FILE *f = cfg.cachepath[0] ? fopen(cfg.cachepath, "r") : NULL;
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *raw = n > 0 && n < 1024 * 1024 ? malloc(n + 1) : NULL;
    if (raw) { raw[fread(raw, 1, n, f)] = 0; if (use_layout(raw, 0)) status_err[0] = 0; }
    fclose(f);
}

static void fetch_layout(void)
{
    char cmd[300], err[160] = "";
    snprintf(cmd, sizeof cmd, "{\"id\":1,\"type\":\"lovelace/config\",\"url_path\":\"%s\"}", cfg.dashboard);
    char *raw = ws_command(cfg.url, cfg.token, cmd, err, sizeof err);
    if (!raw) { snprintf(status_err, sizeof status_err, "Layout: %.140s", err); return; }
    use_layout(raw, 1);
}

/* ---------- Werte ---------- */
static int fetch_data(void)
{
    char extra[1024];
    snprintf(extra, sizeof extra,
        ", 'light': states('%s'), 'bri': states('%s') | float(-1) | int,"
        " 'iv': states('%s') | float(0) | int, 'lp': states('%s') | float(0) | int, 'o': states('%s'), 'ps': states('%s'), 'sm': states('%s')",
        cfg.light, cfg.brightness, cfg.refresh, cfg.lightpoll, cfg.orientation, cfg.powersave, cfg.sleepmethod);
    char *tpl = hf_template(layout, extra);
    if (!tpl) { snprintf(status_err, sizeof status_err, "Speicher"); return -1; }
    http_resp r = render_template(tpl);
    free(tpl);
    if (r.status != 200) {
        set_err(&r);
        /* HA meldet Template-Fehler mit HTTP 400 und Text im Body */
        if (r.status == 400 && r.body && r.body[0])
            snprintf(status_err, sizeof status_err, "Template: %.140s", r.body);
        free(r.body); return -1;
    }
    jv *v = json_parse(r.body);
    if (!v || v->type != J_OBJ) {
        snprintf(status_err, sizeof status_err, "Antwort von HA nicht lesbar");
        json_free(v); free(r.body); return -1;
    }
    json_free(data); free(data_raw);
    data = v; data_raw = r.body;
    apply_light(json_str(json_get(data, "light"), ""), (int)json_num(json_get(data, "bri"), -1));
    set_interval((int)json_num(json_get(data, "iv"), 0));
    set_poll((int)json_num(json_get(data, "lp"), 0));
    apply_orientation(json_str(json_get(data, "o"), NULL));
    set_powersave(json_str(json_get(data, "ps"), ""));
    set_sleepmethod(json_str(json_get(data, "sm"), ""));
    return 0;
}

/* ---------- Vorhersagen ---------- */
static void fetch_forecasts(int forced)
{
    const char *ents[8];
    int n = layout ? hf_forecast_entities(layout, ents, 8) : 0;
    char keys[512] = "";
    for (int i = 0; i < n; i++) { strncat(keys, ents[i], sizeof keys - strlen(keys) - 2); strcat(keys, ","); }
    time_t now = time(NULL);
    if (!forced && !strcmp(keys, forecast_keys) && now - last_forecast < cfg.forecast_min * 60) return;

    jv *root = calloc(1, sizeof(jv));
    if (!root) return;
    root->type = J_OBJ;
    jv **tail = &root->child;
    size_t rawcap = 1;
    char *raw = calloc(1, 1);
    for (int i = 0; i < n; i++) {
        char body[512];
        snprintf(body, sizeof body, "{\"entity_id\":\"%s\",\"type\":\"daily\"}", ents[i]);
        http_resp r = ha("/api/services/weather/get_forecasts?return_response", body);
        if (r.status != 200) { set_err(&r); free(r.body); continue; }
        jv *v = json_parse(r.body);
        jv *fc = json_get(json_get(json_get(v, "service_response"), ents[i]), "forecast");
        if (fc && fc->type == J_ARR) {
            jv *keep = malloc(sizeof(jv));
            if (keep) {
                *keep = *fc; keep->key = strdup(ents[i]); keep->next = NULL;
                fc->child = NULL; /* gehört jetzt keep */
                *tail = keep; tail = &keep->next;
            }
        }
        json_free(v);
        size_t l = strlen(r.body);
        char *nr = realloc(raw, rawcap + l);
        if (nr) { raw = nr; memcpy(raw + rawcap - 1, r.body, l + 1); rawcap += l; }
        free(r.body);
    }
    json_free(forecasts); free(forecast_raw);
    forecasts = root; forecast_raw = raw;
    snprintf(forecast_keys, sizeof forecast_keys, "%s", keys);
    last_forecast = now;
}

/* ---------- Diagnose: schläft das Gerät wirklich? ----------
 * CLOCK_MONOTONIC steht im Ruhezustand still, CLOCK_BOOTTIME läuft weiter.
 * Ihr Verhältnis zwischen zwei Meldungen = Anteil der Zeit, die das Gerät wach war. */
static long long clock_ms(clockid_t id)
{
    struct timespec ts;
    if (clock_gettime(id, &ts)) return 0;
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
static long long diag_mono, diag_boot; /* Stand bei der letzten Meldung */
static int diag_net_ms = -1;          /* Dauer des letzten WLAN-Verbindens */
static int diag_net_after = -1;       /* QueryNetwork() nach dem Trennen */
static int diag_work_ms = -1;         /* Dauer der letzten Abfrage bis zum Einschlafen */
static int diag_gosleep = -99;        /* Rückgabe von GoSleep, -99 = nicht benutzt */
static long long tick_start, next_tick_at; /* CLOCK_MONOTONIC, ms */
static int slept_gosleep;   /* zuletzt per GoSleep eingeschlafen */
static int gosleep_broken;  /* nach GoSleep kam das WLAN nicht zurück: bis zum Neustart nur noch ForcingSleep */

static void report_battery(int force)
{
    int b = iv.GetBatteryPower(), c = iv.IsCharging() ? 1 : 0;
    time_t now = time(NULL);
    if (!force && b == last_batt && c == last_chg && now - last_battery < cfg.battery_min * 60) return;
    char body[1024], path[256];
    snprintf(path, sizeof path, "/api/states/%s", cfg.battery);
    long long mono = clock_ms(CLOCK_MONOTONIC), boot = clock_ms(CLOCK_BOOTTIME);
    int awake = -1;
    if (diag_boot && boot > diag_boot) awake = (int)((mono - diag_mono) * 100 / (boot - diag_boot));
    snprintf(body, sizeof body,
        "{\"state\":\"%d\",\"attributes\":{\"unit_of_measurement\":\"%%\",\"device_class\":\"battery\","
        "\"state_class\":\"measurement\",\"friendly_name\":\"PocketBook Akku\",\"charging\":%s,"
        "\"wach_prozent\":%d,\"wlan_verbinden_ms\":%d,\"wlan_nach_trennen\":%d,\"schlafmodus\":%d,"
        "\"energiesparen\":%s,\"arbeit_ms\":%d,\"schlafmethode\":%d,\"gosleep\":%d,\"gosleep_abgeschaltet\":%s}}",
        b, c ? "true" : "false", awake, diag_net_ms, diag_net_after,
        iv.GetSleepmode ? iv.GetSleepmode() : -1, powersave ? "true" : "false",
        diag_work_ms, gosleep_broken ? 0 : sleepmethod, diag_gosleep, gosleep_broken ? "true" : "false");
    http_resp r = ha(path, body);
    int ok = r.status == 200 || r.status == 201;
    free(r.body);
    if (cfg.charging[0]) {
        snprintf(path, sizeof path, "/api/states/%s", cfg.charging);
        snprintf(body, sizeof body,
            "{\"state\":\"%s\",\"attributes\":{\"device_class\":\"battery_charging\","
            "\"friendly_name\":\"PocketBook lädt\"}}", c ? "on" : "off");
        r = ha(path, body);
        free(r.body);
    }
    if (ok) { last_batt = b; last_chg = c; last_battery = now; diag_mono = mono; diag_boot = boot; }
}

/* einfacher Hash über alles, was den Bildschirminhalt bestimmt */
static void signature(char *out, size_t n)
{
    unsigned long h = 5381;
    char o[16];
    snprintf(o, sizeof o, "%d", orient);
    const char *parts[] = { layout_raw, data_raw, forecast_raw, status_err, o };
    for (int i = 0; i < 5; i++)
        for (const char *p = parts[i]; p && *p; p++) h = h * 33 + (unsigned char)*p;
    snprintf(out, n, "%lx", h);
}

/* ======================================================================
 * Netzwerk / Timer
 * ==================================================================== */
static void ensure_network_connect(void);
static void ensure_network(void)
{
    if (iv.QueryNetwork && (iv.QueryNetwork() & NET_CONNECTED)) return;
    long long t0 = clock_ms(CLOCK_MONOTONIC);
    /* WLAN-Chip einschalten, bevor verbunden wird (wie KOReader): nach GoSleep ist er aus,
     * und NetConnect öffnet dann sonst das WLAN-Menü. */
    if (iv.WiFiPower) iv.WiFiPower(1);
    ensure_network_connect();
    diag_net_ms = (int)(clock_ms(CLOCK_MONOTONIC) - t0);
    int ok = !iv.QueryNetwork || (iv.QueryNetwork() & NET_CONNECTED);
    if (!ok && slept_gosleep) gosleep_broken = 1; /* zurück auf ForcingSleep, bis die App neu startet */
    slept_gosleep = 0;
}

static void ensure_network_connect(void)
{
    if (iv.NetConnectSilent) iv.NetConnectSilent(NULL);
    else if (iv.NetConnect2) iv.NetConnect2(NULL, 0);
    else if (iv.NetConnect) iv.NetConnect(NULL);
}

/* Nach getaner Arbeit: WLAN trennen (nur bei langen Abständen, das Wiederverbinden
 * kostet einige Sekunden Funk) und das Gerät sofort schlafen lassen. */
static void go_sleep(int disconnect)
{
    if (!powersave || !last_fetch) return; /* erst nach der ersten Abfrage */
    if (disconnect && iv.NetDisconnect) {
        iv.NetDisconnect();
        if (iv.QueryNetwork) diag_net_after = iv.QueryNetwork();
    }
    long long now = clock_ms(CLOCK_MONOTONIC);
    if (tick_start) diag_work_ms = (int)(now - tick_start);
    tick_start = 0;
    long long ms = next_tick_at - now - 1000; /* kurz vor dem nächsten Takt aufwachen */
    if (sleepmethod && !gosleep_broken && iv.GoSleep && ms > 5000) {
        slept_gosleep = 1;
        diag_gosleep = iv.GoSleep((int)ms, sleepmethod == 2);
        return;
    }
    if (iv.ForcingSleep) iv.ForcingSleep();
}

static void tick(void);
static void schedule_clock(void);

static void schedule_tick(int ms)
{
    next_tick_at = clock_ms(CLOCK_MONOTONIC) + ms;
    iv.SetHardTimer("hassframe_tick", tick, ms);
}

static void tick(void)
{
    time_t now = time(NULL);
    tick_start = clock_ms(CLOCK_MONOTONIC);
    if (!powersave && iv.BanSleep) iv.BanSleep(poll_interval() * 2 + 30);
    ensure_network();

    if (force_fetch || now - last_fetch >= fetch_interval()) {
        int forced = force_fetch;
        force_fetch = 0;
        last_fetch = now;
        status_err[0] = 0;
        fetch_layout();
        if (layout && fetch_data() == 0) {
            fetch_forecasts(forced);
            report_battery(forced);
            if (!status_err[0]) last_ok = now;
        }
        char sig[64];
        signature(sig, sizeof sig);
        if (forced || strcmp(sig, shown_sig)) {
            draw_all();
            snprintf(shown_sig, sizeof shown_sig, "%s", sig);
            schedule_clock(); /* Layout/Ausrichtung kann jetzt eine Uhr haben oder nicht mehr */
        } else {
            draw_partial(1, 0); /* Inhalt gleich: nur Fußzeile (Stand/Akku) auffrischen */
        }
    } else {
        poll_light();
    }
    schedule_tick(force_fetch ? 50 : poll_interval() * 1000);
    if (!force_fetch) go_sleep(poll_interval() >= 60);
}

static int page_has_clock(void)
{
    const jv *ws = json_get(hf_page(layout, iv.ScreenWidth(), iv.ScreenHeight()), "widgets");
    for (const jv *w = ws && ws->type == J_ARR ? ws->child : NULL; w; w = w->next)
        if (!strcmp(json_str(json_get(w, "type"), ""), "clock")) return 1;
    return 0;
}

static void clock_tick(void);

/* Uhr auf der Seite: jede Minute wecken. Sonst nur zum Tageswechsel (Datum). */
static void schedule_clock(void)
{
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    int ms = (60 - tm.tm_sec) * 1000 + 300;
    if (powersave && !page_has_clock())
        ms = ((23 - tm.tm_hour) * 3600 + (59 - tm.tm_min) * 60 + (60 - tm.tm_sec)) * 1000 + 300;
    iv.SetHardTimer("hassframe_clock", clock_tick, ms);
}

static void clock_tick(void)
{
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    if (now - last_flash >= cfg.flash_min * 60 || tm.tm_mday != shown_mday)
        draw_all(); /* stündlich komplett (gegen Geisterbilder) und bei Tageswechsel */
    else
        draw_partial(0, 1);
    schedule_clock();
    go_sleep(0);
}

/* ======================================================================
 * Ereignisse
 * ==================================================================== */
static int configured(void) { return cfg.url[0] && cfg.token[0]; }

static int handler(int type, int p1, int p2)
{
    (void)p2;
    switch (type) {
    case EVT_INIT:
        if (iv.SetPanelType) iv.SetPanelType(PANEL_DISABLED);
        if (iv.SetAutoPowerOff) iv.SetAutoPowerOff(0);
        if (iv.iv_get_default_font) hf_set_fonts(iv.iv_get_default_font(0), iv.iv_get_default_font(1));
        if (!configured()) {
            snprintf(message, sizeof message,
                "Home Assistant\n\nBitte die Datei hassframe.cfg neben hassframe.app im Ordner »applications« anlegen:\n\n"
                "url = http://192.168.x.y:8123\ntoken = <langlebiges Zugriffstoken>\n\n%s",
                cfg.cfgpath[0] ? "(Datei gefunden, aber url/token fehlen)" : "(keine Datei gefunden)");
            draw_all();
            return 1;
        }
        load_layout_cache();
        draw_all();
        schedule_tick(300);
        clock_tick();
        return 1;
    case EVT_SHOW:
        if (configured()) draw_all();
        return 1;
    case EVT_POINTERUP:
        /* Antippen: sofort neu laden und Bildschirm sauber neu zeichnen */
        if (configured()) { force_fetch = 1; last_flash = 0; schedule_tick(50); }
        return 1;
    case EVT_KEYPRESS:
        if (p1 == IV_KEY_BACK || p1 == IV_KEY_HOME) { iv.CloseApp(); return 1; }
        return 0;
    case EVT_EXIT:
        return 1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    (void)argc;
    cfg_load(argv[0]);
    if (iv_load()) return 1;
    iv.InkViewMain(handler);
    return 0;
}
