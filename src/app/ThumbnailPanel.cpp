#include "app/ThumbnailPanel.h"

#include "app/Theme.h"

#include <QAbstractListModel>
#include <QContextMenuEvent>
#include <QDrag>
#include <QMimeData>
#include <QGuiApplication>
#include <QPainter>
#include <QScrollBar>
#include <QSet>
#include <QStyledItemDelegate>
#include <QUrl>

#include <algorithm>

namespace pagiseal::app {

class ThumbnailPanel::Model : public QAbstractListModel {
public:
    using QAbstractListModel::QAbstractListModel;
    int rowCount(const QModelIndex& parent) const override { return parent.isValid() ? 0 : count; }
    Qt::ItemFlags flags(const QModelIndex& index) const override
    {
        return index.isValid() ? Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled : Qt::NoItemFlags;
    }
    QVariant data(const QModelIndex& index, int role) const override
    {
        if (role == Qt::AccessibleTextRole)
            return ThumbnailPanel::tr("%1 ページ").arg(index.row() + 1);
        return {};
    }
    void reset(int pages)
    {
        beginResetModel();
        count = pages;
        images.clear();
        stale.clear();
        endResetModel();
    }
    void changed(int page) { emit dataChanged(index(page), index(page)); }

    int count = 0;
    QCache<int, QImage> images{300};
    QSet<int> stale;
};

namespace {

class Delegate : public QStyledItemDelegate {
public:
    using Images = QCache<int, QImage>;
    Delegate(const Images* images, QObject* parent) : QStyledItemDelegate(parent), m_images(images) {}

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex&) const override
    {
        return {theme::kThumbnailSize, theme::kThumbnailSize + option.fontMetrics.height() + 18};
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        const theme::Colors& c = theme::colors();
        const bool current = option.state & QStyle::State_Selected;
        const auto* list = qobject_cast<const QListView*>(option.widget);
        const bool active = list && list->currentIndex() == index;
        painter->save();
        if (current) {
            QColor tint = c.accent;
            tint.setAlphaF(0.14f);
            painter->fillRect(option.rect.adjusted(2, 2, -2, -2), tint);
        }
        const int label = option.fontMetrics.height() + 4;
        const QRect space = option.rect.adjusted(8, 8, -8, -label - 4);
        QRect box(0, 0, space.height() * 7 / 10, space.height());
        const QImage* image = m_images->object(index.row());
        if (image && !image->isNull())
            box.setSize(image->size().scaled(space.size(), Qt::KeepAspectRatio));
        box.moveCenter(space.center());
        painter->fillRect(box, Qt::white);
        if (image && !image->isNull()) {
            painter->setRenderHint(QPainter::SmoothPixmapTransform);
            painter->drawImage(box, *image);
        }
        painter->setPen(QPen(current ? c.accent : c.pageEdge, current ? 3 : 1));
        painter->drawRect(current ? box.adjusted(-2, -2, 1, 1) : box.adjusted(-1, -1, 0, 0));
        painter->setPen(current ? c.accent : c.text);
        QFont font = option.font;
        font.setBold(active);
        painter->setFont(font);
        painter->drawText(QRect(option.rect.left(), option.rect.bottom() - label, option.rect.width(), label),
                          Qt::AlignCenter, QString::number(index.row() + 1));
        painter->restore();
    }

private:
    const Images* m_images;
};

} // namespace

ThumbnailPanel::ThumbnailPanel(QWidget* parent) : QListView(parent), m_model(new Model(this))
{
    setModel(m_model);
    setItemDelegate(new Delegate(&m_model->images, this));
    setUniformItemSizes(true);
    setVerticalScrollMode(ScrollPerPixel);
    setFrameShape(QFrame::NoFrame);
    setAccessibleName(tr("ページの一覧"));
    setSelectionMode(ExtendedSelection);
    setDragEnabled(true);
    setAcceptDrops(true);
    setDropIndicatorShown(false);
    connect(this, &QListView::clicked, this, [this](const QModelIndex& i) {
        if (!(QGuiApplication::keyboardModifiers() & (Qt::ControlModifier | Qt::ShiftModifier)))
            emit pageChosen(i.row());
    });
    connect(this, &QListView::activated, this, [this](const QModelIndex& i) { emit pageChosen(i.row()); });
}

void ThumbnailPanel::setPageCount(int count) { m_model->reset(count); }

void ThumbnailPanel::setPages(const std::vector<int>& before, const std::vector<int>& now)
{
    QHash<int, QImage> kept;
    std::vector<int> selected;
    for (const int page : selectedPages())
        if (page < int(before.size()))
            selected.push_back(before[size_t(page)]);
    for (size_t i = 0; i < before.size(); ++i)
        if (const QImage* image = m_model->images.object(int(i)))
            kept.insert(before[i], *image);
    const int scroll = verticalScrollBar()->value();
    m_model->reset(int(now.size()));
    for (size_t i = 0; i < now.size(); ++i)
        if (const auto it = kept.constFind(now[i]); it != kept.constEnd())
            m_model->images.insert(int(i), new QImage(*it));
    doItemsLayout();
    verticalScrollBar()->setValue(scroll);
    // 動かしたページを、選んだままにする
    std::vector<int> pages;
    for (size_t i = 0; i < now.size(); ++i)
        if (std::find(selected.begin(), selected.end(), now[i]) != selected.end())
            pages.push_back(int(i));
    selectPages(pages);
}

std::vector<int> ThumbnailPanel::selectedPages() const
{
    std::vector<int> pages;
    for (const QModelIndex& i : selectionModel()->selectedIndexes())
        pages.push_back(i.row());
    std::sort(pages.begin(), pages.end());
    return pages;
}

void ThumbnailPanel::selectPages(const std::vector<int>& pages)
{
    QItemSelection selection;
    for (const int page : pages)
        selection.select(m_model->index(page), m_model->index(page));
    selectionModel()->select(selection, QItemSelectionModel::ClearAndSelect);
}

void ThumbnailPanel::setCurrentPage(int page)
{
    const QModelIndex index = m_model->index(page);
    if (index == currentIndex() || !index.isValid())
        return;
    // 複数を選んでいる間は、紙面を動かしても選択を変えない
    const bool keep = selectedPages().size() > 1;
    selectionModel()->setCurrentIndex(index, keep ? QItemSelectionModel::NoUpdate : QItemSelectionModel::ClearAndSelect);
    scrollTo(index);
}

// ---- 並べ替え

int ThumbnailPanel::placeAt(const QPoint& position) const
{
    const QModelIndex index = indexAt(position);
    if (!index.isValid())
        return position.y() < 0 || m_model->count == 0 ? 0 : m_model->count;
    return index.row() + (position.y() > visualRect(index).center().y() ? 1 : 0);
}

void ThumbnailPanel::startDrag(Qt::DropActions)
{
    const std::vector<int> pages = selectedPages();
    if (pages.empty())
        return;
    auto* drag = new QDrag(this);
    auto* data = new QMimeData;
    data->setData("application/x-pagiseal-pages", {});
    drag->setMimeData(data);
    if (const QImage* image = m_model->images.object(pages.front())) {
        QPixmap pixmap = QPixmap::fromImage(image->scaled(90, 90, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        if (pages.size() > 1) {
            QPainter p(&pixmap);
            p.fillRect(QRect(0, 0, 34, 24), theme::colors().accent);
            p.setPen(theme::colors().onAccent);
            p.drawText(QRect(0, 0, 34, 24), Qt::AlignCenter, QString::number(pages.size()));
        }
        drag->setPixmap(pixmap);
    }
    drag->exec(Qt::MoveAction);
}

void ThumbnailPanel::dragEnterEvent(QDragEnterEvent* event)
{
    if (event->source() == this || event->mimeData()->hasUrls())
        event->acceptProposedAction();
}

void ThumbnailPanel::dragMoveEvent(QDragMoveEvent* event)
{
    QListView::dragMoveEvent(event); // 端に近づいたときの自動スクロール
    if (event->source() != this && !event->mimeData()->hasUrls()) {
        event->ignore();
        return;
    }
    m_dropAt = placeAt(event->position().toPoint());
    viewport()->update();
    event->acceptProposedAction();
}

void ThumbnailPanel::dragLeaveEvent(QDragLeaveEvent* event)
{
    QListView::dragLeaveEvent(event);
    m_dropAt = -1;
    viewport()->update();
}

void ThumbnailPanel::dropEvent(QDropEvent* event)
{
    const int at = placeAt(event->position().toPoint());
    m_dropAt = -1;
    viewport()->update();
    stopAutoScroll();
    setState(NoState);
    if (event->source() == this) {
        emit pagesMoved(selectedPages(), at);
    } else if (event->mimeData()->hasUrls()) {
        QStringList files;
        for (const QUrl& url : event->mimeData()->urls())
            if (url.isLocalFile())
                files << url.toLocalFile();
        if (!files.isEmpty())
            emit filesDropped(files, at);
    }
    event->acceptProposedAction();
}

void ThumbnailPanel::contextMenuEvent(QContextMenuEvent* event) { emit menuRequested(event->globalPos()); }

void ThumbnailPanel::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Delete)
        emit deleteRequested();
    else
        QListView::keyPressEvent(event);
}

void ThumbnailPanel::setThumbnail(int page, const QImage& image)
{
    m_model->stale.remove(page);
    m_model->images.insert(page, new QImage(image));
    m_model->changed(page);
}

void ThumbnailPanel::markStale()
{
    for (const int page : m_model->images.keys())
        m_model->stale.insert(page);
    viewport()->update();
}

std::vector<int> ThumbnailPanel::missing() const
{
    std::vector<int> pages;
    if (!isVisible() || m_model->count == 0)
        return pages;
    const QModelIndex first = indexAt({viewport()->width() / 2, 1});
    if (!first.isValid())
        return pages;
    const int rowHeight = std::max(1, visualRect(first).height());
    const int last = std::min(m_model->count - 1, first.row() + viewport()->height() / rowHeight + 2);
    for (int i = first.row(); i <= last; ++i)
        if (!m_model->images.contains(i) || m_model->stale.contains(i))
            pages.push_back(i);
    return pages;
}

void ThumbnailPanel::paintEvent(QPaintEvent* event)
{
    QListView::paintEvent(event);
    if (m_dropAt >= 0 && m_model->count > 0) {
        const bool last = m_dropAt >= m_model->count;
        const QRect r = visualRect(m_model->index(last ? m_model->count - 1 : m_dropAt));
        QPainter(viewport()).fillRect(r.left() + 6, (last ? r.bottom() : r.top()) - 1, r.width() - 12, 3, theme::colors().accent);
    }
    if (!missing().empty())
        emit missingChanged();
}

} // namespace pagiseal::app
