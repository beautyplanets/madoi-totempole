// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// CrashTests.cpp
// プラグインが落ちたときの動きを、OBS なしで確かめる。src/host をそのまま組み込み、
// 「落ちる役」と「次に起動した役」を別々の子プロセスで動かす。
//   使い方: CrashTests <CrashPlugin.vst3 のパス> <作業フォルダ>
#include "../src/host/ChainHost.h"
#include "../src/host/HostApi.h"
#include "../src/host/PluginCatalog.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <thread>
#include <vector>

#if defined(_WIN32)
 #define WIN32_LEAN_AND_MEAN
 #define NOMINMAX
 #include <windows.h>
#endif

using vst3host::ChainHost;

namespace {

std::atomic<int> g_failures { 0 };
// 親は場面ごとのスレッドで並べて動かすので、出力をためて、場面ごとにまとめて出す
thread_local juce::String* g_output = nullptr;

void print(const juce::String& s)
{
    if (g_output != nullptr)
        *g_output << s;
    else
    {
        std::printf("%s", s.toRawUTF8());
        std::fflush(stdout);
    }
}

void check(bool ok, const juce::String& what)
{
    print(juce::String(ok ? "    ok   " : "    FAIL ") + what + "\n");
    if (!ok)
        ++g_failures;
}

void setCrash(const juce::String& how)
{
#if defined(_WIN32)
    SetEnvironmentVariableA("MADOI_TEST_CRASH", how.toRawUTF8());
    _putenv_s("MADOI_TEST_CRASH", how.toRawUTF8());
#else
    setenv("MADOI_TEST_CRASH", how.toRawUTF8(), 1);
#endif
}

juce::File pluginFile(const juce::File& work, const char* name)
{
#if defined(_WIN32)
    return work.getChildFile(juce::String(name) + ".vst3");
#else
    return work.getChildFile(juce::String(name) + ".vst3/Contents/x86_64-linux/" + name + ".so");
#endif
}

juce::File pluginRoot(const juce::File& work, const char* name) { return work.getChildFile(juce::String(name) + ".vst3"); }

//==============================================================================
// 子プロセス。OBS の代わりに、チェーンを作って音を流す
class Child
{
public:
    Child(juce::File w, juce::String m) : work(std::move(w)), mode(std::move(m)) {}

    int run()
    {
        vst3host::setLogFunction([](const std::string& s) { std::printf("    [log] %s\n", s.c_str()); std::fflush(stdout); });
        vst3host::initialise(work.getChildFile("config").getFullPathName().toStdString());
        juce::MessageManager::callAsync([this] { begin(); });
        juce::MessageManager::getInstance()->runDispatchLoop();
        return g_failures == 0 ? 0 : 1;
    }

private:
    juce::File stateFile() const { return work.getChildFile("state.xml"); }

    void begin()
    {
        chain = vst3host::createChain(48000.0, 2);
        if (stateFile().existsAsFile())
            vst3host::restoreChain(*chain, stateFile().loadFileAsString().toStdString(), false);
        else
            for (auto* name : { "Good", "Bad", "Good" })
            {
                juce::OwnedArray<juce::PluginDescription> found;
                juce::VST3PluginFormat format;
                format.findAllTypesForFile(found, pluginRoot(work, name).getFullPathName());
                juce::String err;
                check(found.size() == 1 && chain->addPlugin(*found[0], err), juce::String("add ") + name + " " + err);
            }
        stateFile().replaceWithText(vst3host::saveChain(*chain));

        audio = std::thread([this] {
            std::vector<float> l(1024), r(1024);
            while (!quit)
            {
                std::fill(l.begin(), l.end(), 1.0f);
                std::fill(r.begin(), r.end(), 1.0f);
                float* planes[] = { l.data(), r.data() };
                vst3host::processChain(*chain, planes, 2, 1024);
                level = l[500];
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        });
        juce::Timer::callAfterDelay(1500, [this] { finish(); });
    }

    void finish()
    {
        const auto bad = chain->getSlotInfo(1);
        check(chain->getNumSlots() == 3 && !chain->getSlotInfo(0).missing && !chain->getSlotInfo(2).missing,
              "the other plug-ins are loaded");
        if (mode == "expect-running")
            check(!bad.stopped && !bad.missing && std::abs(level - 0.125f) < 1e-6f, "Bad is running");
        if (mode == "expect-stopped" || mode == "reload")
        {
            check(bad.stopped && std::abs(level - 0.25f) < 1e-6f, "Bad is stopped, the rest is running");
            const auto now = vst3host::saveChain(*chain), before = stateFile().loadFileAsString().toStdString();
            check(now == before, "the settings of Bad are kept");
        }
        if (mode == "reload")
        {
            juce::String err;
            check(chain->reloadStopped(1, err), "load Bad again " + err);
            juce::Timer::callAfterDelay(300, [this] {
                check(std::abs(level - 0.125f) < 1e-6f, "Bad is running again");
                check(vst3host::saveChain(*chain) == stateFile().loadFileAsString().toStdString(), "with its settings");
                end();
            });
            return;
        }
        if (mode.startsWith("switch-"))
        {
            // 空のチェーンへ切り替えて、余韻のために残っている前のチェーンの Bad を落とす
            vst3host::restoreChain(*chain, "", false);
            setCrash(mode.fromFirstOccurrenceOf("-", false, false));
            juce::Timer::callAfterDelay(600, [this] {
                check(chain->getNumSlots() == 0 && std::abs(level - 1.0f) < 1e-6f, "the new chain is running");
                end();
            });
            return;
        }
        if (mode == "crash-host")
        {
            int* volatile p = nullptr;
            *p = 1;
        }
        end();
    }

    void end()
    {
        quit = true;
        audio.join();
        vst3host::releaseChain(std::move(chain));
        vst3host::shutdown();
        print("    finished\n");
        std::_Exit(g_failures == 0 ? 0 : 1);
    }

    juce::File work;
    juce::String mode;
    std::shared_ptr<ChainHost> chain;
    std::thread audio;
    std::atomic<bool> quit { false };
    std::atomic<float> level { 0.0f };
};

//==============================================================================
struct Runner
{
    juce::File self, source, work;

    void prepare() const
    {
        work.createDirectory();
        for (auto* n : { "Good", "Bad" })
        {
            const auto to = pluginFile(work, n);
            to.getParentDirectory().createDirectory();
            source.copyFileTo(to);
        }
    }
    // 子プロセスを動かして、終了コードを返す
    int run(const juce::String& mode, const char* crash = "none") const
    {
        print("  " + mode + " (crash: " + crash + ")\n");
        juce::ChildProcess p;
        if (!p.start(juce::StringArray { self.getFullPathName(), "--child", work.getFullPathName(), mode, crash }))
            return -1;
        const auto out = p.readAllProcessOutput();
        print(out);
        p.waitForProcessToFinish(30000);
        return out.contains("    finished") ? (int)p.getExitCode() : -1; // 途中で落ちた
    }
    juce::String log() const { return work.getChildFile("config/scan.log").loadFileAsString(); }
    void crashes(const char* how, const char* mode = "run") const { check(run(mode, how) != 0, "the process went down"); }
};

void cleanExit(const Runner& r)
{
    check(r.run("expect-running") == 0, "first run");
    check(r.run("expect-running") == 0, "second run");
    check(!r.log().contains("CRASH"), "nothing is logged");
}

void caught(const Runner& r, const char* how)
{
    check(r.run("expect-stopped", how) == 0, "the process survived");
    check(r.log().contains("PLUGIN CRASH  ") && r.log().contains("Bad crashed while processing audio"), "logged");
    check(r.run("expect-stopped") == 0, "still stopped at the next start");
    check(r.run("reload") == 0, "can be loaded again");
    check(r.run("expect-running") == 0, "and stays loaded");
}

void caughtInTail(const Runner& r, const char* how)
{
    check(r.run(juce::String("switch-") + how) == 0, "the process survived");
    check(r.log().contains("PLUGIN CRASH  ") && r.log().contains("Bad crashed while processing audio"), "logged");
    check(r.run("expect-stopped") == 0, "stopped at the next start");
}

void recovered(const Runner& r, const char* how)
{
    check(r.run("expect-running") == 0, "make the chain");
    r.crashes(how);
    check(r.run("expect-stopped", how) == 0, "recovered");
    check(r.log().contains("RECOVER  ") && r.log().contains("because of Bad"), "logged");
    check(r.run("expect-stopped", how) == 0, "stays stopped");
    check(r.log().contains("chain: Good > Bad > Good") || !r.log().contains("while it was"), "with the chain");
#if defined(_WIN32) // 更新の見分けは、Windows のファイルの形だけに対応している
    pluginFile(r.work, "Bad").appendText(" ");
    check(r.run("expect-running") == 0, "comes back when the plug-in is updated");
#endif
}

void untraced(const Runner& r)
{
    check(r.run("expect-running") == 0, "make the chain");
    r.crashes("end");
    check(r.run("expect-running") == 0 && r.log().contains("not certain"), "first time: still loaded");
    r.crashes("end");
    r.crashes("end");
    check(r.run("expect-stopped") == 0, "twice in a row: stopped");
}

void notThePlugin(const Runner& r)
{
    r.crashes("none", "crash-host");
    check(r.run("expect-running") == 0 && r.log().contains("not in a plug-in"), "nothing changed");
}

void whileReleased(const Runner& r)
{
    check(r.run("expect-running") == 0, "make the chain");
    r.crashes("release");
    check(r.run("expect-running") == 0 && r.log().contains("being released"), "nothing changed");
}

int runAll(const juce::String& plugin, const juce::File& workDir)
{
    struct Scene
    {
        juce::String title;
        std::function<void(const Runner&)> run;
        juce::String output;
    };
    std::vector<Scene> scenes;
    scenes.push_back({ "clean exit", cleanExit, {} });
    // Windows 以外では、C++ の例外しか受け止められない
    for (auto* how : {
#if defined(_WIN32)
             "process",
#endif
             "throw" })
    {
        scenes.push_back({ juce::String("crash while processing audio, the host keeps running: ") + how,
                           [how](const Runner& r) { caught(r, how); }, {} });
        scenes.push_back({ juce::String("crash in the previous chain after switching: ") + how,
                           [how](const Runner& r) { caughtInTail(r, how); }, {} });
    }
    for (auto* how : { "load",
#if defined(_WIN32)
                       "thread", "system",
#endif
                       "hang" })
        scenes.push_back({ juce::String("the host goes down, recover at the next start: ") + how,
                           [how](const Runner& r) { recovered(r, how); }, {} });
    scenes.push_back({ "ended without a trace while processing audio", untraced, {} });
#if defined(_WIN32)
    scenes.push_back({ "crash outside of plug-ins", notThePlugin, {} });
    scenes.push_back({ "crash while being released", whileReleased, {} });
#endif

    workDir.deleteRecursively();
    const auto self = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
    std::vector<std::thread> threads;
    for (size_t i = 0; i < scenes.size(); ++i)
        threads.emplace_back([&, i] {
            g_output = &scenes[i].output;
            const Runner r { self, juce::File(plugin), workDir.getChildFile(juce::String((int)i)) };
            r.prepare();
            scenes[i].run(r);
        });
    for (auto& t : threads)
        t.join();
    for (auto& s : scenes)
        print("\n" + s.title + "\n" + s.output);

    workDir.deleteRecursively();
    print(g_failures == 0 ? "\nALL PASSED\n" : "\nFAILED\n");
    return g_failures == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char** argv)
{
#if defined(_WIN32)
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
#endif
    if (argc == 5 && juce::String(argv[1]) == "--child")
    {
        setCrash(argv[4]);
        return Child(juce::File(juce::String::fromUTF8(argv[2])), argv[3]).run();
    }
    if (argc != 3)
        return 2;
    return runAll(juce::String::fromUTF8(argv[1]), juce::File(juce::String::fromUTF8(argv[2])));
}
