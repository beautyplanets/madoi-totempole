// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// CrashPlugin.cpp
// テスト用の VST3 プラグイン。ふだんは音を半分の大きさにするだけ。環境変数で頼まれた所で、わざと落ちる。
//   MADOI_TEST_CRASH=<落ち方>   落ち方は crashNow と maybeCrash の呼び出しを参照
// ファイル名が Bad で始まるものだけが落ちる(同じ DLL を Good.vst3 と Bad.vst3 に写して使う)。
#include "pluginterfaces/base/ipluginbase.h"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <thread>

#if defined(_WIN32)
 #define WIN32_LEAN_AND_MEAN
 #define NOMINMAX
 #include <windows.h>
#else
 #include <dlfcn.h>
#endif

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {

const FUID kClassId(0x4D61646F, 0x69546573, 0x74437261, 0x73680001);

std::string moduleName()
{
#if defined(_WIN32)
    HMODULE self = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCSTR>(&moduleName), &self);
    char buf[MAX_PATH] = {};
    GetModuleFileNameA(self, buf, MAX_PATH);
    std::string path = buf;
#else
    Dl_info info = {};
    dladdr(reinterpret_cast<void*>(&moduleName), &info);
    std::string path = info.dli_fname;
#endif
    path = path.substr(path.find_last_of("/\\") + 1);
    return path.substr(0, path.find('.'));
}

bool wants(const char* how)
{
    const char* v = std::getenv("MADOI_TEST_CRASH");
    return v != nullptr && std::strcmp(v, how) == 0 && moduleName().rfind("Bad", 0) == 0;
}

int* volatile g_null = nullptr;

void crashNow() { *g_null = 1; }

void endProcess()
{
#if defined(_WIN32)
    TerminateProcess(GetCurrentProcess(), 99);
#else
    std::_Exit(99);
#endif
}

class Plugin : public IComponent, public IAudioProcessor, public IEditController
{
public:
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override
    {
        if (FUnknownPrivate::iidEqual(iid, IAudioProcessor::iid))
            *obj = static_cast<IAudioProcessor*>(this);
        else if (FUnknownPrivate::iidEqual(iid, IEditController::iid))
            *obj = static_cast<IEditController*>(this);
        else if (FUnknownPrivate::iidEqual(iid, IComponent::iid) || FUnknownPrivate::iidEqual(iid, IPluginBase::iid)
                 || FUnknownPrivate::iidEqual(iid, FUnknown::iid))
            *obj = static_cast<IComponent*>(this);
        else
        {
            *obj = nullptr;
            return kNoInterface;
        }
        addRef();
        return kResultOk;
    }
    uint32 PLUGIN_API addRef() override { return ++refs; }
    uint32 PLUGIN_API release() override
    {
        if (--refs > 0)
            return (uint32)refs;
        delete this;
        return 0;
    }

    tresult PLUGIN_API initialize(FUnknown*) override
    {
        if (wants("load"))
            crashNow();
        return kResultOk;
    }
    tresult PLUGIN_API terminate() override
    {
        if (wants("release"))
            crashNow();
        return kResultOk;
    }

    tresult PLUGIN_API getControllerClassId(TUID) override { return kNotImplemented; }
    tresult PLUGIN_API setIoMode(IoMode) override { return kNotImplemented; }
    int32 PLUGIN_API getBusCount(MediaType type, BusDirection) override { return type == kAudio ? 1 : 0; }
    tresult PLUGIN_API getBusInfo(MediaType type, BusDirection dir, int32 index, BusInfo& bus) override
    {
        if (type != kAudio || index != 0)
            return kInvalidArgument;
        bus = {};
        bus.mediaType = type;
        bus.direction = dir;
        bus.channelCount = 2;
        bus.busType = kMain;
        bus.flags = BusInfo::kDefaultActive;
        return kResultOk;
    }
    tresult PLUGIN_API getRoutingInfo(RoutingInfo&, RoutingInfo&) override { return kNotImplemented; }
    tresult PLUGIN_API activateBus(MediaType, BusDirection, int32, TBool) override { return kResultOk; }
    tresult PLUGIN_API setActive(TBool active) override
    {
        if (active && wants("thread")) // プラグインが自分で動かしているスレッドの中で落ちる
            std::thread([] { std::this_thread::sleep_for(std::chrono::milliseconds(300)); crashNow(); }).detach();
#if defined(_WIN32)
        if (active && wants("system")) // 同じく。ただし落ちる場所は Windows の部品の中
            std::thread([] {
                std::this_thread::sleep_for(std::chrono::milliseconds(300));
                RaiseException(0xC0000005, 0, 0, nullptr);
                std::printf(" ");
            }).detach();
#endif
        return kResultOk;
    }
    tresult PLUGIN_API setState(IBStream* s) override { return s->read(&value, sizeof(value), nullptr); }
    tresult PLUGIN_API getState(IBStream* s) override { return s->write(&value, sizeof(value), nullptr); }

    tresult PLUGIN_API setBusArrangements(SpeakerArrangement* in, int32 numIn, SpeakerArrangement* out, int32 numOut) override
    {
        return numIn == 1 && numOut == 1 && in[0] == SpeakerArr::kStereo && out[0] == SpeakerArr::kStereo ? kResultTrue
                                                                                                        : kResultFalse;
    }
    tresult PLUGIN_API getBusArrangement(BusDirection, int32, SpeakerArrangement& arr) override
    {
        arr = SpeakerArr::kStereo;
        return kResultOk;
    }
    tresult PLUGIN_API canProcessSampleSize(int32 size) override { return size == kSample32 ? kResultTrue : kResultFalse; }
    uint32 PLUGIN_API getLatencySamples() override { return 0; }
    tresult PLUGIN_API setupProcessing(ProcessSetup&) override { return kResultOk; }
    tresult PLUGIN_API setProcessing(TBool) override { return kResultOk; }
    tresult PLUGIN_API process(ProcessData& d) override
    {
        if (d.numSamples <= 0 || d.numInputs < 1 || d.numOutputs < 1)
            return kResultOk;
        if (++blocks >= 20)
        {
            if (wants("process"))
                crashNow();
            if (wants("throw"))
                throw std::runtime_error("test");
            if (wants("end"))
                endProcess();
            if (wants("hang"))
            {
                std::this_thread::sleep_for(std::chrono::seconds(5));
                endProcess(); // 使っている人がタスクマネージャーで終わらせたのと同じ
            }
        }
        for (int c = 0; c < d.outputs[0].numChannels; ++c)
            for (int i = 0; i < d.numSamples; ++i)
                d.outputs[0].channelBuffers32[c][i] = d.inputs[0].channelBuffers32[c][i] * 0.5f;
        return kResultOk;
    }
    uint32 PLUGIN_API getTailSamples() override { return 0; }

    // つまみも画面も無い
    tresult PLUGIN_API setComponentState(IBStream*) override { return kResultOk; }
    int32 PLUGIN_API getParameterCount() override { return 0; }
    tresult PLUGIN_API getParameterInfo(int32, ParameterInfo&) override { return kInvalidArgument; }
    tresult PLUGIN_API getParamStringByValue(ParamID, ParamValue, String128) override { return kInvalidArgument; }
    tresult PLUGIN_API getParamValueByString(ParamID, TChar*, ParamValue&) override { return kInvalidArgument; }
    ParamValue PLUGIN_API normalizedParamToPlain(ParamID, ParamValue v) override { return v; }
    ParamValue PLUGIN_API plainParamToNormalized(ParamID, ParamValue v) override { return v; }
    ParamValue PLUGIN_API getParamNormalized(ParamID) override { return 0.0; }
    tresult PLUGIN_API setParamNormalized(ParamID, ParamValue) override { return kInvalidArgument; }
    tresult PLUGIN_API setComponentHandler(IComponentHandler*) override { return kResultOk; }
    IPlugView* PLUGIN_API createView(FIDString) override { return nullptr; }

private:
    virtual ~Plugin() = default;
    int refs = 1, blocks = 0;
    int32 value = 12345;
};

class Factory : public IPluginFactory
{
public:
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override
    {
        if (FUnknownPrivate::iidEqual(iid, IPluginFactory::iid) || FUnknownPrivate::iidEqual(iid, FUnknown::iid))
        {
            *obj = this;
            return kResultOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return 1; }
    uint32 PLUGIN_API release() override { return 1; }
    tresult PLUGIN_API getFactoryInfo(PFactoryInfo* info) override
    {
        *info = PFactoryInfo("Test", "", "", 0);
        return kResultOk;
    }
    int32 PLUGIN_API countClasses() override { return 1; }
    tresult PLUGIN_API getClassInfo(int32, PClassInfo* info) override
    {
        TUID id;
        kClassId.toTUID(id);
        *info = PClassInfo(id, PClassInfo::kManyInstances, kVstAudioEffectClass, moduleName().c_str());
        return kResultOk;
    }
    tresult PLUGIN_API createInstance(FIDString cid, FIDString iid, void** obj) override
    {
        *obj = nullptr;
        TUID id;
        kClassId.toTUID(id);
        if (std::memcmp(cid, id, sizeof(TUID)) != 0)
            return kNoInterface;
        auto* p = new Plugin();
        const auto r = p->queryInterface(iid, obj);
        static_cast<IComponent*>(p)->release();
        return r;
    }
};

} // namespace

#if defined(_WIN32)
 #define TEST_EXPORT extern "C" __declspec(dllexport)
TEST_EXPORT bool InitDll() { return true; }
TEST_EXPORT bool ExitDll() { return true; }
#else
 #define TEST_EXPORT extern "C" __attribute__((visibility("default")))
TEST_EXPORT bool ModuleEntry(void*) { return true; }
TEST_EXPORT bool ModuleExit() { return true; }
#endif

TEST_EXPORT IPluginFactory* PLUGIN_API GetPluginFactory()
{
    static Factory factory;
    return &factory;
}

namespace Steinberg {
namespace Vst {
DEF_CLASS_IID(IComponent)
DEF_CLASS_IID(IAudioProcessor)
DEF_CLASS_IID(IEditController)
}
}
