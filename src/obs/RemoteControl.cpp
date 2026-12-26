// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// RemoteControl.cpp
// obs-websocket とは、libobs の proc_handler を通してやり取りする(リンクもヘッダも要らない)。
#include "RemoteControl.h"

#include <atomic>

namespace remote {

namespace {

// obs-websocket が "callback" で受け取る形。中身は呼び出しの間に写される
struct RequestCallback
{
    Handler handler;
    void* data;
};

proc_handler_t* g_procs = nullptr;
std::atomic<void*> g_vendor { nullptr }; // 入ったら以後は変わらない

} // namespace

bool connect(const char* vendorName)
{
    calldata_t cd = {};
    if (proc_handler_call(obs_get_proc_handler(), "obs_websocket_api_get_ph", &cd))
        g_procs = static_cast<proc_handler_t*>(calldata_ptr(&cd, "ph"));
    calldata_free(&cd);
    if (!g_procs)
    {
        blog(LOG_INFO, "[MadoiTotemPole] obs-websocket not found; remote control is off");
        return false;
    }

    cd = {};
    calldata_set_string(&cd, "name", vendorName);
    proc_handler_call(g_procs, "vendor_register", &cd);
    g_vendor = calldata_ptr(&cd, "vendor");
    calldata_free(&cd);
    if (!g_vendor)
        blog(LOG_WARNING, "[MadoiTotemPole] failed to register with obs-websocket");
    return g_vendor != nullptr;
}

void addRequest(const char* type, Handler handler)
{
    RequestCallback callback { handler, nullptr };
    calldata_t cd = {};
    calldata_set_ptr(&cd, "vendor", g_vendor);
    calldata_set_string(&cd, "type", type);
    calldata_set_ptr(&cd, "callback", &callback);
    proc_handler_call(g_procs, "vendor_request_register", &cd);
    if (!calldata_bool(&cd, "success"))
        blog(LOG_WARNING, "[MadoiTotemPole] failed to register the request '%s'", type);
    calldata_free(&cd);
}

void emitEvent(const char* type, obs_data_t* data)
{
    void* vendor = g_vendor;
    if (!vendor)
        return;
    calldata_t cd = {};
    calldata_set_ptr(&cd, "vendor", vendor);
    calldata_set_string(&cd, "type", type);
    calldata_set_ptr(&cd, "data", data);
    proc_handler_call(g_procs, "vendor_event_emit", &cd);
    calldata_free(&cd);
}

} // namespace remote
