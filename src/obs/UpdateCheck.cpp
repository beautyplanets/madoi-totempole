// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// UpdateCheck.cpp
#include "UpdateCheck.h"

#include <obs-module.h>
#include <util/platform.h>

#include <windows.h>
#include <bcrypt.h>
#include <shellapi.h>
#include <winhttp.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <ctime>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <system_error>
#include <thread>

#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "shell32.lib")

// 今の版の番号。installer\MadoiTotemPole.iss の AppVersion を、ビルド時に vcxproj から渡している
#ifndef MADOI_APP_VERSION
#error MADOI_APP_VERSION is not defined
#endif
#define VERSION_STRING_(x) #x
#define VERSION_STRING(x) VERSION_STRING_(x)

namespace updatecheck {

namespace {

constexpr const char* kCurrentVersion = VERSION_STRING(MADOI_APP_VERSION);

// 改造版を配るときは、この 4 つと下の installerName を自分のリポジトリに変える
constexpr const wchar_t* kApiHost = L"api.github.com";
constexpr const wchar_t* kApiPath = L"/repos/beautyplanets/madoi-totempole/releases/latest";
constexpr const wchar_t* kDownloadHost = L"github.com";
constexpr const wchar_t* kDownloadPath = L"/beautyplanets/madoi-totempole/releases/download/"; // この後に タグ/ファイル名
constexpr const wchar_t* kDownloadPage = L"https://github.com/beautyplanets/madoi-totempole/releases/latest";

constexpr long long kIntervalSeconds = 24 * 60 * 60;
constexpr int kTimeoutMs = 5000;
constexpr size_t kMaxResponse = 1024 * 1024;
constexpr size_t kMaxInstaller = 200 * 1024 * 1024;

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

// https で取ってくる。失敗したか、progress が false を返したら false。
// 送るのは普通の問い合わせだけ。今の版の番号や PC の情報は付けない
bool httpGet(const wchar_t* host, const std::wstring& path, size_t maxSize,
             const std::function<bool(size_t received)>& progress, std::string& body)
{
    body.clear();
    Handle session(WinHttpOpen(L"MadoiTotemPole", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                               WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session || !WinHttpSetTimeouts(session.get(), kTimeoutMs, kTimeoutMs, kTimeoutMs, kTimeoutMs))
        return false;
    Handle connection(WinHttpConnect(session.get(), host, INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!connection)
        return false;
    Handle request(WinHttpOpenRequest(connection.get(), L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                      WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!request || !WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
        || !WinHttpReceiveResponse(request.get(), nullptr))
        return false;

    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX)
        || status != 200)
        return false;

    std::string buffer(64 * 1024, '\0');
    while (progress(body.size()))
    {
        DWORD read = 0;
        if (!WinHttpReadData(request.get(), &buffer[0], (DWORD)buffer.size(), &read))
            return false;
        if (read == 0)
            return true;
        body.append(buffer, 0, read);
        if (body.size() > maxSize)
            return false;
    }
    return false;
}

// 最新のリリースの情報(JSON)を取る。失敗したら空
std::string fetchLatestRelease(const State& state)
{
    std::string body;
    if (!httpGet(kApiHost, kApiPath, kMaxResponse, [&](size_t) { return !state.stopped; }, body))
        return {};
    return body;
}

std::string versionText(const Version& v)
{
    return std::to_string(v[0]) + "." + std::to_string(v[1]) + "." + std::to_string(v[2]);
}

std::string installerName(const Version& v)
{
    return "MadoiTotemPole-" + versionText(v) + "-setup.exe";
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
    state.latest = versionText(v);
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

//------------------------------------------------------------------------------
// 更新
//------------------------------------------------------------------------------
struct Installer
{
    std::wstring path; // kDownloadHost の中の場所
    std::string name, sha256;
    size_t size = 0;
};

// リリースの情報から、今より新しい版のインストーラーを探す。libobs を使う
bool findInstaller(const std::string& release, Installer& found)
{
    obs_data_t* data = release.empty() ? nullptr : obs_data_create_from_json(release.c_str());
    if (!data)
        return false;
    const std::string tag = obs_data_get_string(data, "tag_name");
    Version v, current;
    bool ok = false;
    if (parseVersion(tag, v) && parseVersion(kCurrentVersion, current) && v > current)
    {
        found.name = installerName(v);
        found.path = kDownloadPath;
        for (const std::string& part : { tag, std::string("/"), found.name }) // どちらも英数字と記号だけ
            found.path.append(part.begin(), part.end());

        obs_data_array_t* assets = obs_data_get_array(data, "assets");
        for (size_t i = 0; i < obs_data_array_count(assets); ++i)
        {
            obs_data_t* asset = obs_data_array_item(assets, i);
            const std::string digest = obs_data_get_string(asset, "digest"); // "sha256:(16 進 64 桁)"
            if (found.name == obs_data_get_string(asset, "name") && digest.size() == 7 + 64
                && digest.compare(0, 7, "sha256:") == 0)
            {
                found.sha256 = digest.substr(7);
                found.size = (size_t)obs_data_get_int(asset, "size");
                ok = found.size > 0 && found.size <= kMaxInstaller;
            }
            obs_data_release(asset);
        }
        obs_data_array_release(assets);
    }
    obs_data_release(data);
    return ok;
}

std::filesystem::path downloadDir()
{
    return std::filesystem::temp_directory_path() / L"MadoiTotemPole-update";
}

bool download(State& state, Download& d)
{
    const auto goOn = [&] { return !state.stopped && !d.cancelled; };
    const std::string release = fetchLatestRelease(state);
    Installer installer;
    {
        std::lock_guard<std::mutex> lock(state.mutex);
        if (!goOn() || !findInstaller(release, installer))
            return false;
    }
    std::string body;
    const auto progress = [&](size_t received) {
        d.percent = (int)((std::min)(received, installer.size) * 100 / installer.size);
        return goOn();
    };
    if (!httpGet(kDownloadHost, installer.path, installer.size, progress, body) || body.size() != installer.size)
        return false;

    const auto dir = downloadDir();
    std::filesystem::create_directories(dir);
    const auto file = dir / installer.name;
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(body.data(), (std::streamsize)body.size());
    out.close();
    if (!out)
        return false;
    d.file = file.wstring();
    d.sha256 = installer.sha256;
    return true;
}

struct FileCloser
{
    void operator()(void* h) const { CloseHandle(h); }
};
using FileHandle = std::unique_ptr<void, FileCloser>;

bool hasSha256(HANDLE file, const std::string& expected)
{
    LARGE_INTEGER size;
    if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0 || size.QuadPart > (LONGLONG)kMaxInstaller)
        return false;
    std::string data((size_t)size.QuadPart, '\0');
    DWORD read = 0;
    if (!ReadFile(file, &data[0], (DWORD)data.size(), &read, nullptr) || read != data.size())
        return false;
    unsigned char hash[32];
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, (PUCHAR)&data[0], (ULONG)data.size(), hash, sizeof(hash)) != 0)
        return false;
    std::string text;
    for (unsigned char h : hash)
    {
        char hex[3];
        std::snprintf(hex, sizeof(hex), "%02x", h);
        text += hex;
    }
    return text == expected;
}

// この DLL が入っているフォルダ。インストーラーが置く形(...\MadoiTotemPole\MadoiTotemPole.dll)でなければ空
std::wstring installedDir()
{
    HMODULE module = nullptr;
    wchar_t path[4096];
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)&installedDir, &module))
        return {};
    const DWORD length = GetModuleFileNameW(module, path, (DWORD)std::size(path));
    if (length == 0 || length >= std::size(path))
        return {};
    const auto dir = std::filesystem::absolute(path).lexically_normal().make_preferred().parent_path();
    return _wcsicmp(dir.filename().c_str(), L"MadoiTotemPole") == 0 ? dir.wstring() : std::wstring();
}

// obs-frontend-api.dll の関数。リンクしないで、読み込み済みのものを使う
template <typename Fn>
Fn frontend(const char* name)
{
    HMODULE module = GetModuleHandleW(L"obs-frontend-api.dll");
    return module ? (Fn)GetProcAddress(module, name) : nullptr;
}
using ActiveFn = bool (*)();
using WindowFn = void* (*)();
constexpr const char* kActiveFunctions[] = { "obs_frontend_streaming_active", "obs_frontend_recording_active",
                                             "obs_frontend_replay_buffer_active", "obs_frontend_virtualcam_active" };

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

    std::error_code ignored; // 前の更新で使ったインストーラーを片付ける。まだ動いていれば、次の起動で消える
    std::filesystem::remove_all(downloadDir(), ignored);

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

bool canInstall()
{
    for (const char* name : kActiveFunctions)
        if (!frontend<ActiveFn>(name))
            return false;
    return g_state && obsMainWindow() && !installedDir().empty();
}

bool outputsActive()
{
    for (const char* name : kActiveFunctions)
        if (auto active = frontend<ActiveFn>(name))
            if (active())
                return true;
    return false;
}

bool canRestartObs()
{
    int count = 0;
    LocalFree(CommandLineToArgvW(GetCommandLineW(), &count));
    return count == 1;
}

std::shared_ptr<Download> startDownload()
{
    auto result = std::make_shared<Download>();
    try
    {
        if (!g_state)
            throw std::runtime_error("not started");
        std::thread([state = g_state, result] {
            try
            {
                result->ok = download(*state, *result);
            }
            catch (const std::exception&) // ファイルに書けない、メモリ不足など
            {
            }
            result->finished = true;
        }).detach();
    }
    catch (const std::exception&) // スレッドを作れなかった
    {
        result->finished = true;
    }
    return result;
}

Launch launchInstaller(const Download& download)
{
    const std::wstring dir = installedDir();
    // 確かめてから起動するまでの間に、ほかのプログラムが中身を差し替えられないように、書き込みを禁じて開いておく
    HANDLE opened = CreateFileW(download.file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (opened == INVALID_HANDLE_VALUE)
        return Launch::failed;
    FileHandle file(opened);
    if (dir.empty() || !hasSha256(file.get(), download.sha256))
    {
        blog(LOG_WARNING, "[MadoiTotemPole] update: the installer does not match its SHA-256");
        return Launch::failed;
    }

    // /SILENT: 進み具合だけを出す。/WAITPID と /OPENOBS は installer\MadoiTotemPole.iss の [Code] を参照。
    // /NOCLOSEAPPLICATIONS: ほかの OBS が動いていても、勝手に閉じない
    std::wstring args = L"/SILENT /NORESTART /NOCLOSEAPPLICATIONS /DIR=\"" + dir + L"\" /WAITPID="
                        + std::to_wstring(GetCurrentProcessId());
    wchar_t exe[4096];
    const DWORD length = GetModuleFileNameW(nullptr, exe, (DWORD)std::size(exe));
    if (canRestartObs() && length > 0 && length < std::size(exe))
        args += L" /OPENOBS=\"" + std::wstring(exe) + L"\"";

    SHELLEXECUTEINFOW info = { sizeof(info) };
    info.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    info.lpFile = download.file.c_str(); if (const wchar_t* t = _wgetenv(L"MADOI_TEST_INSTALLER")) info.lpFile = t;
    info.lpParameters = args.c_str();
    info.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&info))
        return GetLastError() == ERROR_CANCELLED ? Launch::declined : Launch::failed;
    blog(LOG_INFO, "[MadoiTotemPole] update: installer started");
    return Launch::started;
}

void* obsMainWindow()
{
    auto window = frontend<WindowFn>("obs_frontend_get_main_window");
    return window ? window() : nullptr;
}

} // namespace updatecheck
