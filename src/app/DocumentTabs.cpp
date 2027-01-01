#include "app/DocumentTabs.h"

#include <QContextMenuEvent>
#include <QMouseEvent>
#include <QTabBar>
#include <QToolTip>

namespace pagiseal::app {

DocumentTabs::DocumentTabs(QWidget* parent) : QTabWidget(parent)
{
    setDocumentMode(true);
    setTabsClosable(true);
    setMovable(true);
    tabBar()->setObjectName("documentTabs"); // 色味だけ、ほかのタブと少し変える（Theme.cpp）
    tabBar()->installEventFilter(this);
}

// 並べ替えのつもりの動きと間違えないよう、列の上下に十分離れたときだけにする
bool DocumentTabs::isOutside(const QPoint& position) const
{
    const int reach = tabBar()->height() + 10;
    return position.y() < -reach || position.y() > tabBar()->height() + reach || !QRect(-60, -10000, tabBar()->width() + 120, 20000).contains(position);
}

bool DocumentTabs::eventFilter(QObject* watched, QEvent* event)
{
    if (watched != tabBar())
        return QTabWidget::eventFilter(watched, event);
    switch (event->type()) {
    case QEvent::MouseButtonPress: {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        const int index = tabBar()->tabAt(mouse->position().toPoint());
        m_dragged = mouse->button() == Qt::LeftButton && index >= 0 ? widget(index) : nullptr;
        break;
    }
    case QEvent::MouseMove: {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (!m_dragged || !(mouse->buttons() & Qt::LeftButton))
            break;
        if (isOutside(mouse->position().toPoint()))
            QToolTip::showText(mouse->globalPosition().toPoint(), tr("ここで放すと、別のウィンドウに移します"), tabBar());
        else
            QToolTip::hideText();
        break;
    }
    case QEvent::MouseButtonRelease: {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() != Qt::LeftButton || !m_dragged)
            break;
        QWidget* page = m_dragged;
        m_dragged = nullptr;
        QToolTip::hideText();
        if (isOutside(mouse->position().toPoint())) // 列の中の並べ替えを終えてから移す
            QMetaObject::invokeMethod(this, [this, page = QPointer<QWidget>(page), at = mouse->globalPosition().toPoint()] {
                if (page && indexOf(page) >= 0)
                    emit pulledOut(page, at);
            }, Qt::QueuedConnection);
        break;
    }
    case QEvent::ContextMenu: {
        const auto* menu = static_cast<QContextMenuEvent*>(event);
        if (const int index = tabBar()->tabAt(menu->pos()); index >= 0)
            emit menuRequested(index, menu->globalPos());
        return true;
    }
    default: break;
    }
    return QTabWidget::eventFilter(watched, event);
}

} // namespace pagiseal::app
