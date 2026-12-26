// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// ChainSwitch.h
// チェーン全体のオン / オフ。libobs にも JUCE にも依存しない(単体でテストできるように)。
//
// オフの間もプラグインは動かし続け、元の音をチェーンのレイテンシ分だけ遅らせて出す。
// 切り替えてもタイミングがずれず、オンに戻したときも、すぐ続きの音になる。
#pragma once

#include "../obs/OutputSync.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <vector>

namespace vst3host {

class ChainSwitch
{
public:
    void prepare(double sampleRate, int numChannels, int maxFrames)
    {
        const int fade = std::max(1, (int)(0.02 * sampleRate)); // 20ms でつなぐ
        step = 1.0f / (float)fade;
        delay.prepare(numChannels, (int)sampleRate, fade); // レイテンシは 1 秒まで
        dry.assign((size_t)numChannels, std::vector<float>((size_t)maxFrames, 0.0f));
        ptrs.resize((size_t)numChannels);
        for (size_t c = 0; c < dry.size(); ++c)
            ptrs[c] = dry[c].data();
    }

    // 任意スレッド
    void setOn(bool shouldBeOn) noexcept { on = shouldBeOn; }
    bool isOn() const noexcept { return on; }

    // ---- 音声スレッド。numFrames は prepare の maxFrames 以下 ----
    // チェーンに入る前の音を覚える
    void capture(const float* const* in, int numChannels, int numFrames) noexcept
    {
        channels = std::min(numChannels, (int)dry.size());
        for (int c = 0; c < channels; ++c)
            std::copy(in[c], in[c] + numFrames, ptrs[(size_t)c]);
    }

    // 覚えた音を、チェーンを通った音とタイミングがそろうように遅らせて返す(書き換えてよい。mix がそのまま使う)。
    // オンの間も毎回呼ぶ(オフにした瞬間から、続きの音を出せるように)。latency はチェーンのレイテンシ
    float* const* align(int numFrames, int latency) noexcept
    {
        delay.process(ptrs.data(), channels, numFrames, latency);
        return ptrs.data();
    }
    int getNumChannels() const noexcept { return channels; }

    // out(チェーンを通った音)を、オン / オフに合わせて元の音と混ぜる。align の後に呼ぶ
    void mix(float* const* out, int numFrames) noexcept
    {
        const float target = isOn() ? 1.0f : 0.0f;
        if (!started) // 最初のブロックは、つながずに始める
            wet = target;
        started = true;
        if (wet == 1.0f && target == 1.0f)
            return;
        for (int i = 0; i < numFrames; ++i)
        {
            wet = target > wet ? std::min(target, wet + step) : std::max(target, wet - step);
            for (int c = 0; c < channels; ++c)
            {
                const float d = ptrs[(size_t)c][i];
                out[c][i] = wet > 0.0f ? d + (out[c][i] - d) * wet : d;
            }
        }
    }

private:
    std::atomic<bool> on { true };
    outsync::DelayLine delay;
    std::vector<std::vector<float>> dry;
    std::vector<float*> ptrs;
    int channels = 0;
    float wet = 1.0f, step = 1.0f; // wet: 1 = チェーンの音、0 = 元の音
    bool started = false;
};

} // namespace vst3host
