// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// UpdateCheck.h
// 新しい版が GitHub のリリースに出ていないかを調べる。知らせるだけで、ダウンロードや更新はしない。
// 通信は専用のスレッドで行うので、OBS の起動・終了・音声を待たせない。
#pragma once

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

} // namespace updatecheck
