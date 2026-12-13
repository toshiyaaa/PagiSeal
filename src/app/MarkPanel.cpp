#include "app/MarkPanel.h"

#include <QComboBox>
#include <QDateTime>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <map>
#include <set>

namespace pagiseal::app {

MarkPanel::MarkPanel(QWidget* parent) : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 0);
    layout->setSpacing(4);
    auto* filters = new QHBoxLayout;
    m_kind = new QComboBox;
    m_kind->setAccessibleName(tr("種類で絞り込む"));
    m_author = new QComboBox;
    m_author->setAccessibleName(tr("書いた人で絞り込む"));
    for (QComboBox* box : {m_kind, m_author}) {
        box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        box->setMinimumContentsLength(5);
        filters->addWidget(box, 1);
        connect(box, &QComboBox::activated, this, &MarkPanel::rebuild);
    }
    layout->addLayout(filters);
    m_text = new QLineEdit;
    m_text->setPlaceholderText(tr("書き込みの中を探す"));
    m_text->setClearButtonEnabled(true);
    connect(m_text, &QLineEdit::textChanged, this, &MarkPanel::rebuild);
    layout->addWidget(m_text);
    m_tree = new QTreeWidget;
    m_tree->setHeaderHidden(true);
    m_tree->setFrameShape(QFrame::NoFrame);
    m_tree->setWordWrap(true);
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tree->setAccessibleName(tr("書き込みの一覧"));
    layout->addWidget(m_tree, 1);
    auto* row = new QHBoxLayout;
    m_count = new QLabel;
    row->addWidget(m_count, 1);
    auto* more = new QToolButton;
    more->setText(tr("操作"));
    more->setPopupMode(QToolButton::InstantPopup);
    more->setMenu(new QMenu(more));
    connect(more->menu(), &QMenu::aboutToShow, this, [this, more] {
        more->menu()->clear();
        more->menu()->addAction(tr("表示中のものをすべて削除"), this, [this] {
            std::vector<std::pair<int, int>> all;
            for (const auto& [page, mark] : m_marks)
                if (matches(mark) && !mark.locked && mark.replyTo == 0)
                    all.emplace_back(page, mark.id);
            emit deleteRequested(all);
        })->setEnabled(!m_marks.empty());
        more->menu()->addSeparator();
        more->menu()->addAction(tr("書き込みだけを書き出す…"), this, &MarkPanel::exportRequested)->setEnabled(!m_marks.empty());
        more->menu()->addAction(tr("ほかの PDF から取り込む…"), this, &MarkPanel::importRequested);
    });
    row->addWidget(more);
    layout->addLayout(row);

    const auto chosen = [this](QTreeWidgetItem* item) {
        const int i = item->data(0, Qt::UserRole).toInt();
        if (i >= 0 && i < int(m_marks.size()) && m_tree->selectedItems().size() <= 1)
            emit markChosen(m_marks[size_t(i)].first, m_marks[size_t(i)].second);
    };
    connect(m_tree, &QTreeWidget::itemClicked, this, chosen);
    connect(m_tree, &QTreeWidget::itemActivated, this, chosen);
    connect(m_tree, &QTreeWidget::customContextMenuRequested, this, &MarkPanel::showMenu);
}

QString MarkPanel::typeName(const pdf::MarkInfo& mark)
{
    switch (mark.type) {
    case pdf::MarkType::Stamp:
        // 印鑑と同じ種類の注釈なので、PagiSeal が入れた内容で見分ける
        return mark.data.find("\"sign\":\"") != std::string::npos ? tr("チェック・○×") : mark.data.find("\"id\":\"picture\"") != std::string::npos ? tr("画像") : tr("印鑑");
    case pdf::MarkType::Text: return tr("文字");
    case pdf::MarkType::Note: return tr("ふせん");
    case pdf::MarkType::Highlight: return tr("蛍光ペン");
    case pdf::MarkType::Underline: return tr("下線");
    case pdf::MarkType::StrikeOut: return tr("取り消し線");
    case pdf::MarkType::Ink: return tr("手書き");
    case pdf::MarkType::Line: return tr("線");
    case pdf::MarkType::Rectangle: return tr("四角");
    case pdf::MarkType::Ellipse: return tr("円");
    case pdf::MarkType::Polygon: return tr("多角形");
    case pdf::MarkType::PolyLine: return tr("折れ線");
    case pdf::MarkType::Redact: return tr("塗りつぶす予定");
    case pdf::MarkType::Other: break;
    }
    return tr("注釈");
}

void MarkPanel::setMarks(const std::vector<std::pair<int, pdf::MarkInfo>>& marks)
{
    m_marks = marks;
    std::set<QString> kinds;
    std::set<QString> authors;
    for (const auto& [page, mark] : marks) {
        if (mark.replyTo == 0)
            kinds.insert(typeName(mark));
        if (!mark.author.empty())
            authors.insert(QString::fromStdString(mark.author));
    }
    // 選んでいた条件は、そのまま残す
    const QString kind = m_kind->currentIndex() > 0 ? m_kind->currentText() : QString(), author = m_author->currentIndex() > 0 ? m_author->currentText() : QString();
    m_kind->clear();
    m_kind->addItem(tr("すべての種類"));
    for (const QString& name : kinds)
        m_kind->addItem(name);
    m_kind->setCurrentIndex(std::max(0, kind.isEmpty() ? 0 : m_kind->findText(kind)));
    m_author->clear();
    m_author->addItem(tr("すべての人"));
    for (const QString& name : authors)
        m_author->addItem(name);
    m_author->setCurrentIndex(std::max(0, author.isEmpty() ? 0 : m_author->findText(author)));
    rebuild();
}

bool MarkPanel::matches(const pdf::MarkInfo& mark) const
{
    return (m_kind->currentIndex() <= 0 || m_kind->currentText() == typeName(mark))
        && (m_author->currentIndex() <= 0 || m_author->currentText() == QString::fromStdString(mark.author))
        && QString::fromStdString(mark.contents).contains(m_text->text(), Qt::CaseInsensitive);
}

void MarkPanel::rebuild()
{
    m_tree->clear();
    QTreeWidgetItem* group = nullptr;
    int page = -1, count = 0;
    std::map<int, QTreeWidgetItem*> items; // id ごと
    const auto add = [&](QTreeWidgetItem* parent, size_t i) {
        const pdf::MarkInfo& mark = m_marks[i].second;
        QString text = QString::fromStdString(mark.contents).simplified();
        if (text.size() > 80)
            text = text.left(80) + u'…';
        const QString name = mark.replyTo ? tr("返信") : typeName(mark);
        auto* item = new QTreeWidgetItem(parent, {text.isEmpty() ? name : tr("%1：%2").arg(name, text)});
        item->setData(0, Qt::UserRole, int(i));
        QStringList tip;
        if (!mark.author.empty())
            tip << QString::fromStdString(mark.author);
        if (mark.modified > 0)
            tip << QDateTime::fromSecsSinceEpoch(mark.modified).toString("yyyy/MM/dd HH:mm");
        item->setToolTip(0, tip.join(u'\n').toHtmlEscaped());
        items[mark.id] = item;
        return item;
    };
    for (size_t i = 0; i < m_marks.size(); ++i) {
        const auto& [number, mark] = m_marks[i];
        if (mark.replyTo != 0 || !matches(mark))
            continue;
        if (number != page) {
            page = number;
            group = new QTreeWidgetItem(m_tree, {tr("%1 ページ").arg(page + 1)});
            group->setData(0, Qt::UserRole, -1);
            group->setFlags(Qt::ItemIsEnabled);
        }
        add(group, i);
        ++count;
    }
    for (size_t i = 0; i < m_marks.size(); ++i)
        if (const auto parent = items.find(m_marks[i].second.replyTo); m_marks[i].second.replyTo != 0 && parent != items.end())
            add(parent->second, i);
    m_tree->expandAll();
    if (count == 0) {
        auto* none = new QTreeWidgetItem(m_tree, {m_marks.empty() ? tr("書き込みはまだありません") : tr("条件に合う書き込みはありません")});
        none->setData(0, Qt::UserRole, -1);
        none->setFlags(Qt::NoItemFlags);
    }
    m_count->setText(count ? tr("%1 個").arg(count) : QString());
}

std::vector<size_t> MarkPanel::chosen() const
{
    std::vector<size_t> result;
    for (const QTreeWidgetItem* item : m_tree->selectedItems())
        if (const int i = item->data(0, Qt::UserRole).toInt(); i >= 0 && i < int(m_marks.size()))
            result.push_back(size_t(i));
    return result;
}

void MarkPanel::showMenu(const QPoint& at)
{
    const std::vector<size_t> marks = chosen();
    if (marks.empty())
        return;
    QMenu menu(this);
    if (marks.size() == 1)
        menu.addAction(tr("返信を書く…"), this, [this, i = marks[0]] { emit replyRequested(m_marks[i].first, m_marks[i].second); });
    menu.addAction(marks.size() > 1 ? tr("選んだ %1 個を削除").arg(marks.size()) : tr("削除"), this, [this, marks] {
        std::vector<std::pair<int, int>> all;
        for (const size_t i : marks)
            if (!m_marks[i].second.locked)
                all.emplace_back(m_marks[i].first, m_marks[i].second.id);
        emit deleteRequested(all);
    });
    menu.exec(m_tree->viewport()->mapToGlobal(at));
}

void MarkPanel::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    emit marksWanted();
}

} // namespace pagiseal::app
