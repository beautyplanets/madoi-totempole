// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// PresetDialogs.h
// プリセットを書き出す・読み込むときに、どれをどこへ入れるかを選ぶ画面(Qt)。UI スレッドで呼ぶ。
// 文字列はすべて UTF-8。このヘッダは Qt にも libobs にも依存しない。
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace presetdlg {

// items から 1 つ選ぶ。やめたら -1
int askChoice(const std::string& title, const std::string& label, const std::vector<std::string>& items, int initial,
              const std::string& ok, const std::string& cancel);

// 見つからないプラグイン 1 つ分の行
struct MissingRow
{
    std::string name;
    std::vector<std::string> alternatives;
};
struct SourceInfo // 読み込む元を選んだときに出す内容
{
    std::string note; // 一言。空なら出さない
    std::vector<MissingRow> missing;
};

struct ImportTexts
{
    std::string title, source, target, chooseTarget, missing, keepMissing, noAlternative, ok, cancel;
};
struct ImportRequest
{
    ImportTexts texts;
    std::vector<std::string> sources; // 読み込む元
    bool firstIsAll = false;          // sources の先頭は「全部」。選ぶと、入れる先は選べない
    std::vector<std::string> targets; // 入れる先の番号
    int target = -1;                  // 初めに選んでおく番号。-1 なら、選ぶまで進めない
    std::function<SourceInfo(int source)> describe;
};
struct ImportAnswer
{
    bool ok = false;
    int source = 0;
    int target = -1;
    std::vector<int> alternatives; // missing の行ごとに、選んだ alternatives の番号。-1 ならそのまま残す
};
ImportAnswer askImport(const ImportRequest& request);

} // namespace presetdlg
