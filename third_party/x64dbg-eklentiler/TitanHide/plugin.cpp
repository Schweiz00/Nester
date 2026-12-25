#include "plugin.h"
#include <windows.h>
#include <stdio.h>
#include <string>
#include "surucu/TitanHide.h"

static DWORD pid = 0;
static bool hidden = false;
static std::string driverName = "TitanHide";

static ULONG GetTitanHideOptions()
{
    duint options = 0;
    if (!BridgeSettingGetUint("TitanHide", "Options", &options))
        options = 0xffffffff;
    return (ULONG)options;
}

static bool TitanHideCall(HIDE_COMMAND Command)
{
    auto path = "\\\\.\\" + driverName;
    HANDLE hDevice = CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, 0, OPEN_EXISTING, 0, 0);
    if (hDevice == INVALID_HANDLE_VALUE)
    {
        _plugin_logputs("[" PLUGIN_NAME "] TitanHide sürücüsü açılamadı: sürücü kurulu ve çalışır durumda değil ya da adı farklı (TitanHideName ile değiştirilir)");
        return false;
    }
    HIDE_INFO HideInfo;
    HideInfo.Command = Command;
    HideInfo.Pid = pid;
    HideInfo.Type = GetTitanHideOptions();
    DWORD written = 0;
    auto result = false;
    if (WriteFile(hDevice, &HideInfo, sizeof(HIDE_INFO), &written, 0))
    {
        _plugin_logprintf("[" PLUGIN_NAME "] Süreç %s\n", Command == UnhidePid ? "yeniden görünür" : "gizlendi");
        result = true;
    }
    else
    {
        _plugin_logputs("[" PLUGIN_NAME "] Sürücüye yazılamadı");
    }
    CloseHandle(hDevice);
    return result;
}

static bool cbTitanHide(int argc, char* argv[])
{
    if (!hidden)
    {
        _plugin_logprintf("[" PLUGIN_NAME "] Süreç gizleniyor: PID %X (%u)\n", pid, pid);
        if (TitanHideCall(HidePid))
        {
            DbgCmdExecDirect("hide");
            hidden = true;
        }
    }
    return hidden;
}

static bool cbTitanUnhide(int argc, char* argv[])
{
    if (hidden)
    {
        _plugin_logprintf("[" PLUGIN_NAME "] Süreç görünür yapılıyor: PID %X (%u)\n", pid, pid);
        if (TitanHideCall(UnhidePid))
            hidden = false;
    }
    return !hidden;
}

static bool cbTitanHideOptions(int argc, char* argv[])
{
    if (argc < 2)
    {
        _plugin_logprintf("[" PLUGIN_NAME "] Seçenekler: 0x%08X\n", GetTitanHideOptions());
    }
    else
    {
        duint options = DbgValFromString(argv[1]);
        BridgeSettingSetUint("TitanHide", "Options", options & 0xffffffff);
        if (hidden)
            TitanHideCall(HidePid);
        _plugin_logprintf("[" PLUGIN_NAME "] Yeni seçenekler: 0x%08X\n", GetTitanHideOptions());
    }
    return true;
}

static bool cbTitanHideName(int argc, char* argv[])
{
    if (argc < 2)
    {
        _plugin_logprintf("[" PLUGIN_NAME "] Sürücünün adı: '%s'\n", driverName.c_str());
    }
    else
    {
        driverName = argv[1];
        BridgeSettingSet("TitanHide", "DriverName", driverName.c_str());
        _plugin_logprintf("[" PLUGIN_NAME "] Sürücünün yeni adı: '%s'\n", driverName.c_str());
    }
    return true;
}

PLUG_EXPORT void CBCREATEPROCESS(CBTYPE cbType, PLUG_CB_CREATEPROCESS* info)
{
    pid = info->fdProcessInfo->dwProcessId;
}

PLUG_EXPORT void CBATTACH(CBTYPE cbType, PLUG_CB_ATTACH* info)
{
    pid = info->dwProcessId;
}

PLUG_EXPORT void CBSYSTEMBREAKPOINT(CBTYPE cbType, PLUG_CB_SYSTEMBREAKPOINT* info)
{
    char argv0[] = "TitanHide";
    char* argv = argv0;
    cbTitanHide(1, &argv);
}

PLUG_EXPORT void CBSTOPDEBUG(CBTYPE cbType, PLUG_CB_STOPDEBUG* info)
{
    char argv0[] = "TitanUnhide";
    char* argv = argv0;
    cbTitanUnhide(1, &argv);
}

void TitanHideInit(PLUG_INITSTRUCT* initStruct)
{
    char setting[MAX_SETTING_SIZE] = "";
    BridgeSettingGet("TitanHide", "DriverName", setting);
    if (setting[0] != '\0')
    {
        driverName = setting;
    }

    _plugin_registercommand(pluginHandle, "TitanHide", cbTitanHide, true);
    _plugin_registercommand(pluginHandle, "TitanUnhide", cbTitanUnhide, true);
    _plugin_registercommand(pluginHandle, "TitanHideOptions", cbTitanHideOptions, false);
    _plugin_registercommand(pluginHandle, "TitanHideName", cbTitanHideName, false);

    // Nester: eklenti program calisirken yuklendiyse surec olusma olayi ve ilk kesme kacirilmistir: surec hemen gizlenir
    if (DbgIsDebugging() && (pid = (DWORD)DbgValFromString("$pid")) != 0)
    {
        char argv0[] = "TitanHide";
        char* argv = argv0;
        cbTitanHide(1, &argv);
    }
}

void TitanHideStop()
{
    _plugin_unregistercommand(pluginHandle, "TitanHideName");
    _plugin_unregistercommand(pluginHandle, "TitanHideOptions");
    _plugin_unregistercommand(pluginHandle, "TitanUnhide");
    _plugin_unregistercommand(pluginHandle, "TitanHide");
}
