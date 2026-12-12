#include "iv.h"
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>

iv_api iv;

static void *lib;

static void *sym(const char *name, int required, int *missing)
{
    void *p = dlsym(lib, name);
    if (!p && required) {
        fprintf(stderr, "hassframe: Symbol %s fehlt in libinkview\n", name);
        (*missing)++;
    }
    return p;
}

#define REQ(n) *(void **)(&iv.n) = sym(#n, 1, &missing)
#define OPT(n) *(void **)(&iv.n) = sym(#n, 0, &missing)

int iv_load(void)
{
    const char *override = getenv("HASSFRAME_INKVIEW");
    const char *names[] = { override, "libinkview.so", "/ebrmain/lib/libinkview.so", NULL };
    int missing = 0;

    for (int i = 0; i < 3 && !lib; i++)
        if (names[i]) lib = dlopen(names[i], RTLD_NOW | RTLD_GLOBAL);
    if (!lib) {
        fprintf(stderr, "hassframe: libinkview.so nicht ladbar: %s\n", dlerror());
        return -1;
    }

    REQ(OpenScreen); REQ(InkViewMain); REQ(CloseApp);
    REQ(ScreenWidth); REQ(ScreenHeight); REQ(ClearScreen);
    REQ(FillArea); REQ(DrawLine); REQ(OpenFont); REQ(SetFont);
    REQ(DrawTextRect); REQ(StringWidth);
    REQ(FullUpdate); REQ(SoftUpdate); REQ(PartialUpdate);
    REQ(SetHardTimer); REQ(GetBatteryPower); REQ(IsCharging);

    OPT(SetPanelType); OPT(iv_get_default_font);
    OPT(SetFrontlightState); OPT(SetFrontlightStateEx); OPT(SetFrontlightEnabled);
    OPT(SetAutoPowerOff); OPT(BanSleep); OPT(ForcingSleep); OPT(GetSleepmode); OPT(NetDisconnect); OPT(WiFiPower);
    OPT(QueryNetwork); OPT(NetConnect); OPT(NetConnect2); OPT(NetConnectSilent);
    OPT(SetOrientation); OPT(CloseFont);
    OPT(SetFlightMode); OPT(IsFlightModeEnabled); OPT(GetSoftwareVersion);
    if (getenv("HASSFRAME_NO_FLIGHTMODE")) iv.SetFlightMode = NULL; /* Test: ältere Firmware */

    return missing ? -1 : 0;
}
