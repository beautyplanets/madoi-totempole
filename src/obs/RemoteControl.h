// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// RemoteControl.h
// obs-websocket(OBS に付属)のベンダー要求とイベントの窓口。obs-websocket が無ければ何もしない。
#pragma once

#include <obs-module.h>

namespace remote {

// 要求の処理。request を読み、response に書く。obs-websocket のスレッドから呼ばれる
using Handler = void (*)(obs_data_t* request, obs_data_t* response, void*);

// obs_module_post_load から呼ぶ。obs-websocket が無ければ false
bool connect(const char* vendorName);

void addRequest(const char* type, Handler handler);

// 接続中の相手にイベントを送る。任意スレッド
void emitEvent(const char* type, obs_data_t* data);

} // namespace remote
