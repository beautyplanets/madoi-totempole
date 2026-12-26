// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// CrashTrap.h
// プラグインが落ちたときの、OS に頼る部分(Windows の構造化例外)。JUCE にも libobs にも依存しない。
#pragma once

#include <cstdint>

namespace vst3host {

struct TrappedFault
{
    static constexpr int maxFrames = 48;

    std::uint32_t code = 0;          // Windows の例外コード(0xC0000005 = 不正なメモリアクセス など)
    const void* address = nullptr;   // 落ちた場所
    // 落ちたスレッドの呼び出し元をたどったもの(近い順)。trapUnhandled のときだけ入る
    const void* frames[maxFrames] = {};
    int numFrames = 0;
};

// fn(context) を呼ぶ。中で落ちたら false を返し、内容を fault に入れる。プラグインが自分で処理した例外は対象にならない。
// スタックを使い切ったときは続けられないので、受け止めない(OBS ごと落ちる)
bool runTrapped(void (*fn)(void*), void* context, TrappedFault& fault);

// 誰も受け止めなかった例外で OBS が落ちる直前に、落ちたスレッドの上で callback を呼ぶ。その後は、前からあった処理(OBS のクラッシュ報告)へ進む
void trapUnhandled(void (*callback)(const TrappedFault&));
void untrapUnhandled();

// address を含むモジュール(DLL)の先頭。無ければ nullptr。ロックもメモリ確保もしない
const void* moduleBaseOf(const void* address);

std::uint32_t currentThreadId();
bool isSystemShuttingDown(); // Windows の終了・サインアウトの途中か

} // namespace vst3host
