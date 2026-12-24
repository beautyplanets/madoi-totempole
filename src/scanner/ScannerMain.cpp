// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// ScannerMain.cpp
// MadoiTotemPoleScanner.exe : VST3 プラグインを 1 ファイルだけ読み込んで、含まれるプラグインの情報を XML に書き出す。
// MadoiTotemPole.dll がスキャン時にファイルごとに起動する。
// ここでプラグインがクラッシュしても、落ちるのはこのプロセスだけ(OBS は巻き込まれない)。
//
//   使い方: MadoiTotemPoleScanner.exe <プラグインのパス> <出力XMLのパス>
//   終了コード: 0 = 成功, 2 = 引数エラー, 3 = 例外, 4 = 書き込み失敗, 5 = プラグインが無い
//   (プラグインがクラッシュした場合は Windows の例外コード 0xC0000005 などになる)
#include "../host/JuceIncludes.h"

namespace {

int scanOne(const juce::String& pluginPath, const juce::File& outFile)
{
    if (!juce::File::isAbsolutePath(pluginPath) || !juce::File(pluginPath).exists())
        return 5;
    if (!juce::File::isAbsolutePath(outFile.getFullPathName()))
        return 2;

    juce::VST3PluginFormat format;
    juce::OwnedArray<juce::PluginDescription> found;
    try
    {
        format.findAllTypesForFile(found, pluginPath);
    }
    catch (...)
    {
        return 3;
    }

    juce::XmlElement root("OBS_VST3_SCAN");
    root.setAttribute("file", pluginPath);
    for (auto* d : found)
        if (d != nullptr)
            if (auto x = d->createXml())
                root.addChildElement(x.release());

    return root.writeTo(outFile) ? 0 : 4;
}

class ScannerApp : public juce::JUCEApplicationBase
{
public:
    const juce::String getApplicationName() override { return "MadoiTotemPoleScanner"; }
    const juce::String getApplicationVersion() override { return "1.0"; }
    bool moreThanOneInstanceAllowed() override { return true; }

    void initialise(const juce::String&) override
    {
        const auto args = getCommandLineParameterArray();
        if (args.size() < 2)
        {
            setApplicationReturnValue(2);
            quit();
            return;
        }

        // メッセージループが回り始めてからスキャンする(プラグインによってはメッセージ処理を必要とする)
        const juce::String pluginPath = args[0];
        const juce::File outFile(args[1]);
        juce::MessageManager::callAsync([this, pluginPath, outFile] {
            setApplicationReturnValue(scanOne(pluginPath, outFile));
            quit();
        });
    }

    void shutdown() override {}
    void anotherInstanceStarted(const juce::String&) override {}
    void systemRequestedQuit() override { quit(); }
    void suspended() override {}
    void resumed() override {}

    void unhandledException(const std::exception*, const juce::String&, int) override
    {
        setApplicationReturnValue(3);
        quit();
    }
};

} // namespace

START_JUCE_APPLICATION(ScannerApp)
