// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// PropertiesLayout.cpp
// Qt のヘッダを使うのは、このファイルと PresetDialogs.cpp だけ。
#include "PropertiesLayout.h"

#include <QApplication>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QStyle>
#include <QStyleOptionButton>
#include <QThread>

#include <utility>
#include <vector>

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

// 自分の画面なら並べ直して true を返す
bool arrange(QFormLayout* form, const Texts& texts)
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
    if (!buttons)
        return false; // ほかのフィルタの画面か、並べ直した後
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

    // 書き出しと読み込み
    const QString exportTip = QString::fromStdString(texts.exportTip);
    const QString importTip = QString::fromStdString(texts.importTip);
    for (int row = 1; row < form->rowCount(); ++row)
    {
        auto* first = qobject_cast<QPushButton*>(fieldAt(form, row - 1));
        auto* second = qobject_cast<QPushButton*>(fieldAt(form, row));
        if (!first || !second || first->toolTip() != exportTip || second->toolTip() != importTip)
            continue;
        detachRow(form, row);
        detachRow(form, row - 1);
        auto* pair = new QWidget(form->parentWidget());
        auto* pairBox = makeRow(pair);
        pairBox->addWidget(first);
        pairBox->addWidget(second);
        pairBox->addStretch(1);
        form->insertRow(row - 1, static_cast<QWidget*>(nullptr), pair);
        break;
    }
    return true;
}

QList<QWidget*> propertyContainers()
{
    QList<QWidget*> found;
    const auto windows = QApplication::topLevelWidgets();
    for (QWidget* window : windows) // OBS がプロパティ画面の中身に付けている名前
        found += window->findChildren<QWidget*>(QStringLiteral("PropertiesContainer"));
    return found;
}

QScrollArea* scrollAreaOf(QWidget* container)
{
    QWidget* viewport = container->parentWidget();
    auto* area = viewport ? qobject_cast<QScrollArea*>(viewport->parentWidget()) : nullptr;
    return area && area->widget() == container ? area : nullptr;
}

} // namespace

void runLater(std::function<void()> fn)
{
    if (qApp && fn)
        QMetaObject::invokeMethod(qApp, std::move(fn), Qt::QueuedConnection);
}

void arrangeLater(Texts texts)
{
    // 画面を作り直すとき、OBS は並べ直す前の(縦に長い)高さでスクロール位置を決めるので、ずれてしまう。
    // 作り直す前の位置を覚えておき、並べ直した後に戻す
    std::vector<std::pair<QPointer<QScrollArea>, int>> scrolls;
    if (qApp && QThread::currentThread() == qApp->thread())
        for (QWidget* c : propertyContainers())
            if (QScrollArea* area = scrollAreaOf(c))
                scrolls.emplace_back(area, area->verticalScrollBar()->value());

    runLater([texts = std::move(texts), scrolls = std::move(scrolls)] {
        for (QWidget* c : propertyContainers())
        {
            auto* form = qobject_cast<QFormLayout*>(c->layout());
            if (!form || !arrange(form, texts))
                continue;
            QScrollArea* area = scrollAreaOf(c);
            for (auto& [before, value] : scrolls)
            {
                if (!area || before != area)
                    continue;
                // 足した行は後から表示されるので、先に表示して高さを決める
                const auto rows = c->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly);
                for (QWidget* w : rows)
                    w->show();
                form->activate();
                QEvent layoutChanged(QEvent::LayoutRequest); // スクロールの範囲を今すぐ計算し直してもらう
                QCoreApplication::sendEvent(c, &layoutChanged);
                area->verticalScrollBar()->setValue(value);
                break;
            }
        }
    });
}

static QString fileFilter(const std::string& fileKind, const std::string& pattern = "*.json")
{
    return QString::fromStdString(fileKind + " (" + pattern + ")");
}

std::string askSavePath(const std::string& title, const std::string& fileKind, const std::string& fileName,
                        const std::string& pattern)
{
    return QFileDialog::getSaveFileName(QApplication::activeWindow(), QString::fromStdString(title),
                                        QDir::home().filePath(QString::fromStdString(fileName)),
                                        fileFilter(fileKind, pattern))
        .toStdString();
}

std::string askOpenPath(const std::string& title, const std::string& fileKind)
{
    return QFileDialog::getOpenFileName(QApplication::activeWindow(), QString::fromStdString(title), QDir::homePath(),
                                        fileFilter(fileKind))
        .toStdString();
}

bool askYesNo(const std::string& title, const std::string& text, const std::string& yes, const std::string& no)
{
    QMessageBox box(QMessageBox::Question, QString::fromStdString(title), QString::fromStdString(text),
                    QMessageBox::NoButton, QApplication::activeWindow());
    auto* yesButton = box.addButton(QString::fromStdString(yes), QMessageBox::YesRole);
    auto* noButton = box.addButton(QString::fromStdString(no), QMessageBox::NoRole);
    box.setDefaultButton(noButton);
    box.setEscapeButton(noButton);
    box.exec();
    return box.clickedButton() == yesButton;
}

void showWarning(const std::string& title, const std::string& text)
{
    QMessageBox::warning(QApplication::activeWindow(), QString::fromStdString(title), QString::fromStdString(text));
}

void showInfo(const std::string& title, const std::string& text)
{
    QMessageBox::information(QApplication::activeWindow(), QString::fromStdString(title), QString::fromStdString(text));
}

} // namespace proplayout
