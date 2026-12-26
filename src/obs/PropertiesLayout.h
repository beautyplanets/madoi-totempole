// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// PropertiesLayout.h
// OBS のプロパティ画面の並べ直しと、ファイル選択などの画面。libobs の仕組みではボタンが 1 行に 1 つずつ縦に並ぶので、
// できあがった画面(Qt)の中から自分のボタンを探して、横に並べる。
// 見つからないとき(OBS の画面の作りが変わったときなど)は何もしない。縦に並んだまま使える。
// このヘッダは Qt にも libobs にも依存しない。
#pragma once

#include <functional>
#include <string>

namespace proplayout {

// 使っている番号のボタンの説明文の先頭に付ける印。横に並べるときは、印の代わりに押された見た目にする
constexpr const char* kActiveMark = "\xE2\x97\x8F "; // "● "

struct Texts // すべて UTF-8
{
    std::string switchLabel; // 横に並べた行の見出し
    std::string switchTip;   // 切り替えボタンのツールチップの先頭(目印に使う)
    std::string emptyLabel;  // 未使用の番号のボタンに付いている文字
    std::string saveTip;     // 名前を保存するボタンのツールチップ(目印に使う)
    std::string exportTip;   // 書き出し・読み込みのボタンのツールチップ(目印に使う)
    std::string importTip;
};

// プロパティ画面ができた後(今の処理から抜けた後)に並べ直す。任意のスレッドから呼べる
void arrangeLater(Texts texts);

// 今の処理から抜けた後に、UI スレッドで実行する。任意のスレッドから呼べる
void runLater(std::function<void()> fn);

// ---- 画面を出すもの。UI スレッドで呼ぶ。文字列はすべて UTF-8 ----
// Qt の標準のボタンは OBS の中では英語のままなので、ボタンの文字も渡す。
// fileKind は、ファイル選択の「ファイルの種類」に出す名前。pattern は拡張子
std::string askSavePath(const std::string& title, const std::string& fileKind, const std::string& fileName,
                        const std::string& pattern = "*.json");                                              // やめたら空
std::string askOpenPath(const std::string& title, const std::string& fileKind);                              // やめたら空
bool askYesNo(const std::string& title, const std::string& text, const std::string& yes, const std::string& no);
void showWarning(const std::string& title, const std::string& text);
void showInfo(const std::string& title, const std::string& text);

} // namespace proplayout
