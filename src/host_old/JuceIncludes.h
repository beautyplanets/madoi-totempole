// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// JuceIncludes.h
// JUCE側の翻訳単位で使う JUCE ヘッダをまとめたもの。
// モジュール設定(JUCE_PLUGINHOST_VST3 など)はプロジェクトのプリプロセッサ定義(Common.props)で与えている。
#pragma once

#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>
#include <juce_data_structures/juce_data_structures.h>
#include <juce_graphics/juce_graphics.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_gui_extra/juce_gui_extra.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_processors_headless/juce_audio_processors_headless.h>
#include <juce_audio_processors/juce_audio_processors.h>

// UI に日本語を出すためのヘルパー。
// ソースは BOM 付き UTF-8 で保存してあり、u8 リテラルは実行文字セット(CP932)に変換されず
// UTF-8 のまま埋め込まれる。/utf-8 オプションなしでも安全に日本語を扱える。
// (C++20 では u8 リテラルの型が char8_t になるため reinterpret_cast している)
#define U8S(s) ::juce::String::fromUTF8(reinterpret_cast<const char*>(u8##s))
