// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// UpdateCheck.cpp
#include "UpdateCheck.h"

#include <obs-module.h>
#include <util/platform.h>

#include <windows.h>
#include <shellapi.h>
#include <winhttp.h>

#include <array>
#include <atomic>
#include <cstdio>
#include <ctime>
#include <exception>
#include <memory>
#include <mutex>
#include <system_error>
#include <thread>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "shell32.lib")

// 今の版の番号。installer\MadoiTotemPole.iss の AppVersion を、ビルド時に vcxproj から渡している
#ifndef MADOITOTEMPOLE_VERSION
#error MADOITOTEMPOLE_VERSION is not defined
#endif
#define VERSION_STRING_(x) #x
#define VERSION_STRING(x) VERSION_STRING_(x)

namespace updatecheck {

namespace {

constexpr const char* kCurrentVersion = VERSION_STRING(MADOITOTEMPOLE_VERSION);
static_assert(sizeof(VERSION_STRING(MADOITOTEMPOLE_VERSION)) >= sizeof("0.0.0"), "AppVersion was not found");

// 改造版を配るときは、この 3 つを自分のリポジトリに変える
constexpr const wchar_t* kApiHost = L"api.github.com";
constexpr const wchar_t* kApiPath = L"/repos/beautyplanets/madoi-totempole/releases/latest";
constexpr const wchar_t* kDownloadPage = L"https://github.com/beautyplanets/madoi-totempole/releases/latest";

constexpr long long kIntervalSeconds = 24 * 60 * 60;
constexpr int kTimeoutMs = 5000;
constexpr size_t kMaxResponse = 1024 * 1024;

struct State
{
    std::mutex mutex;
    std::atomic<bool> stopped { false }; // 変えるときは mutex を取る。true になった後は libobs を呼ばない
    std::string file;
    bool enabled = true;
    bool running = false;
    long long checkedAt = 0; // 最後に調べられた時刻(UNIX 時刻)
    std::string latest;      // そのときの最新版
};

// 通信のスレッドも持つので、stop の後まで通信が続いていても消えない
std::shared_ptr<State> g_state;

using Version = std::array<int, 3>;

// "v0.1.2" か "0.1.2"。それ以外は false
bool parseVersion(const std::string& text, Version& v)
{
    char rest = 0;
    const char* s = text.c_str();
    if (*s == 'v')
        ++s;
    return std::sscanf(s, "%6d.%6d.%6d%c", &v[0], &v[1], &v[2], &rest) == 3 && v[0] >= 0 && v[1] >= 0 && v[2] >= 0;
}

struct HandleCloser
{
    void operator()(void* h) const { WinHttpCloseHandle(h); }
};
using Handle = std::unique_ptr<void, HandleCloser>;

// 最新のリリースの情報(JSON)を取る。失敗したら空。
// 送るのは GitHub への普通の問い合わせだけ。今の版の番号や PC の情報は付けない
std::string fetchLatestRelease(const State& state)
{
    Handle session(WinHttpOpen(L"MadoiTotemPole", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                               WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session || !WinHttpSetTimeouts(session.get(), kTimeoutMs, kTimeoutMs, kTimeoutMs, kTimeoutMs))
        return {};
    Handle connection(WinHttpConnect(session.get(), kApiHost, INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!connection)
        return {};
    Handle request(WinHttpOpenRequest(connection.get(), L"GET", kApiPath, nullptr, WINHTTP_NO_REFERER,
                                      WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!request || !WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
        || !WinHttpReceiveResponse(request.get(), nullptr))
        return {};

    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX)
        || status != 200)
        return {};

    std::string body;
    char buffer[8192];
    while (!state.stopped)
    {
        DWORD read = 0;
        if (!WinHttpReadData(request.get(), buffer, sizeof(buffer), &read))
            return {};
        if (read == 0)
            return body;
        body.append(buffer, read);
        if (body.size() > kMaxResponse)
            return {};
    }
    return {};
}

// 以下 3 つは state.mutex を取って呼ぶ
void load(State& state)
{
    obs_data_t* data = obs_data_create_from_json_file(state.file.c_str());
    if (!data)
        return;
    obs_data_set_default_bool(data, "enabled", true);
    state.enabled = obs_data_get_bool(data, "enabled");
    state.checkedAt = obs_data_get_int(data, "checked_at");
    state.latest = obs_data_get_string(data, "latest");
    obs_data_release(data);
}

void save(const State& state)
{
    obs_data_t* data = obs_data_create();
    obs_data_set_bool(data, "enabled", state.enabled);
    obs_data_set_int(data, "checked_at", state.checkedAt);
    obs_data_set_string(data, "latest", state.latest.c_str());
    if (!obs_data_save_json_safe(data, state.file.c_str(), "tmp", nullptr))
        blog(LOG_WARNING, "[MadoiTotemPole] could not save %s", state.file.c_str());
    obs_data_release(data);
}

void applyResponse(State& state, const std::string& body)
{
    obs_data_t* data = body.empty() ? nullptr : obs_data_create_from_json(body.c_str());
    const std::string tag = data ? obs_data_get_string(data, "tag_name") : "";
    obs_data_release(data);

    Version v;
    if (!parseVersion(tag, v)) // 通信できなかったときも含む。次に OBS を起動したときに、また調べる
    {
        blog(LOG_INFO, "[MadoiTotemPole] update check: no answer");
        return;
    }
    state.latest = std::to_string(v[0]) + "." + std::to_string(v[1]) + "." + std::to_string(v[2]);
    state.checkedAt = (long long)std::time(nullptr);
    save(state);
    blog(LOG_INFO, "[MadoiTotemPole] update check: latest %s, this is %s", state.latest.c_str(), kCurrentVersion);
}

void run(const std::shared_ptr<State>& state)
{
    std::string body;
    try
    {
        body = fetchLatestRelease(*state);
    }
    catch (const std::exception&) // メモリ不足など。調べられなかったことにする
    {
    }
    std::lock_guard<std::mutex> lock(state->mutex);
    state->running = false;
    if (!state->stopped && state->enabled)
        applyResponse(*state, body);
}

// state->mutex を取って呼ぶ
void checkIfDue(const std::shared_ptr<State>& state)
{
    const long long elapsed = (long long)std::time(nullptr) - state->checkedAt;
    if (!state->enabled || state->running || (elapsed >= 0 && elapsed < kIntervalSeconds))
        return;
    try
    {
        // 終わりを待たないので切り離す。通信の途中で OBS がこの DLL を外しても、
        // スレッドが終わるまで DLL はメモリに残る(MSVC の std::thread が参照を持つ)
        std::thread([state] { run(state); }).detach();
        state->running = true;
    }
    catch (const std::system_error&) // スレッドを作れなかった
    {
    }
}

} // namespace

void start(const std::string& configDir)
{
    auto state = std::make_shared<State>();
    os_mkdirs(configDir.c_str());
    state->file = configDir;
    if (!state->file.empty() && state->file.back() != '/' && state->file.back() != '\\')
        state->file += '/';
    state->file += "update-check.json";
    g_state = state;

    std::lock_guard<std::mutex> lock(state->mutex);
    load(*state);
    checkIfDue(state);
}

void stop()
{
    if (!g_state)
        return;
    {
        std::lock_guard<std::mutex> lock(g_state->mutex);
        g_state->stopped = true;
    }
    g_state.reset();
}

bool enabled()
{
    if (!g_state)
        return false;
    std::lock_guard<std::mutex> lock(g_state->mutex);
    return g_state->enabled;
}

void setEnabled(bool on)
{
    if (!g_state)
        return;
    std::lock_guard<std::mutex> lock(g_state->mutex);
    g_state->enabled = on;
    save(*g_state);
    checkIfDue(g_state);
}

std::string newerVersion()
{
    if (!g_state)
        return {};
    std::lock_guard<std::mutex> lock(g_state->mutex);
    Version latest, current;
    if (!g_state->enabled || !parseVersion(g_state->latest, latest) || !parseVersion(kCurrentVersion, current)
        || latest <= current)
        return {};
    return g_state->latest;
}

void openDownloadPage()
{
    ShellExecuteW(nullptr, L"open", kDownloadPage, nullptr, nullptr, SW_SHOWNORMAL);
}

} // namespace updatecheck
