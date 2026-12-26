// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// ChainTail.h
// チェーンを切り替えたとき、前のチェーンの余韻(リバーブやディレイの残り)を短く残す。
// libobs にも JUCE にも依存しない(単体でテストできるように)。
//
// 切り替えの瞬間から、入力を 20ms で新しいチェーンへ移す。前のチェーンには、その後は無音を入れて動かし続け、
// 出てくる音(= 余韻)を新しいチェーンの出力に足す。新しいチェーンの音は遅れない。
// その間は前のチェーンの分だけ負荷が増えるので、次のどれかで終える:
//   - 出力が 2.5 秒続けて無音になった(間隔の長いディレイの、繰り返しの間で切らないように待つ)
//   - 6 秒たった(後半の 3 秒で小さくしていく。ノイズを出し続けるプラグインなどのため)
//   - 処理が間に合わなくなりそう(負荷が続けて高い)なので、20ms で止める
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>

namespace vst3host {

class ChainTail
{
public:
    static constexpr double fadeSeconds = 0.02;
    static constexpr double holdSeconds = 3.0;     // ここまではそのまま
    static constexpr double releaseSeconds = 3.0;  // その後、これだけかけて消す
    static constexpr double silenceSeconds = 2.5;
    static constexpr float silenceLevel = 1.0e-4f; // -80dB
    static constexpr double maxLoad = 0.5;         // 1 ブロックの持ち時間に対する処理時間
    static constexpr int maxLoadBlocks = 3;

    void prepare(double sampleRate)
    {
        step = 1.0f / (float)std::max(1, (int)(fadeSeconds * sampleRate));
        releaseStep = 1.0f / (float)std::max(1, (int)(releaseSeconds * sampleRate));
        holdSamples = (int)(holdSeconds * sampleRate);
        silenceSamples = (int)(silenceSeconds * sampleRate);
    }

    // 音声スレッドが使っていない状態(processLock の中)で呼ぶ
    void start() noexcept
    {
        moved = 0.0f;
        level = stopGain = 1.0f;
        elapsed = silent = overloaded = 0;
        stopping = false;
        state = State::active;
    }
    void reset() noexcept { state = State::idle; }

    // 任意スレッド。20ms で消して終える
    void stop() noexcept { stopping = true; }
    bool isActive() const noexcept { return state == State::active; }
    // 終わった(音声スレッドはもう前のチェーンに触らない)
    bool isDone() const noexcept { return state == State::done; }

    // ---- 音声スレッド。isActive のときだけ ----
    // 入力を、新しいチェーンの分(in を書き換える)と前のチェーンの分(old)に分ける
    void splitInput(float* const* in, float* const* old, int numChannels, int numFrames) noexcept
    {
        for (int i = 0; i < numFrames; ++i)
        {
            moved = std::min(1.0f, moved + step);
            for (int c = 0; c < numChannels; ++c)
            {
                const float x = in[c][i];
                in[c][i] = x * moved;
                old[c][i] = x * (1.0f - moved);
            }
        }
    }

    // 前のチェーンの出力を out に足す。load: このブロックの処理時間 / 持ち時間
    void addOutput(float* const* out, const float* const* old, int numChannels, int numFrames, double load) noexcept
    {
        overloaded = load > maxLoad ? overloaded + 1 : 0;
        if (overloaded >= maxLoadBlocks)
            stopping = true;

        const bool stopNow = stopping;
        for (int i = 0; i < numFrames; ++i)
        {
            if (elapsed < holdSamples)
                ++elapsed;
            else
                level = std::max(0.0f, level - releaseStep);
            if (stopNow)
                stopGain = std::max(0.0f, stopGain - step);

            const float g = level * stopGain;
            float peak = 0.0f;
            for (int c = 0; c < numChannels; ++c)
            {
                const float y = old[c][i] * g;
                out[c][i] += y;
                peak = std::max(peak, std::abs(y));
            }
            silent = peak > silenceLevel ? 0 : silent + 1;
        }
        if (level <= 0.0f || stopGain <= 0.0f || silent >= silenceSamples)
            state = State::done;
    }

private:
    enum class State { idle, active, done };

    std::atomic<State> state { State::idle };
    std::atomic<bool> stopping { false };
    float moved = 1.0f;                   // 入力のうち、新しいチェーンへ移した割合
    float level = 1.0f, stopGain = 1.0f;  // 余韻の音量(時間切れ / 途中で止める)
    float step = 1.0f, releaseStep = 1.0f;
    int elapsed = 0, silent = 0, overloaded = 0;
    int holdSamples = 0, silenceSamples = 0;
};

} // namespace vst3host
