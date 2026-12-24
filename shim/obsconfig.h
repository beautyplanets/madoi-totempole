// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// obsconfig.h (shim)
// OBS 本体のビルド時に CMake が生成するヘッダ。プラグインのビルドでは中身は使わないので、
// libobs/obs-config.h が include できるよう最小限の定義だけを置いている。
#pragma once

#ifndef OBS_RELEASE_CANDIDATE
#define OBS_RELEASE_CANDIDATE 0
#endif
#ifndef OBS_BETA
#define OBS_BETA 0
#endif
