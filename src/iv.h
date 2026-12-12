/*
 * Minimale InkView-Anbindung per dlopen().
 *
 * Die App wird NICHT gegen libinkview.so gelinkt, sondern lädt die
 * Bibliothek der Firmware zur Laufzeit. So braucht der Build kein
 * PocketBook-SDK, und Funktionen, die es nur in neueren Firmwares gibt
 * (z.B. SetFrontlightEnabled), sind einfach optional (Zeiger == NULL).
 */
#ifndef IV_H
#define IV_H

/* Konstanten aus inkview.h (SDK 6.x) */
#define EVT_INIT        21
#define EVT_EXIT        22
#define EVT_SHOW        23
#define EVT_HIDE        24
#define EVT_KEYPRESS    25
#define EVT_POINTERUP   29
#define EVT_FOREGROUND  151
#define EVT_BACKGROUND  152

#define IV_KEY_POWER    0x01
#define IV_KEY_HOME     0x1a
#define IV_KEY_BACK     0x1b

#define ALIGN_LEFT      1
#define ALIGN_CENTER    2
#define ALIGN_RIGHT     4
#define VALIGN_TOP      16
#define VALIGN_MIDDLE   32
#define VALIGN_BOTTOM   64
#define DOTS            512

#define PANEL_DISABLED  0
#define NET_CONNECTED   0x0f00

#define BLACK 0x000000
#define DGRAY 0x555555
#define LGRAY 0xaaaaaa
#define WHITE 0xffffff

typedef struct ifont_s ifont; /* opak */
typedef int (*iv_handler)(int type, int par1, int par2);
typedef void (*iv_timerproc)(void);

typedef struct {
    /* Pflicht */
    void  (*OpenScreen)(void);
    void  (*InkViewMain)(iv_handler h);
    void  (*CloseApp)(void);
    int   (*ScreenWidth)(void);
    int   (*ScreenHeight)(void);
    void  (*ClearScreen)(void);
    void  (*FillArea)(int x, int y, int w, int h, int color);
    void  (*DrawLine)(int x1, int y1, int x2, int y2, int color);
    ifont*(*OpenFont)(const char *name, int size, int aa);
    void  (*SetFont)(const ifont *font, int color);
    char *(*DrawTextRect)(int x, int y, int w, int h, const char *s, int flags);
    int   (*StringWidth)(const char *s);
    void  (*FullUpdate)(void);
    void  (*SoftUpdate)(void);
    void  (*PartialUpdate)(int x, int y, int w, int h);
    void  (*SetHardTimer)(const char *name, iv_timerproc tp, int ms);
    int   (*GetBatteryPower)(void);
    int   (*IsCharging)(void);

    /* Optional (je nach Firmware) */
    void  (*SetPanelType)(int type);
    char *(*iv_get_default_font)(int type);
    void  (*SetFrontlightState)(int v);
    void  (*SetFrontlightStateEx)(int v, int temporary);
    void  (*SetFrontlightEnabled)(int en);
    void  (*SetAutoPowerOff)(int en);
    void  (*BanSleep)(int sec);
    void  (*ForcingSleep)(void);
    int   (*GetSleepmode)(void);   /* sofort schlafen, Hard-Timer wecken wieder */
    int   (*NetDisconnect)(void);
    int   (*WiFiPower)(int on);          /* WLAN-Chip an/aus (NetDisconnect lässt ihn an) */
    int   (*QueryNetwork)(void);
    int   (*SetFlightMode)(int on);      /* ab Firmware 6.5: WLAN+BT aus, Netzverwaltung bleibt an */
    int   (*IsFlightModeEnabled)(void);  /* gibt bool zurück: nur das unterste Byte zählt */
    char *(*GetSoftwareVersion)(void);
    int   (*NetConnect)(const char *name);
    int   (*NetConnect2)(const char *name, int showHourglass);
    int   (*NetConnectSilent)(const char *name);
    void  (*CloseFont)(ifont *f);
    void  (*SetOrientation)(int n);  /* 0 = hoch, 1 = quer 90°, 2 = quer 270°, 3 = hoch 180° */
} iv_api;

extern iv_api iv;

/* 0 = ok, sonst Fehlermeldung nach stderr */
int iv_load(void);

#endif
