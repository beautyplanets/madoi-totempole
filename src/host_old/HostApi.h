// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// HostApi.h
// OBS側(libobs のヘッダを使う翻訳単位)と JUCE側(JUCE のヘッダを使う翻訳単位)の境界。
// このヘッダは libobs にも JUCE にも依存しない。両者のヘッダを同じ .cpp に混ぜないための仕切り。
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace vst3host {

class ChainHost; // 実体は ChainHost.h(JUCE側)

// ---------------------------------------------------------------------------
// モジュール全体
// ---------------------------------------------------------------------------

// ログの書き出し先(OBS 側で blog につなぐ)。initialise より前に呼ぶ。任意スレッドから呼ばれる
void setLogFunction(std::function<void(const std::string& messageUtf8)> fn);

// 画面に出す文字の取り出し口(OBS 側で obs_module_text につなぐ)。key に対応する UTF-8 の文字を返す。
// initialise より前に呼ぶ。任意スレッドから呼ばれる
void setTextFunction(std::function<std::string(const char* key)> fn);

// obs_module_load から呼ぶ(OBS の UI スレッド = JUCE のメッセージスレッドになる)。
// configDirUtf8: プラグイン一覧などを保存するフォルダ(UTF-8)
bool initialise(const std::string& configDirUtf8);

// obs_module_unload から呼ぶ。
void shutdown();

// 現在のスレッドが JUCE のメッセージスレッドか
bool isMessageThread();

// メッセージスレッド上なら即実行、そうでなければメッセージスレッドへ非同期で投げる
void runOnMessageThread(std::function<void()> fn);

// プラグイン一覧(スキャン)ウィンドウを開く。メッセージスレッドから呼ぶ
void showPluginScanner();

// ---------------------------------------------------------------------------
// チェーン(フィルタ1個につき1つ)
// ---------------------------------------------------------------------------

std::shared_ptr<ChainHost> createChain(double sampleRate, int numChannels);

// 任意のスレッドから呼べる。実際の破棄はメッセージスレッドで行う
void releaseChain(std::shared_ptr<ChainHost> chain);

// 音声スレッドから呼ぶ。planes はプラナー float、その場で書き換える
// side / numSideChannels: サイドチェーンの音(なければ nullptr / 0。読むだけ)
void processChain(ChainHost& chain, float* const* planes, int numChannels, int numFrames,
                  const float* const* side = nullptr, int numSideChannels = 0);

// サイドチェーンを使うかどうか(フィルタでサイドチェーンのソースを選んだら true)。
// true のとき、サイドチェーン入力を持つプラグインはその入力を有効にする。メッセージスレッドから呼ぶ
void setChainSidechain(ChainHost& chain, bool enabled);

// チェーン全体のオン / オフ。オフの間は、元の音をチェーンのレイテンシ分だけ遅らせて出す
// (プラグインは動き続ける)。切り替えは 20ms でつなぐ。任意スレッド
void setChainEnabled(ChainHost& chain, bool enabled);
bool isChainEnabled(ChainHost& chain);
// チェーンの画面でオン / オフが切り替えられたときに、メッセージスレッドで呼ばれるコールバック
void setChainEnabledCallback(ChainHost& chain, std::function<void(bool)> cb);

// チェーンの合計レイテンシ(サンプル数。バイパス中のプラグインは除く)。任意スレッド
int chainLatencySamples(ChainHost& chain);

// 状態の保存/復元(文字列は UTF-8 の XML)
std::string saveChain(ChainHost& chain);                          // メッセージスレッド
std::string cachedChainState(ChainHost& chain);                   // 任意スレッド(最後に保存した内容)
// 状態の文字列から、プラグインの絶対パスを消す(ファイル名だけ残す)。任意スレッド
std::string chainStateWithoutPaths(const std::string& stateUtf8);
// 状態の文字列として読めるか。任意スレッド
bool isChainState(const std::string& stateUtf8);

// 状態の中の、この PC に見つからないプラグイン 1 つ(スキャン済みの一覧で探す)
struct MissingPlugin
{
    struct Alternative
    {
        std::string id;
        std::string label;
    };
    std::string key;   // PluginReplacement に渡す目印
    std::string label; // 画面に出す名前
    std::vector<Alternative> alternatives; // 代わりになりそうな順。無ければ空
};
struct PluginReplacement
{
    std::string key;           // MissingPlugin::key
    std::string alternativeId; // Alternative::id
};
// どちらもメッセージスレッド。差し替えたプラグインのつまみは初期値になる
std::vector<MissingPlugin> findMissingPlugins(const std::vector<std::string>& statesUtf8);
std::string replaceMissingPlugins(const std::string& stateUtf8, const std::vector<PluginReplacement>& replacements);
// メッセージスレッド。新しいプラグインを読み込み終えるまで、音は今のチェーンのまま流れる。
// sidechain は、復元後のチェーンでサイドチェーンを使うかどうか(setChainSidechain と同じ)
void restoreChain(ChainHost& chain, const std::string& stateUtf8, bool sidechain);

// チェーン編集ウィンドウを開く。メッセージスレッドから呼ぶ
void showChainWindow(ChainHost& chain, const std::string& titleUtf8);

// ---------------------------------------------------------------------------
// 調整ウィンドウ(メーター、音量をそろえた比較、出力タイミング)
// ---------------------------------------------------------------------------

// 出力タイミングの設定と状態。値は OBS の設定だけに置き、ウィンドウは表示のたびに読む
struct TuneState
{
    double delayMs = 0.0, maxDelayMs = 0.0;
    std::string group;      // 同期グループ名
    std::string measureRef; // ズレを測る相手のソース(空ならなし)
    bool measureAuto = false;
    bool measuring = false; // 測定中か解析中
    bool canApply = false;  // 適用できる測定結果がある
    std::string status;     // 状態と測定結果の説明文
};

// ウィンドウからの操作。すべてメッセージスレッドで呼ばれる
struct TuneControls
{
    std::function<bool(TuneState&)> read; // フィルタがもう無ければ false
    std::function<std::vector<std::string>()> listSources;
    std::function<void(double ms, bool finished)> setDelay; // finished: ドラッグの途中なら false
    std::function<void(const std::string&)> setGroup;
    std::function<void(const std::string&)> setMeasureRef;
    std::function<void(bool)> setMeasureAuto;
    std::function<void()> startMeasure;
    std::function<void()> applyMeasure;
};

// createChain の直後(ほかのスレッドに渡す前)に呼ぶ
void setChainTuneControls(ChainHost& chain, TuneControls controls);

// 調整ウィンドウを開く。メッセージスレッドから呼ぶ
void showTuneWindow(ChainHost& chain, const std::string& titleUtf8);

// プロパティ画面に出す説明文(UTF-8)。メッセージスレッドから呼ぶ
std::string describeChain(ChainHost& chain);

// チェーン構成が変わったとき(追加/削除/並べ替え/バイパス/エディタを閉じた)に
// メッセージスレッドで呼ばれるコールバック
void setChainChangedCallback(ChainHost& chain, std::function<void()> cb);

// ---------------------------------------------------------------------------
// 診断情報(AI などに渡す文章)。個人情報と絶対パスは入らない。メッセージスレッドから呼ぶ
// ---------------------------------------------------------------------------

std::string diagnosticsEnvironment();              // 版と PC
std::string diagnosticsScan();                     // プラグイン一覧・無視リスト・スキャンのログ
std::string diagnosticsChain(ChainHost& chain);    // チェーンの構成(つまみの値は入らない)

} // namespace vst3host
