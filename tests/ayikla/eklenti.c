// Eklenti denemesi: x64dbg'nin eklenti arayuzunu kullanan en kucuk eklenti (komut + menu). Kitaplik dosyasi gerektirmesin diye adresler calisirken bulunur.
#include <windows.h>
#include <stdio.h>
typedef struct { int pluginHandle; int sdkVersion; int pluginVersion; char pluginName[256]; } PLUG_INITSTRUCT;
typedef struct { HWND hwndDlg; int hMenu, hMenuDisasm, hMenuDump, hMenuStack, hMenuGraph, hMenuMemmap, hMenuSymmod; } PLUG_SETUPSTRUCT;
typedef struct { int hEntry; } PLUG_CB_MENUENTRY;
#ifdef _WIN64
#define X64DBG "x64dbg.dll"
#else
#define X64DBG "x32dbg.dll"
#endif
static int g_no;
static void yaz(const char* s) { ((void (*)(const char*))GetProcAddress(GetModuleHandleA(X64DBG), "_plugin_logputs"))(s); }
static BYTE komut(int argc, char** argv) { char b[200]; sprintf(b, "eklenti komutu calisti: %s", argc > 1 ? argv[1] : "-"); yaz(b); return 1; }
__declspec(dllexport) BYTE pluginit(PLUG_INITSTRUCT* p) {
  p->sdkVersion = 1, p->pluginVersion = 7, strcpy(p->pluginName, "NesterDeneme"), g_no = p->pluginHandle;
  return ((BYTE (*)(int, const char*, BYTE (*)(int, char**), BYTE))GetProcAddress(GetModuleHandleA(X64DBG), "_plugin_registercommand"))(g_no, "nester_deneme", komut, 0);
}
__declspec(dllexport) BYTE plugstop(void) { return 1; }
__declspec(dllexport) void plugsetup(PLUG_SETUPSTRUCT* p) {
  ((BYTE (*)(int, int, const char*))GetProcAddress(GetModuleHandleA(X64DBG), "_plugin_menuaddentry"))(p->hMenu, 5, "Selam ver");
}
__declspec(dllexport) void CBMENUENTRY(int tur, PLUG_CB_MENUENTRY* p) { if (p->hEntry == 5) yaz("eklenti menusu tiklandi"); }
