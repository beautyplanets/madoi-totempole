// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// plugin-main.cpp
// OBS モジュールの入口。libobs のヘッダだけを使う(JUCE のヘッダは入れない)。
#include <obs-module.h>
#include <util/bmem.h>

#include "../host/HostApi.h"
#include "UpdateCheck.h"
#include "UpdateFlow.h"
#include "PropertiesLayout.h"
#include <thread>
#include <chrono>

#include <string>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("MadoiTotemPole", "en-US")

MODULE_EXPORT const char* obs_module_description(void)
{
    return "MadoiTotemPole - VST3 plug-in host for OBS Studio";
}

// vst3-chain-filter.cpp
void register_vst3_chain_filter();
void register_remote_requests();

bool obs_module_load(void)
{
    // 例: %APPDATA%/obs-studio/plugin_config/MadoiTotemPole/
    char* dir = obs_module_config_path("");
    std::string configDir = dir ? dir : "";
    bfree(dir);

    vst3host::setLogFunction([](const std::string& msg) {
        blog(LOG_INFO, "[MadoiTotemPole] %s", msg.c_str());
    });

    vst3host::setTextFunction([](const char* key) { return std::string(obs_module_text(key)); });

    if (!vst3host::initialise(configDir))
    {
        blog(LOG_ERROR, "[MadoiTotemPole] failed to initialise JUCE");
        return false;
    }

    register_vst3_chain_filter();
    std::thread([] { std::this_thread::sleep_for(std::chrono::seconds(18)); proplayout::runLater(run_update_flow); }).detach();
    updatecheck::start(configDir); // 別のスレッドで調べるので、ここでは待たない
    blog(LOG_INFO, "[MadoiTotemPole] loaded (config: %s)", configDir.c_str());
    return true;
}

// obs-websocket を含む全部のモジュールが読み込まれた後に呼ばれる
void obs_module_post_load(void)
{
    register_remote_requests();
}

void obs_module_unload(void)
{
    updatecheck::stop();
    vst3host::shutdown();
    blog(LOG_INFO, "[MadoiTotemPole] unloaded");
}
