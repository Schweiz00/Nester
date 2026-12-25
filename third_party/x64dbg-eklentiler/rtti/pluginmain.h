#pragma once

#include <Windows.h>
#include "pluginsdk/_plugins.h"
#include "pluginsdk/bridgemain.h"


// Nester: the unused SDK headers and the prebuilt libraries are left out; everything is linked from source

#define Cmd(x) DbgCmdExecDirect(x)
#define Eval(x) DbgValFromString(x)
// #define dprintf(x, ...) _plugin_logprintf("[" PLUGIN_NAME "] " x, __VA_ARGS__)
#define dprintf(x, ...) _plugin_logprintf(x, __VA_ARGS__)
#define dputs(x) _plugin_logprintf("[" PLUGIN_NAME "] %s\n", x)
#define PLUG_EXPORT extern "C" __declspec(dllexport)

// superglobal variables
extern int pluginHandle;
extern HWND hwndDlg;
extern int hMenu;
extern int hMenuDisasm;
extern int hMenuDump;
extern int hMenuStack;

enum
{
    MENU_AUTO_LABEL_VFTABLE,
    // MENU_DISASM,
    MENU_DUMP_RTTI,
    // MENU_STACK
    MENU_ABOUT,
    MENU_SHOW_RTTI_COMMENTS
};
