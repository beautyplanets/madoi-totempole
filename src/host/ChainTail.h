// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// ChainTail.h
// チェーンの切り替え。音を途切れさせずに新しいチェーンへ渡し、前のチェーンの余韻(リバーブやディレイの残り)を短く残す。
// libobs にも JUCE にも依存しない(単体でテストできるように)。
//
// 新しいチェーンは、先読みするプラグインのレイテンシの分だけ、音が出てくるまで時間がかかる。そのまま替えると、
// その間が無音になる。そこで、少しの間は前のチェーンの音を出しながら、新しいチェーンにも裏で音を通しておく。
//   1. 準備: 新しいチェーンに音を通し始める(まだ聞こえない)。前のチェーンはそのまま
//   2. 交代: 新しいチェーンから音が出て、warmSeconds だけ慣らしたら、20ms でつなぐ。
//      前のチェーンは、出てくる音がちょうどここで終わるように、自分のレイテンシの分だけ先に入力を止める
//   3. 余韻: 前のチェーンに残った音だけを足す
// 1 と 2 は合わせて 0.2 秒前後。3 は次のどれかで終える:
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
    static constexpr double warmSeconds = 0.1;     // 新しいチェーンの慣らし(コンプなどが落ち着くまで)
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
        warmSamples = (int)(warmSeconds * sampleRate);
        holdSamples = (int)(holdSeconds * sampleRate);
        silenceSamples = (int)(silenceSeconds * sampleRate);
    }

    // 音声スレッドが使っていない状態(processLock の中)で呼ぶ。レイテンシはサンプル数
    void start(int oldLatency, int newLatency) noexcept
    {
        oldLatency = std::max(0, oldLatency);
        untilSwitch = std::max(oldLatency, std::max(0, newLatency) + warmSamples);
        untilOldInputStops = untilSwitch - oldLatency;
        newInput = 0.0f;
        oldInput = 1.0f;
        newOutput = 0.0f;
        level = stopGain = 1.0f;
        elapsed = silent = overloaded = 0;
        sumNew = sumOld = sumBoth = 0.0f;
        stopping = false;
        switched = false;
        state = State::active;
    }
    void reset() noexcept { state = State::idle; }

    // 任意スレッド。余韻を 20ms で消して終える(交代の前なら、交代してから)
    void stop() noexcept { stopping = true; }
    bool isActive() const noexcept { return state == State::active; }
    // 終わった(音声スレッドはもう前のチェーンに触らない)
    bool isDone() const noexcept { return state == State::done; }
    // 出ている音は、もう新しいチェーンのものか
    bool hasSwitched() const noexcept { return switched; }

    // ---- 音声スレッド。isActive のときだけ ----
    // 入力を、新しいチェーンの分(in を書き換える)と前のチェーンの分(old)に分ける
    void splitInput(float* const* in, float* const* old, int numChannels, int numFrames) noexcept
    {
        for (int i = 0; i < numFrames; ++i)
        {
            newInput = std::min(1.0f, newInput + step);
            if (untilOldInputStops > 0)
                --untilOldInputStops;
            else
                oldInput = std::max(0.0f, oldInput - step);
            for (int c = 0; c < numChannels; ++c)
            {
                const float x = in[c][i];
                in[c][i] = x * newInput;
                old[c][i] = x * oldInput;
            }
        }
    }

    // out(新しいチェーンの出力)と前のチェーンの出力をつなぐ。load: このブロックの処理時間 / 持ち時間
    void addOutput(float* const* out, const float* const* old, int numChannels, int numFrames, double load) noexcept
    {
        overloaded = load > maxLoad ? overloaded + 1 : 0;
        if (overloaded >= maxLoadBlocks)
        {
            stopping = true;
            untilSwitch = 0; // 途切れても、すぐ交代する
        }

        const bool stopNow = stopping;
        for (int i = 0; i < numFrames; ++i)
        {
            const bool preparing = untilSwitch > 0;
            if (preparing)
            {
                --untilSwitch;
                follow(out[0][i], old[0][i]);
            }
            else
            {
                newOutput = std::min(1.0f, newOutput + step);
                if (elapsed < holdSamples)
                    ++elapsed;
                else
                    level = std::max(0.0f, level - releaseStep);
                if (stopNow)
                    stopGain = std::max(0.0f, stopGain - step);
            }

            const float even = (newOutput > 0.0f && newOutput < 1.0f) ? evenGain() : 1.0f;
            const float g = level * stopGain * even;
            float peak = 0.0f;
            for (int c = 0; c < numChannels; ++c)
            {
                const float y = old[c][i] * g;
                out[c][i] = out[c][i] * newOutput * even + y;
                peak = std::max(peak, std::abs(y));
            }
            silent = (preparing || peak > silenceLevel) ? 0 : silent + 1;
        }
        if (untilSwitch <= 0)
            switched = true;
        if (newOutput >= 1.0f && (level <= 0.0f || stopGain <= 0.0f || silent >= silenceSamples))
            state = State::done;
    }

private:
    // 2 つのチェーンの音の似かた(直前の約 20ms)
    void follow(float newSample, float oldSample) noexcept
    {
        sumNew += step * (newSample * newSample - sumNew);
        sumOld += step * (oldSample * oldSample - sumOld);
        sumBoth += step * (newSample * oldSample - sumBoth);
    }
    // つなぐ間の音量の補正。同じ音ならそのまま足せばよいが、レイテンシが違うと波形がずれていて、つなぎ目で小さくなる
    float evenGain() const noexcept
    {
        const float power = std::sqrt(sumNew * sumOld);
        const float similarity = power > 1.0e-9f ? std::clamp(sumBoth / power, -0.5f, 1.0f) : 1.0f;
        const float a = newOutput, b = 1.0f - newOutput;
        return 1.0f / std::sqrt(a * a + b * b + 2.0f * a * b * similarity);
    }

    enum class State { idle, active, done };

    std::atomic<State> state { State::idle };
    std::atomic<bool> stopping { false }, switched { true };
    int untilSwitch = 0, untilOldInputStops = 0;       // 残りのサンプル数
    float newInput = 1.0f, oldInput = 0.0f, newOutput = 1.0f;
    float level = 1.0f, stopGain = 1.0f;               // 余韻の音量(時間切れ / 途中で止める)
    float sumNew = 0.0f, sumOld = 0.0f, sumBoth = 0.0f;
    float step = 1.0f, releaseStep = 1.0f;
    int elapsed = 0, silent = 0, overloaded = 0;
    int warmSamples = 0, holdSamples = 0, silenceSamples = 0;
};

} // namespace vst3host
