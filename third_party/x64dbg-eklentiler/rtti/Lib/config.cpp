#include "config.h"
#include "..\pluginmain.h"
#include "ini.h"

std::string config_path;
settings_t settings;

void SetConfigPath()
{
    // Nester: next to the other settings instead of the current directory, which belongs to the analysed program
    char szFolder[MAX_PATH] = "";
    WideCharToMultiByte(CP_ACP, 0, BridgeUserDirectory(), -1, szFolder, MAX_PATH, nullptr, nullptr);
    config_path = std::string(szFolder) + "\\Rtti.ini";
}

void LoadConfig()
{
    IniManager iniReader(config_path);
    settings.auto_label_vftable = iniReader.ReadBoolean("settings", "auto_label_vftable", true);
    settings.show_rtti_comments = iniReader.ReadBoolean("settings", "show_rtti_comments", false);
}

void SaveConfig()
{
    IniManager iniWriter(config_path);
    iniWriter.WriteBoolean("settings", "auto_label_vftable", settings.auto_label_vftable);
    iniWriter.WriteBoolean("settings", "show_rtti_comments", settings.show_rtti_comments);

    _plugin_menuentrysetchecked(pluginHandle, MENU_AUTO_LABEL_VFTABLE, settings.auto_label_vftable);
    _plugin_menuentrysetchecked(pluginHandle, MENU_SHOW_RTTI_COMMENTS, settings.show_rtti_comments);
}