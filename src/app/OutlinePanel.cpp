#include "app/OutlinePanel.h"

#include <QAbstractItemDelegate>
#include <QDropEvent>
#include <QKeyEvent>
#include <QMenu>

#include <functional>

namespace pagiseal::app {

namespace {
enum Role { Page = Qt::UserRole, Y, Uri };
constexpr Qt::ItemFlags kFlags = Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable | Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled;
} // namespace

OutlinePanel::OutlinePanel(QWidget* parent) : QTreeWidget(parent)
{
    setHeaderHidden(true);
    setFrameShape(QFrame::NoFrame);
    setAccessibleName(tr("しおり"));
    setEditTriggers(EditKeyPressed);
    setDragDropMode(InternalMove);
    setContextMenuPolicy(Qt::CustomContextMenu);
    connect(this, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item) {
        if (const int page = item->data(0, Page).toInt(); page >= 0)
            emit placeChosen(page, item->data(0, Y).toFloat());
        else if (const QString uri = item->data(0, Uri).toString(); !uri.isEmpty())
            emit linkChosen(uri);
    });
    connect(this, &QTreeWidget::itemChanged, this, [this] {
        if (m_loading)
            return;
        m_adding = false;
        emit outlineEdited(collect());
    });
    connect(itemDelegate(), &QAbstractItemDelegate::closeEditor, this, [this] {
        // 名前を変えずに終えたときも、追加はする
        if (std::exchange(m_adding, false))
            emit outlineEdited(collect());
    });
    connect(this, &QTreeWidget::customContextMenuRequested, this, &OutlinePanel::showMenu);
}

void OutlinePanel::setOutline(const std::vector<pdf::OutlineItem>& items)
{
    m_loading = true;
    // 編集したあとも、同じ順番のしおりを選んだままにする
    int selected = -1, number = 0;
    for (QTreeWidgetItemIterator it(this); *it; ++it, ++number)
        if (*it == currentItem())
            selected = number;
    clear();
    m_empty = items.empty();
    std::vector<QTreeWidgetItem*> parents, opened;
    for (const pdf::OutlineItem& item : items) {
        parents.resize(std::min(size_t(item.level), parents.size()));
        auto* node = parents.empty() ? new QTreeWidgetItem(this) : new QTreeWidgetItem(parents.back());
        node->setText(0, QString::fromStdString(item.title).simplified());
        node->setToolTip(0, node->text(0).toHtmlEscaped());
        node->setData(0, Page, item.page);
        node->setData(0, Y, item.y);
        node->setData(0, Uri, QString::fromStdString(item.uri));
        node->setFlags(kFlags);
        if (item.open)
            opened.push_back(node);
        parents.push_back(node);
    }
    for (QTreeWidgetItem* node : opened)
        node->setExpanded(true);
    if (m_empty) {
        auto* none = new QTreeWidgetItem(this, {tr("しおりはありません。右クリックで追加できます")});
        none->setData(0, Page, -1);
        none->setFlags(Qt::NoItemFlags);
    }
    number = 0;
    for (QTreeWidgetItemIterator it(this); *it; ++it, ++number)
        if (number == selected && !m_empty)
            setCurrentItem(*it);
    m_loading = false;
}

std::vector<pdf::OutlineItem> OutlinePanel::collect() const
{
    std::vector<pdf::OutlineItem> items;
    if (m_empty)
        return items;
    const std::function<void(const QTreeWidgetItem*, int)> walk = [&](const QTreeWidgetItem* node, int level) {
        items.push_back({node->text(0).toStdString(), level, node->data(0, Page).toInt(), node->data(0, Y).toFloat(), node->isExpanded(),
                         node->data(0, Uri).toString().toStdString()});
        for (int i = 0; i < node->childCount(); ++i)
            walk(node->child(i), level + 1);
    };
    for (int i = 0; i < topLevelItemCount(); ++i)
        walk(topLevelItem(i), 0);
    return items;
}

void OutlinePanel::addHere()
{
    m_loading = true;
    if (m_empty)
        clear();
    m_empty = false;
    auto* node = new QTreeWidgetItem({tr("%1 ページ").arg(m_page + 1)});
    node->setData(0, Page, m_page);
    node->setData(0, Y, 0.f);
    node->setFlags(kFlags);
    // 選んでいるしおりの次に置く。なければページの順に合う場所
    if (QTreeWidgetItem* current = currentItem()) {
        if (QTreeWidgetItem* parent = current->parent())
            parent->insertChild(parent->indexOfChild(current) + 1, node);
        else
            insertTopLevelItem(indexOfTopLevelItem(current) + 1, node);
    } else {
        int at = 0;
        while (at < topLevelItemCount() && topLevelItem(at)->data(0, Page).toInt() <= m_page)
            ++at;
        insertTopLevelItem(at, node);
    }
    m_loading = false;
    setCurrentItem(node);
    m_adding = true;
    editItem(node);
}

void OutlinePanel::removeCurrent()
{
    QTreeWidgetItem* item = currentItem();
    if (!item || m_empty)
        return;
    delete item;
    emit outlineEdited(collect());
    if (topLevelItemCount() == 0)
        setOutline({});
}

void OutlinePanel::showMenu(const QPoint& position)
{
    if (QTreeWidgetItem* item = itemAt(position))
        setCurrentItem(item);
    QMenu menu(this);
    menu.addAction(tr("今のページのしおりを追加"), this, &OutlinePanel::addHere);
    if (currentItem() && !m_empty) {
        menu.addAction(tr("名前を変える"), this, [this] { editItem(currentItem()); });
        menu.addAction(tr("行き先を今のページにする"), this, [this] {
            m_loading = true;
            currentItem()->setData(0, Page, m_page);
            currentItem()->setData(0, Y, 0.f);
            currentItem()->setData(0, Uri, QString());
            m_loading = false;
            emit outlineEdited(collect());
        });
        menu.addSeparator();
        menu.addAction(tr("削除（下のしおりも消えます）"), this, &OutlinePanel::removeCurrent);
    }
    menu.exec(viewport()->mapToGlobal(position));
}

void OutlinePanel::dropEvent(QDropEvent* event)
{
    m_loading = true;
    QTreeWidget::dropEvent(event);
    m_loading = false;
    if (event->isAccepted())
        emit outlineEdited(collect());
}

void OutlinePanel::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Delete)
        removeCurrent();
    else
        QTreeWidget::keyPressEvent(event);
}

} // namespace pagiseal::app
