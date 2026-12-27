// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// UpdateCheck.h
// 新しい版が GitHub のリリースに出ていないかを調べる。頼まれたときだけ、インストーラーをダウンロードして起動する。
// 通信は専用のスレッドで行うので、OBS の起動・終了・音声を待たせない。画面は UpdateFlow.cpp と UpdateDialog.cpp
#pragma once

#include <atomic>
#include <memory>
#include <string>

namespace updatecheck {

// 設定と前回の結果を configDir(UTF-8)の update-check.json から読み、前回から 1 日以上たっていれば調べ始める
void start(const std::string& configDir);

// 通信の途中でも待たずに戻る。結果は捨てる
void stop();

// 知らせるかどうか(全部のフィルタで共通。最初はオン)。オフの間は通信しない
bool enabled();
void setEnabled(bool on);

// 今より新しい版があれば、その番号("0.2.0" の形)。無い・まだ分からない・オフのときは空
std::string newerVersion();

// 最新のリリースのページをブラウザで開く
void openDownloadPage();

// ---- 更新(ボタンを押したときだけ)。UI スレッドで呼ぶ ----

// OBS の中から更新できる状態か。できないときは openDownloadPage を使う
bool canInstall();

// 配信・録画・リプレイバッファ・仮想カメラのどれかが動いているか
bool outputsActive();

// インストーラーが終わった後に OBS を開き直せるか。OBS に起動オプションが付いていると、同じ形では開き直せない
bool canRestartObs();

struct Download
{
    std::atomic<int> percent { 0 };
    std::atomic<bool> cancelled { false }; // true にすると、ダウンロードをやめる
    std::atomic<bool> finished { false };  // true になったら ok を見る
    std::atomic<bool> ok { false };
    std::wstring file;  // ok のとき、インストーラーの場所
    std::string sha256; // GitHub のリリースに載っている値(小文字の 16 進)
};
// 最新の版のインストーラーを一時フォルダへダウンロードし始める
std::shared_ptr<Download> startDownload();

enum class Launch
{
    started,
    declined, // Windows の確認で「いいえ」
    failed    // SHA-256 が合わない場合も含む
};
// 中身が SHA-256 と合うことを確かめてから、インストーラーを起動する。インストーラーは OBS が終わるのを待ってから入れ替える
Launch launchInstaller(const Download& download);

// OBS の本体の画面(QMainWindow)。無ければ nullptr
void* obsMainWindow();

} // namespace updatecheck
