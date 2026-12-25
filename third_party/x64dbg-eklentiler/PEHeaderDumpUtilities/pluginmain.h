#pragma once

#include "pluginsdk/bridgemain.h"
#include "pluginsdk/_plugins.h"

// Nester: the unused SDK headers and the prebuilt libraries are left out; everything is linked from source

#define Cmd(x) DbgCmdExecDirect(x)
#define Eval(x) DbgValFromString(x)
#define PLUG_EXPORT extern "C" __declspec(dllexport)

//superglobal variables
extern int pluginHandle;
extern HWND hwndDlg;
extern int hMenu;
extern int hMenuDisasm;
extern int hMenuDump;
extern int hMenuStack;
