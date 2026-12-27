// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// UpdateFlow.h
#pragma once

// 新しい版のお知らせのボタンを押したときの流れ: 確認 → ダウンロード → インストーラーの起動 → OBS の終了。
// うまくいかないときは、ダウンロードのページを開く。UI スレッドで、ボタンの処理から抜けた後に呼ぶ
void run_update_flow();
