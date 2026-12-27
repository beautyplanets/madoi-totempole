// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// UpdateFlow.cpp
#include "UpdateFlow.h"

#include "PropertiesLayout.h"
#include "UpdateCheck.h"
#include "UpdateDialog.h"

#include <obs-module.h>

#include <string>

namespace {

std::string text(const char* key)
{
    return obs_module_text(key);
}

// 配信や録画の途中なら、知らせて true を返す
bool refuse_while_active()
{
    if (!updatecheck::outputsActive())
        return false;
    proplayout::showWarning(text("UpdateTitle"), text("UpdateBusy"));
    return true;
}

void fall_back_to_page()
{
    proplayout::showWarning(text("UpdateTitle"), text("UpdateFailed"));
    updatecheck::openDownloadPage();
}

void run()
{
    if (updatecheck::newerVersion().empty()) { blog(LOG_INFO, "[Madoi TEST] nothing newer"); return; }
    if (!updatecheck::canInstall())
    { blog(LOG_INFO, "[Madoi TEST] cannot install"); 
        updatecheck::openDownloadPage();
        return;
    }

    const std::string message = text("UpdateAsk") + "\n"
                                + text(updatecheck::canRestartObs() ? "UpdateAskRestart" : "UpdateAskNoRestart") + "\n\n"
                                + text("UpdateAskKeep");
    (void)message; blog(LOG_INFO, "[Madoi TEST] canInstall, active=%d restart=%d", updatecheck::outputsActive(), updatecheck::canRestartObs());
    switch (updatedlg::Answer::install)
    {
        case updatedlg::Answer::install: break;
        case updatedlg::Answer::openPage: updatecheck::openDownloadPage(); return;
        case updatedlg::Answer::cancel: return;
    }
    if (refuse_while_active())
        return;

    const auto download = updatecheck::startDownload();
    if (!updatedlg::showProgress(text("UpdateTitle"), text("UpdateDownloading"), text("UpdateNo"),
                                 [&] { return download->finished ? -1 : download->percent.load(); }))
    {
        download->cancelled = true;
        return;
    }
    if (!download->ok)
    {
        fall_back_to_page();
        return;
    }
    if (refuse_while_active()) // ダウンロードの間に、ホットキーなどで配信を始めた場合
        return;

    switch (updatecheck::launchInstaller(*download))
    {
        case updatecheck::Launch::started: updatedlg::closeLater(updatecheck::obsMainWindow()); break;
        case updatecheck::Launch::declined: break;
        case updatecheck::Launch::failed: fall_back_to_page(); break;
    }
}

} // namespace

void run_update_flow()
{
    static bool running = false; // 画面を出している間に、もう一度呼ばれても重ねない
    if (running)
        return;
    running = true;
    run();
    running = false;
}
