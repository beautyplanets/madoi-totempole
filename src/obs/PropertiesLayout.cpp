// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// PropertiesLayout.cpp
// Qt のヘッダを使う唯一のファイル。
#include "PropertiesLayout.h"

#include <QApplication>
#include <QEvent>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QStyle>
#include <QStyleOptionButton>

#include <utility>

namespace proplayout {

namespace {

// ボタンの幅に合わせて、名前の後ろを省略する(番号は必ず残す。全文はツールチップに出る)
class FitText : public QObject
{
public:
    FitText(QPushButton* b, const QString& number_, const QString& name_)
        : QObject(b), button(b), number(number_), name(name_)
    {
        b->installEventFilter(this);
        fit();
    }

    bool eventFilter(QObject* o, QEvent* e) override
    {
        if (e->type() == QEvent::Resize || e->type() == QEvent::FontChange)
            fit();
        return QObject::eventFilter(o, e);
    }

private:
    void fit()
    {
        const auto metrics = button->fontMetrics();
        QStyleOptionButton option;
        option.initFrom(button);
        const int inside = button->style()->subElementRect(QStyle::SE_PushButtonContents, &option, button).width();
        const int room = inside - metrics.horizontalAdvance(number);
        QString shown = metrics.elidedText(name, Qt::ElideRight, room);
        if (shown.trimmed().size() < 2) // 「…」だけなら出さない
            shown.clear();
        shown.replace(QLatin1Char('&'), QLatin1String("&&"));
        if (button->text() != number + shown)
            button->setText(number + shown);
    }

    QPushButton* button;
    QString number, name;
};

QWidget* fieldAt(QFormLayout* form, int row)
{
    QLayoutItem* item = row >= 0 && row < form->rowCount() ? form->itemAt(row, QFormLayout::FieldRole) : nullptr;
    return item ? item->widget() : nullptr;
}

// widget は消さずに、その行だけをフォームから外す
void detachRow(QFormLayout* form, int row)
{
    const auto taken = form->takeRow(row);
    delete taken.labelItem;
    delete taken.fieldItem;
}

QHBoxLayout* makeRow(QWidget* row)
{
    auto* box = new QHBoxLayout(row);
    box->setContentsMargins(0, 0, 0, 0);
    box->setSpacing(4);
    return box;
}

void arrange(QFormLayout* form, const Texts& texts)
{
    const QString switchTip = QString::fromStdString(texts.switchTip);
    const QString saveTip = QString::fromStdString(texts.saveTip);

    // 切り替えボタン
    QWidget* buttons = nullptr;
    QHBoxLayout* box = nullptr;
    int insertAt = 0;
    for (int row = 0; row < form->rowCount();)
    {
        auto* b = qobject_cast<QPushButton*>(fieldAt(form, row));
        if (!b || !b->toolTip().startsWith(switchTip))
        {
            ++row;
            continue;
        }
        if (!buttons)
        {
            insertAt = row;
            buttons = new QWidget(form->parentWidget());
            box = makeRow(buttons);
        }
        detachRow(form, row);

        QString text = b->text();
        const QString mark = QString::fromUtf8(kActiveMark);
        const bool active = text.startsWith(mark);
        if (active)
            text = text.mid(mark.size());
        b->setCheckable(true);
        b->setChecked(active);
        b->setMinimumWidth(30);
        b->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);

        const int space = (int)text.indexOf(QLatin1Char(' '));
        const QString number = space < 0 ? text : text.left(space);
        QString name = space < 0 ? QString() : text.mid(space);
        QString css = QStringLiteral("padding-left: 5px; padding-right: 5px;"); // 既定の余白では番号が欠ける
        if (name.trimmed() == QString::fromStdString(texts.emptyLabel)) // 未使用は、文字の代わりに薄くして示す
        {
            name.clear();
            css += QStringLiteral(" color: #808080;");
        }
        b->setStyleSheet(QStringLiteral("QPushButton { %1 }").arg(css));
        name.replace(QLatin1String("&&"), QLatin1String("&"));
        box->addWidget(b, name.isEmpty() ? 1 : 3); // 名前のある番号は広くする
        new FitText(b, number, name);
    }
    if (buttons)
        form->insertRow(insertAt, new QLabel(QString::fromStdString(texts.switchLabel)), buttons);

    // 名前の入力欄(すぐ上の行)と、保存ボタン
    for (int row = 1; row < form->rowCount(); ++row)
    {
        auto* save = qobject_cast<QPushButton*>(fieldAt(form, row));
        auto* edit = qobject_cast<QLineEdit*>(fieldAt(form, row - 1));
        if (!save || !edit || save->toolTip() != saveTip)
            continue;
        QLayoutItem* labelItem = form->itemAt(row - 1, QFormLayout::LabelRole);
        QWidget* label = labelItem ? labelItem->widget() : nullptr;
        detachRow(form, row);
        detachRow(form, row - 1);
        auto* pair = new QWidget(form->parentWidget());
        auto* pairBox = makeRow(pair);
        pairBox->addWidget(edit, 1);
        pairBox->addWidget(save);
        form->insertRow(row - 1, label, pair);
        break;
    }
}

} // namespace

void runLater(std::function<void()> fn)
{
    if (qApp && fn)
        QMetaObject::invokeMethod(qApp, std::move(fn), Qt::QueuedConnection);
}

void arrangeLater(Texts texts)
{
    runLater([texts = std::move(texts)] {
        const auto windows = QApplication::topLevelWidgets();
        for (QWidget* window : windows)
        {
            // OBS がプロパティ画面の中身に付けている名前
            const auto containers = window->findChildren<QWidget*>(QStringLiteral("PropertiesContainer"));
            for (QWidget* c : containers)
                if (auto* form = qobject_cast<QFormLayout*>(c->layout()))
                    arrange(form, texts);
        }
    });
}

} // namespace proplayout
