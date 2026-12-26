// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// HostLog.h
// JUCE側から OBS のログ(blog)へ書くための口。実体は HostCore.cpp。
#pragma once

#include "JuceIncludes.h"

namespace vst3host {

// OBS のログに "[MadoiTotemPole] ..." として書く(任意スレッド可)
void hostLog(const juce::String& message);

} // namespace vst3host
