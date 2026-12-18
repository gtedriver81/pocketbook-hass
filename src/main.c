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
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>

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
    char orientation[128]; /* input_select: Ausrichtung */
    char powersave[128];   /* input_boolean: Energiesparen (Schlafen zwischen den Abfragen) */
    char battery[128];
    char charging[128];
    int interval;       /* s, Abfrage aller Daten (nur wenn der refresh-Helfer fehlt) */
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
    strcpy(cfg.orientation, "input_select.pocketbook_ausrichtung");
    strcpy(cfg.powersave, "input_boolean.pocketbook_energiesparen");
    strcpy(cfg.battery, "sensor.pocketbook_akku");
    strcpy(cfg.charging, "binary_sensor.pocketbook_ladt");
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
        S(url); S(token); S(dashboard); S(light); S(brightness); S(refresh); S(orientation); S(powersave);
        S(battery); S(charging);
        I(interval); I(forecast_min); I(battery_min); I(flash_min); I(insecure);
#undef S
#undef I
    }
    fclose(f);
    size_t n = strlen(cfg.url);
    while (n && cfg.url[n - 1] == '/') cfg.url[--n] = 0;
    if (cfg.interval < 5) cfg.interval = 5;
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

/* Takt der Aktualisierung: dabei werden auch Licht und Einstellungen abgefragt, sonst nie */
static int fetch_interval(void)
{
    return ha_interval > 0 ? ha_interval : cfg.interval;
}

/* Minuten aus HA; 0/ungültig -> cfg.interval aus hassframe.cfg */
static void set_interval(int min)
{
    ha_interval = min > 0 ? (min > 1440 ? 1440 : min) * 60 : 0;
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
        " 'iv': states('%s') | float(0) | int, 'o': states('%s'), 'ps': states('%s')",
        cfg.light, cfg.brightness, cfg.refresh, cfg.orientation, cfg.powersave);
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
    apply_orientation(json_str(json_get(data, "o"), NULL));
    set_powersave(json_str(json_get(data, "ps"), ""));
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
static int diag_iface_after = -1;     /* WLAN-Schnittstelle nach dem Abschalten noch da? (1 = Chip an) */
static int radio_off;                 /* Chip nach der letzten Abfrage abgeschaltet */
static int flight_on;                 /* stattdessen Flugmodus eingeschaltet (Firmware 6.5+) */
static int radio_fail;                /* Verbindungsfehler nach dem Abschalten in Folge */
static int radio_keep_on;             /* nach 2 Fehlern: Chip bis zum Neustart nicht mehr abschalten */
static int wifi_off;                  /* Firmware 5.x mit SD-Mod: WLAN nach der Abfrage ganz aus (netagent wifi off) */

/* SD-Mod für Firmware 5.x (tools/pb5-mod.sh): Die Sync-Dienste der Firmware sind stillgelegt und die
 * Netzsuche net_configurator startet nicht, solange MOD_FLAG existiert und hassframe.app läuft. Nur dann
 * kann die App das WLAN zwischen den Abrufen ganz ausschalten, ohne dass die Netzsuche in einer Schleife
 * läuft. Die Skripte der Mod schreiben je Aufruf eine Zeile nach /tmp/hassframe_*.log. */
#define MOD_MARK "/ebrmain/hassframe/mod"
#define MOD_FLAG "/tmp/hassframe_funk_aus"
static int mod_present(void)
{
    static int m = -1;
    if (m < 0) {
        const char *e = getenv("HASSFRAME_MOD");
        m = access(e ? e : MOD_MARK, F_OK) == 0;
    }
    return m;
}
static const char *mod_flag_path(void)
{
    const char *e = getenv("HASSFRAME_MOD_FLAG");
    return e ? e : MOD_FLAG;
}
static void mod_flag(int on)
{
    if (!on) { unlink(mod_flag_path()); return; }
    FILE *f = fopen(mod_flag_path(), "w");
    if (f) fclose(f);
}
/* Zeilen einer Protokolldatei der Mod, -1 wenn es sie nicht gibt */
static int count_lines(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    int n = 0, c;
    while ((c = fgetc(f)) != EOF) if (c == '\n') n++;
    fclose(f);
    return n;
}
static const char *mod_log(const char *name)
{
    static char buf[2][256];
    static int i;
    const char *d = getenv("HASSFRAME_MOD_LOGDIR");
    i ^= 1;
    snprintf(buf[i], sizeof buf[i], "%s/hassframe_%s.log", d ? d : "/tmp", name);
    return buf[i];
}

#define WLAN_IF "eth0" /* so heißt die WLAN-Schnittstelle auf PocketBooks; verschwindet, wenn der Chip aus ist */

static int iface_exists(void)
{
    return access("/sys/class/net/" WLAN_IF, F_OK) == 0;
}

/* IPv4-Adresse der WLAN-Schnittstelle, "" wenn keine */
static void wlan_ip(char *out, size_t n)
{
    out[0] = 0;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return;
    struct ifreq ifr;
    memset(&ifr, 0, sizeof ifr);
    snprintf(ifr.ifr_name, sizeof ifr.ifr_name, "%s", WLAN_IF);
    if (ioctl(fd, SIOCGIFADDR, &ifr) == 0)
        inet_ntop(AF_INET, &((struct sockaddr_in *)&ifr.ifr_addr)->sin_addr, out, n);
    close(fd);
}

/* Wie die Firmware (netagent) ihr WLAN sieht, zur Diagnose an HA. "netagent status"
 * gibt Zeilen wie nagtpid=…, wifiready=… aus und beendet sich. Nur Zeichen, die in
 * JSON unbedenklich sind; Zeilen mit "; " getrennt. */
static void netagent(const char *args)
{
    const char *bin = getenv("HASSFRAME_NETAGENT");
    if (!bin) bin = "/ebrmain/bin/netagent";
    if (access(bin, X_OK) != 0) return;
    char cmd[300];
    snprintf(cmd, sizeof cmd, "%s %s >/dev/null 2>&1", bin, args);
    if (system(cmd) == -1) { /* egal */ }
}

static char diag_agent[200] = "";
static void netagent_status(void)
{
    const char *bin = getenv("HASSFRAME_NETAGENT");
    if (!bin) bin = "/ebrmain/bin/netagent";
    diag_agent[0] = 0;
    if (access(bin, X_OK) != 0) { snprintf(diag_agent, sizeof diag_agent, "kein netagent"); return; }
    char cmd[300];
    snprintf(cmd, sizeof cmd, "%s status 2>&1", bin); /* busybox-timeout der Firmware kennt "timeout 5" nicht */
    FILE *p = popen(cmd, "r");
    if (!p) return;
    size_t n = 0;
    int c, last = ' ';
    while ((c = fgetc(p)) != EOF && n + 3 < sizeof diag_agent) {
        if (c == '\n' || c == '\r') {
            if (n && last != ' ') { diag_agent[n++] = ';'; diag_agent[n++] = ' '; last = ' '; }
            continue;
        }
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr("=_-.:/ ", c)) {
            diag_agent[n++] = (char)c; last = c;
        }
    }
    while (n && (diag_agent[n - 1] == ' ' || diag_agent[n - 1] == ';')) n--;
    diag_agent[n] = 0;
    pclose(p);
}
static int diag_work_ms = -1;         /* Dauer der letzten Abfrage bis zum Einschlafen */
static long long tick_start;          /* CLOCK_MONOTONIC, ms */

/* ---------- Prozess-Diagnose: wer hat seit der letzten Meldung Rechenzeit verbraucht ----------
 * Pro Prozess utime+stime+cutime+cstime aus /proc/<pid>/stat. cutime/cstime enthalten die Zeit
 * beendeter Kinder: ein Dienst, der tausende kurze Prozesse startet, taucht so selbst auf. */
#define PMAX 400
typedef struct { int pid; char comm[16]; unsigned long long t; } pstat;
static pstat pprev[PMAX];
static int npprev = -1;              /* -1 = noch keine Messung */
static unsigned long long forks_prev, cpu_busy_prev, cpu_total_prev;
static char diag_top[160] = "";
static long diag_forks = -1;
static int diag_cpu = -1;

static int read_pstat(int pid, pstat *o)
{
    char path[64], buf[512];
    snprintf(path, sizeof path, "/proc/%d/stat", pid);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    char *l = strchr(buf, '('), *r = strrchr(buf, ')');
    if (!l || !r || r < l) return 0;
    size_t cl = (size_t)(r - l - 1);
    if (cl >= sizeof o->comm) cl = sizeof o->comm - 1;
    size_t k = 0;
    for (size_t i = 0; i < cl; i++) {
        char c = l[1 + i];
        o->comm[k++] = (isalnum((unsigned char)c) || strchr("_-.:/", c)) ? c : '_';
    }
    o->comm[k] = 0;
    o->pid = pid;
    /* Felder nach ")": 3 state … 14 utime 15 stime 16 cutime 17 cstime */
    unsigned long long v[4] = { 0 };
    char *p = r + 2;
    for (int field = 3; field <= 17 && *p; field++) {
        char *e;
        unsigned long long x = strtoull(p, &e, 10);
        if (field >= 14) v[field - 14] = x;
        p = strchr(p, ' ');
        if (!p) break;
        p++;
    }
    o->t = v[0] + v[1] + v[2] + v[3];
    return 1;
}

static void proc_stat(unsigned long long *forks, unsigned long long *busy, unsigned long long *total)
{
    *forks = *busy = *total = 0;
    FILE *f = fopen("/proc/stat", "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        unsigned long long a[8] = { 0 };
        if (!strncmp(line, "cpu ", 4)) {
            sscanf(line + 4, "%llu %llu %llu %llu %llu %llu %llu %llu",
                   &a[0], &a[1], &a[2], &a[3], &a[4], &a[5], &a[6], &a[7]);
            for (int i = 0; i < 8; i++) *total += a[i];
            *busy = *total - a[3] - a[4]; /* ohne idle und iowait */
        } else if (!strncmp(line, "processes ", 10)) {
            *forks = strtoull(line + 10, NULL, 10);
        }
    }
    fclose(f);
}

static void proc_diag(void)
{
    static pstat cur[PMAX];
    int n = 0;
    DIR *d = opendir("/proc");
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) && n < PMAX) {
        int pid = atoi(e->d_name);
        if (pid > 0 && read_pstat(pid, &cur[n])) n++;
    }
    closedir(d);
    unsigned long long forks, busy, total;
    proc_stat(&forks, &busy, &total);
    if (npprev >= 0) {
        /* Verbrauch pro Name zusammenzählen, die drei größten melden */
        struct { char comm[16]; unsigned long long d; } agg[PMAX];
        int na = 0;
        for (int i = 0; i < n; i++) {
            unsigned long long base = 0;
            for (int j = 0; j < npprev; j++)
                if (pprev[j].pid == cur[i].pid && !strcmp(pprev[j].comm, cur[i].comm)) { base = pprev[j].t; break; }
            unsigned long long dt = cur[i].t > base ? cur[i].t - base : 0;
            if (!dt) continue;
            int a = 0;
            while (a < na && strcmp(agg[a].comm, cur[i].comm)) a++;
            if (a == na) { snprintf(agg[na].comm, sizeof agg[na].comm, "%s", cur[i].comm); agg[na].d = 0; na++; }
            agg[a].d += dt;
        }
        long hz = sysconf(_SC_CLK_TCK);
        if (hz <= 0) hz = 100;
        diag_top[0] = 0;
        for (int k = 0; k < 3; k++) {
            int best = -1;
            for (int a = 0; a < na; a++) if (agg[a].d && (best < 0 || agg[a].d > agg[best].d)) best = a;
            if (best < 0) break;
            size_t l = strlen(diag_top);
            snprintf(diag_top + l, sizeof diag_top - l, "%s%s %.1fs", l ? ", " : "", agg[best].comm, (double)agg[best].d / hz);
            agg[best].d = 0;
        }
        diag_forks = (long)(forks - forks_prev);
        diag_cpu = total > cpu_total_prev ? (int)((busy - cpu_busy_prev) * 100 / (total - cpu_total_prev)) : -1;
    }
    memcpy(pprev, cur, sizeof(pstat) * (size_t)n);
    npprev = n;
    forks_prev = forks; cpu_busy_prev = busy; cpu_total_prev = total;
}

/* ---------- Vor dem Trennen: laufen noch Übertragungen der Firmware? ----------
 * Nach dem Verbinden starten Dienste der Firmware eigene Abrufe. Trennt die App mitten
 * hinein, meldet netagent NET_EBROKEN (-26) und die Firmware versucht es danach minutenlang
 * erneut (gemessen: 6-20 % statt 0-1 % wach im folgenden Intervall). Darum vor dem Trennen
 * warten, bis keine fremde TCP-Verbindung mehr offen ist (Loopback zählt nicht). */
static int tick_pids[PMAX], ntick_pids = -1;
static int diag_wait_ms = -1, diag_seen = -1;
static char diag_open_before[160] = "", diag_open_after[160] = "", diag_new_procs[240] = "", diag_procs_after[240] = "";

static const char *procnet_dir(void)
{
    const char *d = getenv("HASSFRAME_PROCNET");
    return d ? d : "/proc/net";
}

/* Offene (aufgebaute oder im Aufbau befindliche) TCP-Verbindungen nach außen, als
 * "IP:Port" mit ", " getrennt in out. Rückgabe: Anzahl. */
static int open_conns(char *out, size_t n)
{
    static const char *files[] = { "tcp", "tcp6" };
    int count = 0;
    if (n) out[0] = 0;
    for (int fi = 0; fi < 2; fi++) {
        char path[256], line[512];
        snprintf(path, sizeof path, "%s/%s", procnet_dir(), files[fi]);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        if (!fgets(line, sizeof line, f)) { fclose(f); continue; } /* Kopfzeile */
        while (fgets(line, sizeof line, f)) {
            char loc[64], rem[64];
            unsigned st;
            if (sscanf(line, " %*d: %63s %63s %x", loc, rem, &st) != 3) continue;
            if (st != 0x01 && st != 0x02 && st != 0x03) continue; /* ESTABLISHED, SYN_SENT, SYN_RECV */
            char *colon = strchr(rem, ':');
            if (!colon) continue;
            *colon = 0;
            unsigned port = (unsigned)strtoul(colon + 1, NULL, 16);
            char ip[INET6_ADDRSTRLEN] = "?";
            size_t hl = strlen(rem);
            const char *v4 = hl == 8 ? rem : NULL;
            if (hl == 32) {
                if (!strcmp(rem, "00000000000000000000000001000000")) continue; /* ::1 */
                if (!strncmp(rem, "0000000000000000FFFF0000", 24)) v4 = rem + 24; /* ::ffff:a.b.c.d */
            }
            if (v4) {
                struct in_addr a;
                a.s_addr = (in_addr_t)strtoul(v4, NULL, 16); /* /proc schreibt das Wort in Speicherreihenfolge */
                if ((ntohl(a.s_addr) >> 24) == 127) continue;
                inet_ntop(AF_INET, &a, ip, sizeof ip);
            } else if (hl == 32) {
                snprintf(ip, sizeof ip, "v6");
            }
            count++;
            size_t l = strlen(out);
            if (l + 30 < n) snprintf(out + l, n - l, "%s%s:%u", l ? ", " : "", ip, port);
        }
        fclose(f);
    }
    return count;
}

static int list_pids(int *pids, int max)
{
    int n = 0;
    DIR *d = opendir("/proc");
    if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d)) && n < max) {
        int pid = atoi(e->d_name);
        if (pid > 0) pids[n++] = pid;
    }
    closedir(d);
    return n;
}

static void snapshot_pids(void) { ntick_pids = list_pids(tick_pids, PMAX); }

/* Namen der Prozesse, die seit Beginn des Takts gestartet wurden und noch laufen.
 * Rückgabe: wie viele davon nicht root gehören. Das sind die Sync-Dienste der Firmware
 * (download_device, pbcloud_sync, dropbox_sync …, gemessen uid 101/102), die nach jedem
 * Verbinden starten; Kernel-Threads des WLAN-Treibers und pocketbook laufen als root. */
static int new_procs(char *out, size_t n)
{
    int busy = 0;
    static int pids[PMAX];
    if (n) out[0] = 0;
    if (ntick_pids < 0) return 0;
    int np = list_pids(pids, PMAX), self = getpid();
    for (int i = 0; i < np; i++) {
        int known = pids[i] == self;
        for (int j = 0; j < ntick_pids && !known; j++) known = tick_pids[j] == pids[i];
        pstat p;
        if (known || !read_pstat(pids[i], &p)) continue;
        /* Benutzer dazu: nur Prozesse mit unserer uid dürfte die App beenden */
        char path[32], item[40];
        struct stat sb;
        snprintf(path, sizeof path, "/proc/%d", pids[i]);
        int uid = stat(path, &sb) == 0 ? (int)sb.st_uid : -1;
        /* obreeysocial.app läuft nach jedem Verbinden über 30 s weiter; ihn abzuschneiden
         * löst gemessen keine Wach-Phase aus, also nicht auf ihn warten. */
        if (uid > 0 && strncmp(p.comm, "obreeysocial", 12)) busy++;
        snprintf(item, sizeof item, "%s(%d)", p.comm, uid);
        if (strstr(out, item)) continue; /* jeden Namen nur einmal */
        size_t l = strlen(out);
        if (l + strlen(item) + 3 < n) snprintf(out + l, n - l, "%s%s", l ? ", " : "", item);
    }
    return busy;
}

/* Warten, bis die Sync-Dienste der Firmware fertig sind und keine Verbindung mehr offen ist.
 * Trennt die App vorher, laufen sie ins Leere und die Firmware bleibt danach minutenlang wach. */
static void wait_firmware_transfers(void)
{
    const char *e = getenv("HASSFRAME_WAIT_MS");
    int max = e ? atoi(e) : 30000;
    long long t0 = clock_ms(CLOCK_MONOTONIC);
    int procs = new_procs(diag_new_procs, sizeof diag_new_procs);
    int open = open_conns(diag_open_before, sizeof diag_open_before);
    diag_procs_after[0] = 0;
    /* Manchmal startet die Firmware ihre Dienste erst Sekunden nach dem Verbinden. Trennt die App
     * vorher, laufen sie ins Leere (gemessen: 5-6 % statt 0 % wach im folgenden Intervall).
     * Darum auch warten, bis sie überhaupt erschienen sind, aber höchstens appear_max. */
    const char *ea = getenv("HASSFRAME_APPEAR_MS");
    int appear_max = ea ? atoi(ea) : 10000, seen = procs > 0;
    /* Mit SD-Mod laufen keine Sync-Dienste; nur kurz auf offene Verbindungen warten */
    if (mod_present()) { appear_max = 0; procs = 0; seen = 0; }
    for (;;) {
        long long el = clock_ms(CLOCK_MONOTONIC) - t0;
        if (el >= max || (!open && !procs && (seen || el >= appear_max))) break;
        usleep(250 * 1000);
        open = open_conns(diag_open_after, sizeof diag_open_after);
        procs = mod_present() ? 0 : new_procs(diag_procs_after, sizeof diag_procs_after);
        if (procs) seen = 1;
    }
    diag_seen = seen;
    if (!open) diag_open_after[0] = 0;
    if (!procs) diag_procs_after[0] = 0;
    diag_wait_ms = (int)(clock_ms(CLOCK_MONOTONIC) - t0);
}

static void report_battery(int force)
{
    int b = iv.GetBatteryPower(), c = iv.IsCharging() ? 1 : 0;
    time_t now = time(NULL);
    if (!force && b == last_batt && c == last_chg && now - last_battery < cfg.battery_min * 60) return;
    char body[4096], path[256];
    snprintf(path, sizeof path, "/api/states/%s", cfg.battery);
    long long mono = clock_ms(CLOCK_MONOTONIC), boot = clock_ms(CLOCK_BOOTTIME);
    char ip[INET_ADDRSTRLEN];
    wlan_ip(ip, sizeof ip);
    proc_diag();
    char fw[48] = "";
    if (iv.GetSoftwareVersion) {
        const char *v = iv.GetSoftwareVersion();
        for (int i = 0, j = 0; v && v[i] && j < (int)sizeof fw - 1; i++)
            if (v[i] != '"' && v[i] != '\\' && (unsigned char)v[i] >= 0x20) fw[j++] = v[i], fw[j] = 0;
    }
    int awake = -1;
    if (diag_boot && boot > diag_boot) awake = (int)((mono - diag_mono) * 100 / (boot - diag_boot));
    snprintf(body, sizeof body,
        "{\"state\":\"%d\",\"attributes\":{\"unit_of_measurement\":\"%%\",\"device_class\":\"battery\","
        "\"state_class\":\"measurement\",\"friendly_name\":\"PocketBook Akku\",\"charging\":%s,"
        "\"wach_prozent\":%d,\"wlan_verbinden_ms\":%d,\"wlan_nach_trennen\":%d,\"schlafmodus\":%d,"
        "\"energiesparen\":%s,\"arbeit_ms\":%d,\"wlan_chip_nach_trennen\":%d,"
        "\"app_uid\":%d,\"wlan_chip_bleibt_an\":%s,\"ip\":\"%s\",\"netagent\":\"%s\",\"cpu_top\":\"%s\",\"prozesse_gestartet\":%ld,\"cpu_prozent\":%d,"
        "\"warten_ms\":%d,\"dienste_gesehen\":%d,\"offen_beim_trennen\":\"%s\",\"offen_nach_warten\":\"%s\",\"neue_prozesse\":\"%s\",\"prozesse_nach_warten\":\"%s\","
        "\"sd_mod\":%d,\"netzsuche_blockiert\":%d,\"dienste_blockiert\":%d,"
        "\"funk_aus\":\"%s\",\"firmware\":\"%s\"}}",
        b, c ? "true" : "false", awake, diag_net_ms, diag_net_after,
        iv.GetSleepmode ? iv.GetSleepmode() : -1, powersave ? "true" : "false", diag_work_ms,
        diag_iface_after, (int)getuid(), radio_keep_on ? "true" : "false", ip, diag_agent, diag_top, diag_forks, diag_cpu,
        diag_wait_ms, diag_seen, diag_open_before, diag_open_after, diag_new_procs, diag_procs_after,
        mod_present(), count_lines(mod_log("netzsuche")), count_lines(mod_log("dienste")),
        radio_keep_on ? "nein (Fehler)" : iv.SetFlightMode ? "Flugmodus" : mod_present() ? "WLAN aus (SD-Mod)" : "nein (Firmware ohne Flugmodus)", fw);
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
    if (flight_on) { iv.SetFlightMode(0); flight_on = 0; } /* Flugmodus aus, Netzverwaltung verbindet wieder */
    if (wifi_off) { netagent("wifi on"); wifi_off = 0; }   /* SD-Mod: WLAN-Schalter wieder an */
    ensure_network_connect();
    if (radio_off && iv.QueryNetwork && !(iv.QueryNetwork() & NET_CONNECTED)) {
        /* Klappt es nicht (z. B. hat die Firmware den WLAN-Schalter ausgestellt):
         * Schalter wieder an, neu verbinden. */
        netagent("wifi on");
        ensure_network_connect();
    }
    diag_net_ms = (int)(clock_ms(CLOCK_MONOTONIC) - t0);
    if (radio_off) {
        int ok = !iv.QueryNetwork || (iv.QueryNetwork() & NET_CONNECTED);
        radio_fail = ok ? 0 : radio_fail + 1;
        if (radio_fail >= 2) { radio_keep_on = 1; mod_flag(0); } /* klappt nicht: Chip ab jetzt anlassen, Netzsuche wieder erlauben */
        radio_off = 0;
    }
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
        wait_firmware_transfers();
        iv.NetDisconnect();
        /* NetDisconnect trennt nur, der Chip bliebe an und zöge im Schlaf Strom. */
        if (!radio_keep_on && iv.SetFlightMode) {
            /* Flugmodus (SDK: "Disable wifi and bt modules but keep their managers enabled"):
             * Funk aus, Dienste der Firmware bekommen NET_EFLIGHTMODE statt die Netzsuche zu öffnen. */
            iv.SetFlightMode(1);
            flight_on = 1;
            radio_off = 1;
        } else if (!radio_keep_on && mod_present()) {
            /* Firmware 5.x mit SD-Mod: WLAN ganz aus. Ohne Mod öffneten die Dienste der Firmware dann die
             * Netzsuche in einer Schleife; mit Mod sind sie stillgelegt und die Netzsuche blockiert. */
            mod_flag(1);
            netagent("wifi off");
            wifi_off = 1;
            radio_off = 1;
        }
        /* Ohne Flugmodus und ohne SD-Mod (Firmware 5.x) bleibt der Funk an, nur getrennt. Ausprobiert und verworfen:
         * "wifi off" (Dienste der Firmware öffnen die Netzsuche net_configurator, die bis zum nächsten
         * Takt in einer Schleife sucht: 5-10 % Akku pro Mal) und "net off" (die Firmware fragt mit
         * dem Dialog "WLAN einschalten?" und blockiert damit auch unsere Verbindung). */
        if (iv.QueryNetwork) diag_net_after = iv.QueryNetwork();
        diag_iface_after = iface_exists();
        netagent_status();
    }
    if (tick_start) diag_work_ms = (int)(clock_ms(CLOCK_MONOTONIC) - tick_start);
    tick_start = 0;
    if (iv.ForcingSleep) iv.ForcingSleep();
}

static void tick(void);
static void schedule_clock(void);

static void schedule_tick(int ms) { iv.SetHardTimer("hassframe_tick", tick, ms); }

static void tick(void)
{
    time_t now = time(NULL);
    tick_start = clock_ms(CLOCK_MONOTONIC);
    snapshot_pids();
    if (!powersave && iv.BanSleep) iv.BanSleep(fetch_interval() * 2 + 30);
    ensure_network();

    {   /* jeder Takt ist eine Aktualisierung (Werte, Licht, Einstellungen) */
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
    }
    schedule_tick(force_fetch ? 50 : fetch_interval() * 1000);
    if (!force_fetch) go_sleep(fetch_interval() >= 60);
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
        /* nach einem Absturz kann der Flugmodus noch an sein */
        if (iv.SetFlightMode && iv.IsFlightModeEnabled && (iv.IsFlightModeEnabled() & 0xff)) iv.SetFlightMode(0);
        if (!iv.SetFlightMode && powersave) netagent("net on"); /* falls eine ältere Version das Netzwerk aus ließ */
        if (!iv.SetFlightMode && mod_present()) { mod_flag(1); netagent("wifi on"); } /* Netzsuche blockieren, solange die App läuft */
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
        /* Die Lesesoftware nicht im Flugmodus zurücklassen */
        if (flight_on || (iv.IsFlightModeEnabled && (iv.IsFlightModeEnabled() & 0xff))) iv.SetFlightMode(0);
        if (wifi_off) { netagent("wifi on"); wifi_off = 0; } /* Lesesoftware nicht ohne WLAN zurücklassen */
        mod_flag(0);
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
