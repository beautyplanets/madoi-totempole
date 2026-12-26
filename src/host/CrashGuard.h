// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// CrashGuard.h
// チェーンに入れたプラグインが落ちたときの備え。
//   1. 音の処理中に落ちたら受け止めて、そのプラグインだけ止める(ChainHost::process)。OBS は動き続ける
//   2. OBS ごと落ちたら、次の起動で、落ちたときに動いていたプラグインを「止めたプラグイン」に入れ、読み込まずに始める
// 2 のために、プラグインを呼ぶ前後で crash-guard.bin(メモリに割り当てたファイル)へ印を付ける。
// 書き込みはメモリへの代入だけなので音声スレッドからも使える。プロセスが落ちても、書いた内容は Windows がファイルに残す。
//
// 止めたプラグインの一覧は stopped-plugins.xml、記録は scan.log(OBS のログにも出る)。
// 特記がない限りメッセージスレッドから呼ぶ。
#pragma once

#include "CrashTrap.h"
#include "JuceIncludes.h"

namespace vst3host::crashguard {

enum class Op : std::uint32_t
{
    process = 1,   // 音の処理
    load,          // 読み込みと準備
    state,         // 設定の取り出し
    editor,        // エディタを開く・閉じる
    release,       // 片付け
    background,    // 上のどれでもない所(プラグインが自分で動かしている処理、画面の操作など)
};

// 起動時に 1 回。前回落ちていたら原因を調べ、止めるプラグインを決めてから、新しい記録を始める。
// scan.log に書くので、PluginCatalog を作った後、チェーンを作る前に呼ぶ
void start(const juce::File& configDir);
// 正常に終わるとき。これが呼ばれずに終わっていたら、次の起動で「落ちた」とみなす
void stop();

// プラグインの番号(印に使う)。同じものには同じ番号を返す。空きが無ければ -1
int registerPlugin(const juce::PluginDescription& desc);
// 読み込んだプラグインの DLL を覚える。プラグインが自分で動かしている処理の中で落ちたときに、どのプラグインか分かるようにする
void rememberModule(int plugin, juce::AudioPluginInstance& instance);

// チェーンの番号(任意スレッド)と、その並び(ログに残す)。空きが無ければ -1
int acquireChain();
void releaseChain(int chain);
void describeChain(int chain, const juce::String& pluginNames);

// この変数がある間、そのプラグインを呼んでいる印を付ける。任意スレッド
class ScopedCall
{
public:
    ScopedCall(int plugin, Op op, int chain) noexcept;
    ~ScopedCall() noexcept;

private:
    int index = -1;
    JUCE_DECLARE_NON_COPYABLE(ScopedCall)
};

// ---- 止めたプラグイン ----
// プラグインのファイルが更新されていたら、止めるのをやめて false を返す
bool isStopped(const juce::PluginDescription& desc);
void allow(const juce::PluginDescription& desc);
// OBS を動かしたまま止めたとき(1 の場合)に呼ぶ
void stoppedWhileRunning(const juce::PluginDescription& desc, int plugin, int chain, const TrappedFault& fault);
// まだ知らせていない、止めたプラグインの名前。呼ぶと「知らせた」ことになる
juce::StringArray takeUnannounced();

} // namespace vst3host::crashguard
