// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// CrashTrap.cpp
// __try を使う関数には、破棄の要る C++ のオブジェクトを置けない。そのためほかの処理と分けて、このファイルにまとめている。
#include "CrashTrap.h"

#if defined(_WIN32)
 #define WIN32_LEAN_AND_MEAN
 #define NOMINMAX
 #include <windows.h>
#else
 #include <atomic>
#endif

namespace vst3host {

#if defined(_WIN32)

namespace {

void (*g_callback)(const TrappedFault&) = nullptr;
LPTOP_LEVEL_EXCEPTION_FILTER g_previous = nullptr;
bool g_installed = false;

int trapFilter(EXCEPTION_POINTERS* info, TrappedFault* fault)
{
    const auto* r = info->ExceptionRecord;
    // スタックを使い切ったものと、デバッガー用の例外は受け止めない
    if (r->ExceptionCode == EXCEPTION_STACK_OVERFLOW || r->ExceptionCode == EXCEPTION_BREAKPOINT
        || r->ExceptionCode == EXCEPTION_SINGLE_STEP)
        return EXCEPTION_CONTINUE_SEARCH;
    fault->code = r->ExceptionCode;
    fault->address = r->ExceptionAddress;
    return EXCEPTION_EXECUTE_HANDLER;
}

LONG WINAPI unhandledFilter(EXCEPTION_POINTERS* info)
{
    if (auto* cb = g_callback)
    {
        TrappedFault f;
        f.code = info->ExceptionRecord->ExceptionCode;
        f.address = info->ExceptionRecord->ExceptionAddress;
        // スタックを使い切ったときは、残りがわずかなのでたどらない
        if (f.code != EXCEPTION_STACK_OVERFLOW)
            f.numFrames = RtlCaptureStackBackTrace(0, TrappedFault::maxFrames, const_cast<void**>(f.frames), nullptr);
        cb(f);
    }
    return g_previous != nullptr ? g_previous(info) : EXCEPTION_CONTINUE_SEARCH;
}

} // namespace

bool runTrapped(void (*fn)(void*), void* context, TrappedFault& fault)
{
    __try
    {
        fn(context);
        return true;
    }
    __except (trapFilter(GetExceptionInformation(), &fault))
    {
        return false;
    }
}

void trapUnhandled(void (*callback)(const TrappedFault&))
{
    g_callback = callback;
    if (!g_installed)
    {
        g_previous = SetUnhandledExceptionFilter(unhandledFilter);
        g_installed = true;
    }
}

void untrapUnhandled()
{
    g_callback = nullptr;
    if (!g_installed)
        return;
    const auto current = SetUnhandledExceptionFilter(g_previous);
    if (current == unhandledFilter)
    {
        g_installed = false;
        return;
    }
    // 後から別の処理が入っていた。そこから呼ばれ続けるので、元に戻し、この DLL を外されないようにする
    SetUnhandledExceptionFilter(current);
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                       reinterpret_cast<LPCWSTR>(&unhandledFilter), &self);
}

const void* moduleBaseOf(const void* address)
{
    MEMORY_BASIC_INFORMATION info = {};
    if (address == nullptr || VirtualQuery(address, &info, sizeof(info)) == 0 || info.Type != MEM_IMAGE)
        return nullptr;
    return info.AllocationBase;
}

std::uint32_t currentThreadId()
{
    return GetCurrentThreadId();
}

bool isSystemShuttingDown()
{
    return GetSystemMetrics(SM_SHUTTINGDOWN) != 0;
}

#else // Windows 以外(開発中の動作確認用)。C++ の例外だけ受け止める

bool runTrapped(void (*fn)(void*), void* context, TrappedFault& fault)
{
    try
    {
        fn(context);
        return true;
    }
    catch (...)
    {
        fault.code = 0xE06D7363;
        return false;
    }
}

void trapUnhandled(void (*)(const TrappedFault&)) {}
void untrapUnhandled() {}
const void* moduleBaseOf(const void*) { return nullptr; }

std::uint32_t currentThreadId()
{
    static std::atomic<std::uint32_t> next { 1 };
    thread_local const std::uint32_t id = next++;
    return id;
}

bool isSystemShuttingDown() { return false; }

#endif

} // namespace vst3host
