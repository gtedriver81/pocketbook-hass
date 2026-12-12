/*
 * Fake-libinkview für Tests auf dem PC: protokolliert alle Zeichenbefehle
 * in $HASSFRAME_LOG (Zeilenformat, wird von render.py zu PNG gemacht) und
 * simuliert Ereignisse/Timer.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef int (*iv_handler)(int, int, int);
typedef void (*iv_timerproc)(void);
typedef struct { int size, bold; } ifont;

static FILE *L;
static int W = 1072, H = 1448;
static const ifont *cur;
static int curcol;
static struct { char name[64]; iv_timerproc tp; int ms; } timers[8];
static int fl_state = -99, fl_enabled = -99;

static void lg(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#include <stdarg.h>
static void lg(const char *fmt, ...)
{
    if (!L) {
        const char *p = getenv("HASSFRAME_LOG");
        L = fopen(p ? p : "/dev/stdout", "w");
        const char *o = getenv("STUB_LANDSCAPE");
        if (o && *o == '1') { W = 1448; H = 1072; }
    }
    va_list a; va_start(a, fmt); vfprintf(L, fmt, a); va_end(a);
    fputc('\n', L); fflush(L);
}

void OpenScreen(void) {}
void CloseApp(void) { lg("CLOSE"); }
int ScreenWidth(void) { if (!L) lg("INIT"); return W; }
int ScreenHeight(void) { if (!L) lg("INIT"); return H; }
void ClearScreen(void) { lg("CLEAR"); }
void FillArea(int x, int y, int w, int h, int c) { lg("FILL %d %d %d %d %d", x, y, w, h, c); }
void DrawLine(int a, int b, int c, int d, int col) { lg("LINE %d %d %d %d %d", a, b, c, d, col); }
ifont *OpenFont(const char *n, int size, int aa) { (void)aa; ifont *f = malloc(sizeof *f); f->size = size; f->bold = strstr(n, "Bold") != NULL; return f; }
void CloseFont(ifont *f) { free(f); }
void SetFont(const ifont *f, int c) { cur = f; curcol = c; }
static int u8len(const char *s) { int n = 0; for (; *s; s++) if ((*s & 0xC0) != 0x80) n++; return n; }
int StringWidth(const char *s) { return (int)(u8len(s) * cur->size * (cur->bold ? 0.68 : 0.58)); }
char *DrawTextRect(int x, int y, int w, int h, const char *s, int flags)
{
    char esc[2048]; int j = 0;
    for (; *s && j < 2040; s++) { if (*s == '\n') { esc[j++] = '\\'; esc[j++] = 'n'; } else esc[j++] = *s; }
    esc[j] = 0;
    lg("TEXT %d %d %d %d %d %d %d %d %s", x, y, w, h, flags, cur->size, cur->bold, curcol, esc);
    return NULL;
}
void FullUpdate(void) { lg("UPDATE full"); }
void SoftUpdate(void) { lg("UPDATE soft"); }
void PartialUpdate(int x, int y, int w, int h) { lg("UPDATE partial %d %d %d %d", x, y, w, h); }
void SetHardTimer(const char *n, iv_timerproc tp, int ms)
{
    lg("TIMER %s %d", n, ms);
    for (int i = 0; i < 8; i++)
        if (!timers[i].tp || !strcmp(timers[i].name, n)) {
            snprintf(timers[i].name, 64, "%s", n); timers[i].tp = tp; timers[i].ms = ms; return;
        }
}
int GetBatteryPower(void) { const char *b = getenv("STUB_BATTERY"); return b ? atoi(b) : 85; }
int IsCharging(void) { return 1; }
void SetPanelType(int t) { lg("PANEL %d", t); }
char *iv_get_default_font(int t) { return t ? "LiberationSans-Bold" : "LiberationSans"; }
void SetFrontlightState(int v) { fl_state = v; lg("FRONTLIGHT state=%d", v); }
void SetFrontlightEnabled(int e) { fl_enabled = e; lg("FRONTLIGHT enabled=%d", e); }
void SetAutoPowerOff(int e) { lg("AUTOPOWEROFF %d", e); }
void BanSleep(int s) { lg("BANSLEEP %d", s); }
void ForcingSleep(void) { lg("SLEEP"); }
int GetSleepmode(void) { return 1; }
static int net = 0x0f02;
int NetDisconnect(void) { lg("NETDISCONNECT"); net = 0x0002; return 0; }
int WiFiPower(int on) { lg("WIFIPOWER %d", on); if (!on) net = 0; return 0; }
static int flight;
int SetFlightMode(int on) { lg("FLIGHTMODE %d", on); flight = on; if (on) net = 0; return 0; }
int IsFlightModeEnabled(void) { return flight; }
char *GetSoftwareVersion(void) { return (char *)"U631.6.8.1234"; }
int NetConnectSilent(const char *n)
{
    (void)n;
    int fail = getenv("STUB_NET_FAIL") != NULL || flight;
    lg("NETCONNECT %s", fail ? "fail" : "ok");
    if (!fail) net = 0x0f02;
    return fail ? -1 : 0;
}
int QueryNetwork(void) { return net; }
static int orient_n;
void SetOrientation(int n)
{
    int land = (n == 1 || n == 2), was = W > H;
    if (land != was) { int t = W; W = H; H = t; }
    orient_n = n;
    lg("ORIENT %d %d %d", n, W, H);
}

/* Ablauf: INIT, dann die Timer "tick" N-mal ausführen, dann Antippen simulieren */
void InkViewMain(iv_handler h)
{
    h(21, 0, 0);
    int rounds = getenv("STUB_ROUNDS") ? atoi(getenv("STUB_ROUNDS")) : 3;
    for (int r = 0; r < rounds; r++) {
        for (int i = 0; i < 8; i++)
            if (timers[i].tp && !strcmp(timers[i].name, "hassframe_tick")) {
                iv_timerproc tp = timers[i].tp; timers[i].tp = NULL;
                lg("# --- tick %d ---", r);
                tp();
            }
        if (r == 0 && getenv("STUB_TAP")) { lg("# --- tap ---"); h(29, 500, 500); }
    }
    h(22, 0, 0);
}
