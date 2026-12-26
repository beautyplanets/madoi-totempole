// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// CrashGuard.cpp
#include "CrashGuard.h"
#include "HostLog.h"
#include "PluginCatalog.h"
#include "ScanCache.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>
#include <type_traits>
#include <vector>

namespace vst3host::crashguard {

namespace {

constexpr std::uint32_t kMagic = 0x4754504d; // "MPTG"
constexpr std::uint32_t kVersion = 1;
constexpr int kMaxCalls = 64, kMaxPlugins = 256, kMaxChains = 64;
constexpr std::int32_t kNone = -1;
constexpr std::uint64_t kHangMs = 3000;      // 音の処理がこれより長く戻っていなければ、固まっていたとみなす
constexpr int kStrikes = 2;                  // 例外の記録が無いまま、続けて何回疑わしければ止めるか

//==============================================================================
// ファイルに割り当てるメモリの形。変えたら kVersion を上げる
struct Call
{
    std::atomic<std::uint32_t> state;  // 0 = 空き, 1 = 書き込み中, 2 = 呼び出し中
    std::uint32_t op;
    std::int32_t plugin, chain;
    std::uint32_t thread, reserved;
    std::uint64_t startMs, order;      // order: 呼び出しの順番(大きいほど後)
};

struct PluginEntry
{
    std::int32_t uniqueId;
    char name[124];
    char path[1024];
};

struct FaultEntry
{
    std::atomic<std::uint32_t> state;  // 0 = なし, 1 = 書き込み中, 2 = あり
    std::uint32_t code, op;
    std::int32_t plugin, chain;        // plugin が -1 なら、プラグインとは関係ない所で落ちた
    std::uint32_t inModule;            // offset はプラグインの DLL の先頭からの位置か
    std::uint64_t offset;
};

struct Box
{
    std::uint32_t magic, version;
    std::atomic<std::uint32_t> running, systemShutdown;
    std::atomic<std::uint64_t> heartbeatMs, nextOrder;
    std::atomic<std::uint32_t> numPlugins, reserved;
    FaultEntry fault;
    Call calls[kMaxCalls];
    PluginEntry plugins[kMaxPlugins];
    std::atomic<std::uint32_t> chainUsed[kMaxChains];
    char chains[kMaxChains][512];
};
static_assert(std::is_standard_layout_v<Box>);
static_assert(std::atomic<std::uint32_t>::is_always_lock_free && std::atomic<std::uint64_t>::is_always_lock_free);

// ファイルが使えないとき(OBS を 2 つ起動したときなど)は、ただのメモリに書く
Box g_memoryBox;
std::atomic<Box*> g_box { &g_memoryBox };
// 落ちて終わるときに片付けが走らないよう、わざとポインターで持つ
juce::MemoryMappedFile* g_file = nullptr;
std::atomic<const void*> g_modules[kMaxPlugins];

juce::File g_listFile;

struct Stopped
{
    juce::String path, name, signature;
    int uniqueId = 0;
    int strikes = 0;        // 0 なら止めてある。1 以上は、疑わしいがまだ止めていない
    bool announced = false;
};
std::vector<Stopped> g_stopped;

//==============================================================================
std::uint64_t nowMs()
{
    using namespace std::chrono;
    return (std::uint64_t)duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

template <size_t N>
void copyText(char (&dest)[N], const juce::String& s)
{
    s.copyToUTF8(dest, N); // 入りきらなければ途中で切れる(必ず終端される)
}

template <size_t N>
juce::String readText(const char (&src)[N])
{
    size_t n = 0;
    while (n < N && src[n] != 0)
        ++n;
    return juce::String::fromUTF8(src, (int)n);
}

// scan.log と OBS のログに書く。行の頭のキーワードで、診断情報の書き出しなどから見分けられる
//   PLUGIN CRASH = 動かしたまま止めた, RECOVER = OBS ごと落ちたので次の起動で外した, CRASH NOTE = そのほか
void log(const char* keyword, const juce::String& path, const juce::String& reason)
{
    const auto line = juce::String(keyword) + "  " + (path.isNotEmpty() ? path : juce::String("-")) + "  (" + reason + ")";
    if (PluginCatalog::exists())
        PluginCatalog::get().getScanGuard().log(line);
    else
        hostLog(line);
}

const char* opName(std::uint32_t op)
{
    switch ((Op)op)
    {
    case Op::process: return "processing audio";
    case Op::load: return "loading";
    case Op::state: return "reading its state";
    case Op::editor: return "opening or closing its editor";
    case Op::release: return "being released";
    case Op::background: return "running its own code (window, timer or thread)";
    }
    return "unknown";
}

juce::String faultText(std::uint32_t code, std::uint64_t offset, bool inModule)
{
    juce::String s = "exception 0x" + juce::String::toHexString((juce::int64)code).paddedLeft('0', 8);
    if (code == 0xC0000005)
        s << " (access violation)";
    else if (code == 0xE06D7363)
        s << " (C++ exception)";
    else if (code == 0xC00000FD)
        s << " (stack overflow)";
    if (inModule)
        s << " at plug-in + 0x" << juce::String::toHexString((juce::int64)offset);
    return s;
}

//==============================================================================
bool samePlugin(const Stopped& s, const juce::String& path, int uniqueId)
{
    return s.uniqueId == uniqueId && s.path.equalsIgnoreCase(path);
}

Stopped* find(const juce::String& path, int uniqueId)
{
    for (auto& s : g_stopped)
        if (samePlugin(s, path, uniqueId))
            return &s;
    return nullptr;
}

void loadList()
{
    g_stopped.clear();
    auto root = juce::parseXML(g_listFile);
    if (root == nullptr)
        return;
    for (auto* e : root->getChildWithTagNameIterator("PLUGIN"))
    {
        Stopped s;
        s.path = e->getStringAttribute("file");
        s.name = e->getStringAttribute("name");
        s.signature = e->getStringAttribute("signature");
        s.uniqueId = e->getIntAttribute("uniqueId");
        s.strikes = e->getIntAttribute("strikes");
        s.announced = e->getBoolAttribute("announced");
        g_stopped.push_back(s);
    }
}

void saveList()
{
    if (g_listFile == juce::File())
        return;
    if (g_stopped.empty())
    {
        g_listFile.deleteFile();
        return;
    }
    juce::XmlElement root("STOPPED_PLUGINS");
    for (auto& s : g_stopped)
    {
        auto* e = root.createNewChildElement("PLUGIN");
        e->setAttribute("name", s.name);
        e->setAttribute("file", s.path);
        e->setAttribute("uniqueId", s.uniqueId);
        e->setAttribute("signature", s.signature);
        e->setAttribute("strikes", s.strikes);
        e->setAttribute("announced", s.announced);
    }
    root.writeTo(g_listFile);
}

void addStopped(const juce::String& path, const juce::String& name, int uniqueId, int strikes)
{
    auto* s = find(path, uniqueId);
    if (s == nullptr)
    {
        g_stopped.emplace_back();
        s = &g_stopped.back();
    }
    s->path = path;
    s->name = name;
    s->uniqueId = uniqueId;
    s->signature = ScanCache::signatureOf(path);
    s->strikes = strikes;
    s->announced = false;
}

bool isActive(const Call& c)
{
    return c.state.load(std::memory_order_acquire) == 2 && c.plugin >= 0 && c.plugin < kMaxPlugins;
}

// 前回の記録を調べて、止めるプラグインを決める
void examine(const Box& box)
{
    std::vector<Stopped> suspects; // 前回までに疑わしかったもの
    for (size_t i = 0; i < g_stopped.size();)
    {
        if (g_stopped[i].strikes > 0)
        {
            suspects.push_back(g_stopped[i]);
            g_stopped.erase(g_stopped.begin() + (std::ptrdiff_t)i);
        }
        else
            ++i;
    }

    auto stopIt = [&](int plugin, int chain, const juce::String& what) {
        const auto& p = box.plugins[plugin];
        const auto name = readText(p.name), path = readText(p.path);
        addStopped(path, name, p.uniqueId, 0);
        log("RECOVER", path, "OBS went down last time because of " + name + ": " + what + ". It will not be loaded"
            + (chain >= 0 && chain < kMaxChains ? ". chain: " + readText(box.chains[chain]) : juce::String()));
    };

    if (box.fault.state.load(std::memory_order_acquire) != 0) // どこで落ちたかの記録がある
    {
        const auto& f = box.fault;
        const auto what = juce::String("crashed while ") + opName(f.op) + ", " + faultText(f.code, f.offset, f.inModule != 0);
        if (f.plugin < 0 || f.plugin >= kMaxPlugins)
            log("CRASH NOTE", {}, "OBS crashed last time, but not in a plug-in of a chain: "
                + faultText(f.code, 0, false) + ". Nothing was changed");
        else if (f.op == (std::uint32_t)Op::release) // 片付けの途中なら、使っている間は動いていた。止めない
            log("CRASH NOTE", readText(box.plugins[f.plugin].path), "OBS crashed last time: "
                + readText(box.plugins[f.plugin].name) + " " + what + ". It worked until then, so it is still loaded");
        else
            stopIt(f.plugin, f.chain, what);
        return;
    }

    if (box.systemShutdown.load() != 0)
    {
        hostLog("OBS was closed by Windows shutting down last time");
        return;
    }

    // 例外の記録が無い(強制終了、停電、プラグインが自分でプロセスを終わらせた、など)。
    // そのとき呼んでいたプラグインを見る。音の処理以外は、ふだんごく短いので、それだけで原因とみなす
    const Call* other = nullptr;
    for (auto& c : box.calls)
        if (isActive(c) && c.op != (std::uint32_t)Op::process && (other == nullptr || c.order > other->order))
            other = &c;
    if (other != nullptr && other->op != (std::uint32_t)Op::release)
    {
        stopIt(other->plugin, other->chain, juce::String("OBS ended while it was ") + opName(other->op));
        return;
    }

    const auto last = box.heartbeatMs.load();
    bool any = false;
    for (auto& c : box.calls)
    {
        if (!isActive(c) || c.op != (std::uint32_t)Op::process)
            continue;
        any = true;
        const auto& p = box.plugins[c.plugin];
        const auto path = readText(p.path), name = readText(p.name);
        if (last > c.startMs + kHangMs)
        {
            stopIt(c.plugin, c.chain, "it did not return from processing audio (hang)");
            continue;
        }
        // 音の処理はいつも動いているので、たまたま途中だっただけかもしれない。続けて起きたら止める
        int strikes = 1;
        for (auto& s : suspects)
            if (samePlugin(s, path, p.uniqueId))
                strikes = s.strikes + 1;
        if (strikes >= kStrikes)
            stopIt(c.plugin, c.chain, "OBS ended while it was processing audio, " + juce::String(strikes) + " times in a row");
        else if (find(path, p.uniqueId) == nullptr)
        {
            addStopped(path, name, p.uniqueId, strikes);
            log("CRASH NOTE", path, "OBS ended unexpectedly last time while " + name
                + " was processing audio. The cause is not certain, so it is still loaded. It will be stopped if this happens again");
        }
    }
    if (!any)
        log("CRASH NOTE", {}, "OBS ended unexpectedly last time. No plug-in of a chain was running at that moment");
}

// 落ちる直前に、落ちたスレッドの上で呼ばれる。メモリ確保もロックもしない
void onUnhandled(const TrappedFault& fault)
{
    Box& box = *g_box.load();
    std::uint32_t expected = 0;
    if (!box.fault.state.compare_exchange_strong(expected, 1)) // 最初の 1 回だけ
        return;

    int plugin = kNone;
    const void* base = nullptr;
    auto match = [&](const void* address) {
        const void* m = moduleBaseOf(address);
        for (int i = 0; m != nullptr && plugin == kNone && i < kMaxPlugins; ++i)
            if (g_modules[i].load() == m)
            {
                plugin = i;
                base = m;
            }
    };
    match(fault.address);
    const bool inModule = plugin != kNone;

    // このスレッドが今呼んでいるプラグイン(入れ子なら一番内側)
    const Call* call = nullptr;
    const auto thread = currentThreadId();
    for (auto& c : box.calls)
        if (isActive(c) && c.thread == thread && (call == nullptr || c.order > call->order))
            call = &c;
    if (plugin == kNone && call != nullptr)
        plugin = call->plugin;
    // プラグインが動かしているスレッドなどで、Windows の部品の中で落ちた場合。呼び出し元をたどる
    for (int i = 0; i < fault.numFrames && plugin == kNone; ++i)
        match(fault.frames[i]);

    const bool inCall = call != nullptr && call->plugin == plugin;
    box.fault.code = fault.code;
    box.fault.plugin = plugin;
    box.fault.op = inCall ? call->op : (std::uint32_t)Op::background;
    box.fault.chain = inCall ? call->chain : kNone;
    box.fault.inModule = inModule ? 1u : 0u;
    box.fault.offset = inModule ? (std::uint64_t)((const char*)fault.address - (const char*)base) : 0;
    box.fault.state.store(2, std::memory_order_release);
}

//==============================================================================
// 0.5 秒ごとに「まだ動いている」時刻を書く。UI も音声も固まったときに、固まっていた長さが分かるように、専用のスレッドで行う
class Heartbeat
{
public:
    explicit Heartbeat(Box& b) : box(b), thread([this] { run(); }) {}
    ~Heartbeat()
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            quit = true;
        }
        wake.notify_one();
        thread.join();
    }

private:
    void run()
    {
        std::unique_lock<std::mutex> lock(mutex);
        while (!quit)
        {
            box.heartbeatMs = nowMs();
            if (isSystemShuttingDown())
                box.systemShutdown = 1;
            wake.wait_for(lock, std::chrono::milliseconds(500));
        }
    }

    Box& box;
    std::mutex mutex;
    std::condition_variable wake;
    bool quit = false;
    std::thread thread; // 最後に作る
};
Heartbeat* g_heartbeat = nullptr; // g_file と同じ理由でポインター

} // namespace

//==============================================================================
void start(const juce::File& dir)
{
    dir.createDirectory();
    g_listFile = dir.getChildFile("stopped-plugins.xml");
    loadList();

    const auto file = dir.getChildFile("crash-guard.bin");
    if (file.getSize() != (juce::int64)sizeof(Box))
    {
        const juce::MemoryBlock zeros(sizeof(Box), true);
        file.replaceWithData(zeros.getData(), zeros.getSize());
    }

    // 排他で開く。OBS がもう 1 つ動いていれば開けないので、その場合は記録しない
   #if JUCE_WINDOWS
    constexpr bool exclusive = true;
   #else
    constexpr bool exclusive = false; // JUCE の排他は、Windows 以外ではファイルに書き戻さない割り当てになる
   #endif
    g_file = new juce::MemoryMappedFile(file, juce::MemoryMappedFile::readWrite, exclusive);
    if (g_file->getData() == nullptr || g_file->getSize() < sizeof(Box))
    {
        delete g_file;
        g_file = nullptr;
        hostLog("crash-guard.bin is not available (another OBS is running?). Crash recovery is off for this run.");
    }
    else
    {
        auto* box = static_cast<Box*>(g_file->getData());
        if (box->magic == kMagic && box->version == kVersion && box->running.load() != 0)
        {
            examine(*box);
            saveList();
        }
        std::memset(static_cast<void*>(box), 0, sizeof(Box));
        box->magic = kMagic;
        box->version = kVersion;
        box->fault.plugin = kNone;
        box->heartbeatMs = nowMs();
        box->running = 1;
        g_box = box;
        g_heartbeat = new Heartbeat(*box);
    }
    trapUnhandled(onUnhandled);
}

void stop()
{
    untrapUnhandled();
    if (g_file == nullptr)
        return;

    // 正常に終わったので、疑わしいだけだったものは忘れる
    const auto before = g_stopped.size();
    g_stopped.erase(std::remove_if(g_stopped.begin(), g_stopped.end(), [](const Stopped& s) { return s.strikes > 0; }),
                    g_stopped.end());
    if (g_stopped.size() != before)
        saveList();

    delete g_heartbeat;
    g_heartbeat = nullptr;
    g_box.load()->running = 0;
    g_box = &g_memoryBox;
    delete g_file;
    g_file = nullptr;
}

//==============================================================================
int registerPlugin(const juce::PluginDescription& desc)
{
    auto& box = *g_box.load();
    const int n = (int)box.numPlugins.load();
    for (int i = 0; i < n; ++i)
        if (box.plugins[i].uniqueId == desc.uniqueId && readText(box.plugins[i].path) == desc.fileOrIdentifier)
            return i;
    if (n >= kMaxPlugins)
        return kNone;
    auto& p = box.plugins[n];
    p.uniqueId = desc.uniqueId;
    copyText(p.name, desc.name);
    copyText(p.path, desc.fileOrIdentifier);
    box.numPlugins = (std::uint32_t)n + 1;
    return n;
}

void rememberModule(int plugin, juce::AudioPluginInstance& instance)
{
    if (plugin < 0 || plugin >= kMaxPlugins)
        return;
    auto* client = instance.getVST3Client();
    const void* component = client != nullptr ? client->getIComponentPtr() : nullptr;
    // オブジェクトの先頭には、プラグインの DLL の中にある関数の表への参照が入っている
    if (component != nullptr)
        g_modules[plugin] = moduleBaseOf(*static_cast<const void* const*>(component));
}

int acquireChain()
{
    auto& box = *g_box.load();
    for (int i = 0; i < kMaxChains; ++i)
    {
        std::uint32_t expected = 0;
        if (box.chainUsed[i].compare_exchange_strong(expected, 1))
            return i;
    }
    return kNone;
}

void releaseChain(int chain)
{
    if (chain >= 0)
        g_box.load()->chainUsed[chain] = 0;
}

void describeChain(int chain, const juce::String& names)
{
    if (chain >= 0)
        copyText(g_box.load()->chains[chain], names);
}

//==============================================================================
ScopedCall::ScopedCall(int plugin, Op op, int chain) noexcept
{
    if (plugin < 0)
        return;
    auto& box = *g_box.load(std::memory_order_relaxed);
    for (int i = 0; i < kMaxCalls; ++i)
    {
        auto& c = box.calls[i];
        std::uint32_t expected = 0;
        if (c.state.load(std::memory_order_relaxed) != 0
            || !c.state.compare_exchange_strong(expected, 1, std::memory_order_acquire))
            continue;
        c.op = (std::uint32_t)op;
        c.plugin = plugin;
        c.chain = chain;
        c.thread = currentThreadId();
        c.startMs = nowMs();
        c.order = box.nextOrder.fetch_add(1, std::memory_order_relaxed);
        c.state.store(2, std::memory_order_release);
        index = i;
        return;
    }
}

ScopedCall::~ScopedCall() noexcept
{
    if (index >= 0)
        g_box.load(std::memory_order_relaxed)->calls[index].state.store(0, std::memory_order_release);
}

//==============================================================================
bool isStopped(const juce::PluginDescription& desc)
{
    auto* s = find(desc.fileOrIdentifier, desc.uniqueId);
    if (s == nullptr || s->strikes > 0)
        return false;
    if (s->signature == ScanCache::signatureOf(s->path))
        return true;
    log("CRASH NOTE", s->path, s->name + " has been updated, so it is loaded again");
    allow(desc);
    return false;
}

void allow(const juce::PluginDescription& desc)
{
    const auto before = g_stopped.size();
    g_stopped.erase(std::remove_if(g_stopped.begin(), g_stopped.end(),
                                   [&](const Stopped& s) { return samePlugin(s, desc.fileOrIdentifier, desc.uniqueId); }),
                    g_stopped.end());
    if (g_stopped.size() != before)
        saveList();
}

void stoppedWhileRunning(const juce::PluginDescription& desc, int plugin, int chain, const TrappedFault& fault)
{
    addStopped(desc.fileOrIdentifier, desc.name, desc.uniqueId, 0);
    saveList();

    const void* base = moduleBaseOf(fault.address);
    const bool inModule = plugin >= 0 && base != nullptr && base == g_modules[plugin].load();
    const auto offset = inModule ? (std::uint64_t)((const char*)fault.address - (const char*)base) : 0;
    log("PLUGIN CRASH", desc.fileOrIdentifier, desc.name + " crashed while processing audio, "
        + faultText(fault.code, offset, inModule) + ". OBS and the other plug-ins keep running"
        + (chain >= 0 ? ". chain: " + readText(g_box.load()->chains[chain]) : juce::String()));
}

juce::StringArray takeUnannounced()
{
    juce::StringArray names;
    for (auto& s : g_stopped)
        if (s.strikes == 0 && !s.announced)
        {
            names.add(s.name);
            s.announced = true;
        }
    if (!names.isEmpty())
        saveList();
    return names;
}

} // namespace vst3host::crashguard
