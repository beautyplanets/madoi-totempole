// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// WinModule.cpp
// windows.h を使うのはこのファイルだけにしている(JUCE / libobs のヘッダとマクロが衝突しないように)。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

// この DLL 自身のモジュールハンドルを返す
void* vst3host_getThisModuleHandle()
{
    HMODULE module = nullptr;
    ::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         reinterpret_cast<LPCWSTR>(&vst3host_getThisModuleHandle),
                         &module);
    return module;
}

// この DLL 自身のフルパス(UTF-16)を buf に入れる。成功なら true
bool vst3host_getThisModulePath(wchar_t* buf, unsigned size)
{
    HMODULE module = static_cast<HMODULE>(vst3host_getThisModuleHandle());
    if (module == nullptr || buf == nullptr || size == 0)
        return false;
    const DWORD n = ::GetModuleFileNameW(module, buf, size);
    return n > 0 && n < size;
}
