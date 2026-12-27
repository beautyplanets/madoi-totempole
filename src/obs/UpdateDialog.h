// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// UpdateDialog.h
// 更新のときに出す画面(Qt)。UI スレッドで呼ぶ。文字列はすべて UTF-8。このヘッダは Qt にも libobs にも依存しない。
#pragma once

#include <functional>
#include <string>

namespace updatedlg {

enum class Answer
{
    install,
    openPage,
    cancel
};
Answer ask(const std::string& title, const std::string& text, const std::string& install, const std::string& openPage,
           const std::string& cancel);

// 進み具合を出して待つ。percent が負の値を返したら閉じる。やめるを押したら false
bool showProgress(const std::string& title, const std::string& text, const std::string& cancel,
                  const std::function<int()>& percent);

// 今の処理から抜けた後に、画面(QWidget)を閉じる。OBS の本体の画面なら、普通に終了する
void closeLater(void* window);

} // namespace updatedlg
