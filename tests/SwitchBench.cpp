// 一時的な測定: 本物の MadoiVoice で、プリセットの切り替えの途切れ・速さ・メモリを測る
#include "ChainHost.h"
#include "HostApi.h"
#include "PluginCatalog.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "winmm.lib")
#include <mmsystem.h>
#include <thread>
#include <chrono>
#include <atomic>
#include <cstdio>
#include <algorithm>
using namespace juce;
static void pump(int ms) { const auto e = GetTickCount64() + ms; MSG m; while (GetTickCount64() < e) { while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); } Sleep(1); } }
static double mem() { PROCESS_MEMORY_COUNTERS_EX c {}; GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&c, sizeof c); return c.PrivateUsage / 1048576.0; }
static std::vector<float> out; static std::atomic<int64> pos { 0 }; static std::atomic<bool> quit { false }; static std::atomic<int> maxUs { 0 };
int main()
{
    timeBeginPeriod(1);
    vst3host::initialise(File::getSpecialLocation(File::tempDirectory).getChildFile("bench-cfg").getFullPathName().toStdString());
    auto chain = std::make_unique<vst3host::ChainHost>(48000.0, 2);
    out.resize(48000 * 100);
    std::thread t([&] {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
        double ph = 0, lp = 0, lp2 = 0; unsigned s = 1; auto next = std::chrono::steady_clock::now();
        while (!quit) {
            float a[1024], b[1024]; float* pl[2] = { a, b }; const int64 p = pos;
            if (p + 1024 > (int64)out.size()) break;
            for (int i = 0; i < 1024; ++i) { ph += 180 * (1 + 0.02 * std::sin(2 * 3.14159265 * 5 * (p + i) / 48000.0)) / 48000; const double x = 2 * (ph - std::floor(ph)) - 1; lp += 0.25 * (x - lp); lp2 += 0.25 * (lp - lp2); s = s * 1103515245 + 12345; a[i] = b[i] = (float)(0.3 * lp2 + 0.0005 * (((s >> 16) & 1023) / 512.0 - 1)); }
            const auto t0 = Time::getHighResolutionTicks(); chain->process(pl, 2, 1024);
            maxUs = jmax(maxUs.load(), (int)(1e6 * Time::highResolutionTicksToSeconds(Time::getHighResolutionTicks() - t0)));
            std::copy(a, a + 1024, out.begin() + p); pos = p + 1024;
            next += std::chrono::microseconds(21333); std::this_thread::sleep_until(next);
        }
    });
    auto rms = [&](int64 a, int n) { double e = 0; for (int i = 0; i < n; ++i) e += out[(size_t)(a + i)] * out[(size_t)(a + i)]; return 10 * std::log10(e / n + 1e-12); };
    auto build = [&](StringArray names) {
        chain->restoreState({}, false);
        for (auto& n : names) { OwnedArray<PluginDescription> f; VST3PluginFormat fmt; auto file = File("C:\\Program Files\\Common Files\\VST3").findChildFiles(File::findFilesAndDirectories, true, "Madoi" + n + ".vst3"); if (file.isEmpty()) { printf("missing %s\n", n.toRawUTF8()); continue; } fmt.findAllTypesForFile(f, file[0].getFullPathName()); String e; if (f.isEmpty() || !chain->addPlugin(*f[0], e)) printf("cannot load %s %s\n", n.toRawUTF8(), e.toRawUTF8()); }
        pump(300); return chain->saveState(); };
    struct P { const char* n; String s; };
    printf("memory at start %.0f MB\n", mem());
    P ps[4] = { { "user9", build({ "Denoise", "BendEQ", "Breath", "Comp", "DeEsser", "MultiComp", "Reverb", "Maximizer", "Loudness" }) }, { "short5", build({ "Denoise", "Comp", "DeEsser", "Reverb", "Maximizer" }) }, { "user8", build({ "Denoise", "BendEQ", "Breath", "Comp", "MultiComp", "Reverb", "Maximizer", "Loudness" }) }, { "tune", build({ "Denoise", "Breath", "Tune", "Harmony", "Delay", "Reverb" }) } };
    chain = nullptr == chain ? nullptr : std::move(chain);
    int prev = 3; double steady[4] = { 0, 0, 0, 0 };
    for (int k : { 0, 1, 2, 3, 0, 1, 0, 2, 0, 3, 0, 1, 2 }) // 4 つ目までで、落ち着いた音量も測る
    {
        maxUs = 0; const int64 at = pos; const auto t0 = Time::getMillisecondCounterHiRes();
        const auto saved = chain->saveState(); ps[prev].s = saved; const double save = Time::getMillisecondCounterHiRes() - t0;
        chain->restoreState(ps[k].s, false); const double ui = Time::getMillisecondCounterHiRes() - t0;
        const int64 done = pos; pump(1800); const int64 e = pos;
        steady[k] = rms(e - 24000, 24000); const double low = jmin(steady[k], steady[prev] == 0 ? 0.0 : steady[prev]);
        double mn = 99; int quiet = 0; for (int64 a = at; a + 480 <= e; a += 480) { const double r = rms(a, 480); mn = jmin(mn, r); quiet += r < low - 12; }
        float st = 0, st0 = 0; for (int64 a = at + 1; a < e - 24000; ++a) st = jmax(st, std::abs(out[(size_t)a] - out[(size_t)a - 1])); for (int64 a = e - 24000; a < e; ++a) st0 = jmax(st0, std::abs(out[(size_t)a] - out[(size_t)a - 1]));
        String env; for (int64 a = done - 2400; a < done + 24000; a += 1200) env << " " << roundToInt(rms(a, 1200));
        printf("%-6s -> %-6s ui %4.0f ms (save %3.0f)  quiet %4d ms  lowest %6.1f dB  steady %5.1f/%5.1f  step %.3f/%.3f  audio max %.1f ms  mem %.0f MB\n   25ms from -50ms:%s\n", ps[prev].n, ps[k].n, ui, save, quiet * 10, mn, steady[prev], steady[k], st, st0, maxUs / 1000.0, mem(), env.toRawUTF8());
        fflush(stdout); prev = k;
    }
    quit = true; t.join(); chain.reset(); vst3host::shutdown(); fflush(stdout); std::_Exit(0);
}
