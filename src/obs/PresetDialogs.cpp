// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// PresetDialogs.cpp
#include "PresetDialogs.h"

#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

namespace presetdlg {

namespace {

QString q(const std::string& s)
{
    return QString::fromStdString(s);
}

QLabel* makeLabel(const std::string& text)
{
    auto* label = new QLabel(q(text));
    label->setTextFormat(Qt::PlainText); // もらったファイルの中の名前も出すので、HTML として扱わない
    label->setWordWrap(true);
    return label;
}

QComboBox* makeCombo(const std::vector<std::string>& items, int current)
{
    auto* box = new QComboBox;
    for (auto& i : items)
        box->addItem(q(i));
    box->setCurrentIndex(current);
    box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon); // 長い名前で画面を広げない
    box->setMinimumContentsLength(28);
    return box;
}

QDialogButtonBox* makeButtons(QDialog& dialog, const std::string& ok, const std::string& cancel)
{
    auto* buttons = new QDialogButtonBox;
    buttons->addButton(q(ok), QDialogButtonBox::AcceptRole)->setDefault(true);
    buttons->addButton(q(cancel), QDialogButtonBox::RejectRole);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    return buttons;
}

} // namespace

int askChoice(const std::string& title, const std::string& label, const std::vector<std::string>& items, int initial,
              const std::string& ok, const std::string& cancel)
{
    QDialog dialog(QApplication::activeWindow());
    dialog.setWindowTitle(q(title));
    auto* form = new QFormLayout(&dialog);
    auto* box = makeCombo(items, initial);
    form->addRow(q(label), box);
    form->addRow(makeButtons(dialog, ok, cancel));
    return dialog.exec() == QDialog::Accepted ? box->currentIndex() : -1;
}

ImportAnswer askImport(const ImportRequest& request)
{
    const auto& texts = request.texts;
    QDialog dialog(QApplication::activeWindow());
    dialog.setWindowTitle(q(texts.title));
    auto* layout = new QVBoxLayout(&dialog);

    auto* form = new QFormLayout;
    auto* source = makeCombo(request.sources, 0);
    source->setEnabled(request.sources.size() > 1);
    auto* target = makeCombo(request.targets, request.target);
    target->setPlaceholderText(q(texts.chooseTarget));
    form->addRow(q(texts.source), source);
    form->addRow(q(texts.target), target);
    layout->addLayout(form);

    auto* note = makeLabel({});
    layout->addWidget(note);

    // 見つからないプラグイン。多いときはスクロールする
    auto* area = new QScrollArea;
    area->setWidgetResizable(true);
    area->setMinimumSize(480, 190);
    layout->addWidget(area, 1);

    auto* buttons = makeButtons(dialog, texts.ok, texts.cancel);
    layout->addWidget(buttons);
    QPushButton* okButton = nullptr;
    for (auto* b : buttons->buttons())
        if (buttons->buttonRole(b) == QDialogButtonBox::AcceptRole)
            okButton = qobject_cast<QPushButton*>(b);

    std::vector<QComboBox*> rows;
    const auto isAll = [&] { return request.firstIsAll && source->currentIndex() == 0; };
    const auto updateOk = [&] {
        target->setEnabled(!isAll());
        okButton->setEnabled(isAll() || target->currentIndex() >= 0);
    };
    const auto showSource = [&] {
        const SourceInfo info = request.describe(source->currentIndex());
        note->setText(q(info.note));
        note->setVisible(!info.note.empty());
        rows.clear();
        auto* inner = new QWidget;
        auto* list = new QFormLayout(inner);
        list->setRowWrapPolicy(QFormLayout::WrapAllRows);
        if (!info.missing.empty())
            list->addRow(makeLabel(texts.missing));
        for (auto& m : info.missing)
        {
            std::vector<std::string> items { m.alternatives.empty() ? texts.noAlternative : texts.keepMissing };
            items.insert(items.end(), m.alternatives.begin(), m.alternatives.end());
            auto* box = makeCombo(items, 0);
            box->setEnabled(items.size() > 1);
            list->addRow(makeLabel(m.name), box);
            rows.push_back(box);
        }
        area->setWidget(inner); // 前の中身は消える
        area->setVisible(!info.missing.empty());
        updateOk();
        dialog.adjustSize();
    };
    QObject::connect(source, &QComboBox::currentIndexChanged, &dialog, showSource);
    QObject::connect(target, &QComboBox::currentIndexChanged, &dialog, updateOk);
    showSource();

    ImportAnswer answer;
    answer.ok = dialog.exec() == QDialog::Accepted;
    answer.source = source->currentIndex();
    answer.target = isAll() ? -1 : target->currentIndex();
    for (auto* box : rows)
        answer.alternatives.push_back(box->currentIndex() - 1);
    return answer;
}

} // namespace presetdlg
