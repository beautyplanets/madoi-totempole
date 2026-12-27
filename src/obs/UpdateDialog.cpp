// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// UpdateDialog.cpp
#include "UpdateDialog.h"

#include <QApplication>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QTimer>
#include <QWidget>

namespace updatedlg {

namespace {

QString q(const std::string& s)
{
    return QString::fromStdString(s);
}

} // namespace

Answer ask(const std::string& title, const std::string& text, const std::string& install, const std::string& openPage,
           const std::string& cancel)
{
    QMessageBox box(QMessageBox::Question, q(title), q(text), QMessageBox::NoButton, QApplication::activeWindow());
    auto* installButton = box.addButton(q(install), QMessageBox::AcceptRole);
    auto* pageButton = box.addButton(q(openPage), QMessageBox::ActionRole);
    auto* cancelButton = box.addButton(q(cancel), QMessageBox::RejectRole);
    box.setDefaultButton(cancelButton);
    box.setEscapeButton(cancelButton);
    box.exec();
    if (box.clickedButton() == installButton)
        return Answer::install;
    return box.clickedButton() == pageButton ? Answer::openPage : Answer::cancel;
}

bool showProgress(const std::string& title, const std::string& text, const std::string& cancel,
                  const std::function<int()>& percent)
{
    QProgressDialog dialog(q(text), q(cancel), 0, 100, QApplication::activeWindow());
    dialog.setWindowTitle(q(title));
    dialog.setWindowModality(Qt::ApplicationModal);
    dialog.setAutoClose(false); // 100% になっても、percent が負の値を返すまで待つ
    dialog.setAutoReset(false);
    dialog.setMinimumWidth(360);
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, &dialog, [&] {
        const int value = percent();
        if (value < 0)
            dialog.accept();
        else
            dialog.setValue(value);
    });
    timer.start(100);
    return dialog.exec() == QDialog::Accepted;
}

void closeLater(void* window)
{
    if (window)
        QMetaObject::invokeMethod(static_cast<QWidget*>(window), "close", Qt::QueuedConnection);
}

} // namespace updatedlg
