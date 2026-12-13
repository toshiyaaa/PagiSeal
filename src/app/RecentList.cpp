#include "app/RecentList.h"

#include "app/Theme.h"

#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QPainter>
#include <QStandardPaths>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

namespace pagiseal::app {

namespace {

enum Role { PathRole = Qt::UserRole, PlaceRole, TimeRole };
constexpr int kEdge = 14; // 行の左右の余白
constexpr int kGap = 9;   // 行の上下の余白

class RowDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex&) const override
    {
        return {200, 2 * option.fontMetrics.height() + 2 * kGap + 4};
    }
    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        const theme::Colors& c = theme::colors();
        const bool focused = option.state & QStyle::State_HasFocus, hover = option.state & QStyle::State_MouseOver;
        painter->save();
        if (hover || focused)
            painter->fillRect(option.rect, c.hover);
        if (index.row() > 0) {
            painter->setPen(c.line);
            painter->drawLine(option.rect.topLeft(), option.rect.topRight());
        }
        if (focused) {
            painter->setPen(QPen(c.accent, 2));
            painter->drawRect(option.rect.adjusted(1, 1, -1, -1));
        }
        QRect row = option.rect.adjusted(kEdge, kGap, -kEdge, -kGap);
        const int side = theme::kToolIcon;
        theme::icon("document").paint(painter, QRect(row.left(), row.center().y() - side / 2, side, side));
        row.setLeft(row.left() + side + kEdge);

        const QString time = index.data(TimeRole).toString();
        const int timeWidth = option.fontMetrics.horizontalAdvance(time);
        painter->setFont(option.font);
        painter->setPen(c.text);
        painter->drawText(row, Qt::AlignRight | Qt::AlignVCenter, time);
        row.setRight(row.right() - timeWidth - 2 * kEdge);

        QFont bold = option.font;
        bold.setBold(true);
        painter->setFont(bold);
        painter->drawText(row, Qt::AlignLeft | Qt::AlignTop, QFontMetrics(bold).elidedText(index.data().toString(), Qt::ElideMiddle, row.width()));
        painter->setFont(option.font);
        painter->setPen(c.mutedText);
        painter->drawText(row, Qt::AlignLeft | Qt::AlignBottom, option.fontMetrics.elidedText(index.data(PlaceRole).toString(), Qt::ElideMiddle, row.width()));
        painter->restore();
    }
};

// 全部の行が入る高さを望み、画面が低いときは縮んでスクロールする
class Rows : public QListWidget {
public:
    using QListWidget::QListWidget;
    QSize sizeHint() const override { return {400, count() * rowHeight()}; }
    QSize minimumSizeHint() const override { return {200, std::min(count(), 2) * rowHeight()}; }

protected:
    void keyPressEvent(QKeyEvent* event) override
    {
        if (currentItem() && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter || event->key() == Qt::Key_Space))
            emit itemClicked(currentItem());
        else
            QListWidget::keyPressEvent(event);
    }

private:
    int rowHeight() const { return count() > 0 ? sizeHintForRow(0) : 0; }
};

} // namespace

RecentList::RecentList(QWidget* parent) : QFrame(parent)
{
    setObjectName("recentFrame");
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(1, 1, 1, 1); // 枠の線の内側
    layout->setSpacing(0);

    auto* head = new QWidget;
    head->setObjectName("recentHead");
    auto* headLayout = new QHBoxLayout(head);
    headLayout->setContentsMargins(kEdge, kGap, kEdge, kGap);
    auto* title = new QLabel(tr("最近使ったファイル"));
    title->setObjectName("panelTitle");
    headLayout->addWidget(title);
    headLayout->addStretch();
    headLayout->addWidget(new QLabel(tr("最後に使った日時")));
    layout->addWidget(head);

    m_list = new Rows;
    m_list->setObjectName("recentRows");
    m_list->setAccessibleName(title->text());
    m_list->setItemDelegate(new RowDelegate(m_list));
    m_list->setFrameShape(QFrame::NoFrame);
    m_list->setSelectionMode(QAbstractItemView::NoSelection);
    m_list->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_list->setMouseTracking(true);
    m_list->viewport()->setCursor(Qt::PointingHandCursor);
    m_list->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    layout->addWidget(m_list);
    // 開くと一覧を作り直すので、クリックの処理が終わってから知らせる
    connect(m_list, &QListWidget::itemClicked, this, [this](const QListWidgetItem* item) {
        QMetaObject::invokeMethod(this, [this, path = item->data(PathRole).toString()] { emit chosen(path); }, Qt::QueuedConnection);
    });
}

void RecentList::setFiles(const QList<RecentFile>& files)
{
    m_list->clear();
    const QDateTime now = QDateTime::currentDateTime();
    for (const RecentFile& file : files) {
        auto* item = new QListWidgetItem(QFileInfo(file.path).fileName(), m_list);
        const QString place = placeText(file.path), time = timeText(file.used, now);
        item->setData(PathRole, file.path);
        item->setData(PlaceRole, place);
        item->setData(TimeRole, time);
        item->setData(Qt::AccessibleTextRole, QStringList{item->text(), place, time}.join(u' '));
        item->setToolTip(QDir::toNativeSeparators(file.path));
    }
    m_list->updateGeometry();
    setVisible(!files.isEmpty());
}

QString RecentList::timeText(const QDateTime& used, const QDateTime& now)
{
    if (!used.isValid())
        return tr("記録なし");
    const QString time = used.toString("H:mm");
    const qint64 days = used.date().daysTo(now.date());
    if (days == 0)
        return tr("今日 %1").arg(time);
    if (days == 1)
        return tr("昨日 %1").arg(time);
    const QLocale japanese(QLocale::Japanese, QLocale::Japan);
    return japanese.toString(used.date(), used.date().year() == now.date().year() ? QStringLiteral("M月d日（ddd）") : QStringLiteral("yyyy年M月d日")) + ' ' + time;
}

QString RecentList::placeText(const QString& path)
{
    const QString folder = QFileInfo(path).absolutePath();
    const std::pair<QStandardPaths::StandardLocation, QString> known[] = {{QStandardPaths::DesktopLocation, tr("デスクトップ")},
                                                                         {QStandardPaths::DocumentsLocation, tr("ドキュメント")},
                                                                         {QStandardPaths::DownloadLocation, tr("ダウンロード")},
                                                                         {QStandardPaths::PicturesLocation, tr("ピクチャ")}};
    for (const auto& [location, name] : known) {
        const QString base = QStandardPaths::writableLocation(location);
        if (base.isEmpty() || base == QDir::homePath())
            continue;
        if (folder.compare(base, Qt::CaseInsensitive) == 0)
            return name;
        if (folder.startsWith(base + '/', Qt::CaseInsensitive))
            return QDir::toNativeSeparators(name + folder.mid(base.size()));
    }
    return QDir::toNativeSeparators(folder);
}

} // namespace pagiseal::app
