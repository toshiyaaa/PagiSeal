#include "app/ToolStrip.h"

#include "app/Theme.h"

#include <QAction>
#include <QContextMenuEvent>
#include <QEvent>
#include <QMenu>
#include <QToolButton>

#include <algorithm>
#include <set>

namespace pagiseal::app {

namespace {
constexpr int kGap = 14, kSpace = 3, kMargin = 10;
}

ToolStrip::ToolStrip(QWidget* parent) : QWidget(parent)
{
    setAttribute(Qt::WA_StyledBackground);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_moreMenu = new QMenu(this);
    m_more = new QToolButton(this);
    m_more->setText(tr("ほかの道具"));
    m_more->setIcon(theme::icon("next"));
    m_more->setIconSize({theme::toolIcon(), theme::toolIcon()});
    m_more->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    m_more->setPopupMode(QToolButton::InstantPopup);
    m_more->setMenu(m_moreMenu);
    m_more->setFocusPolicy(Qt::TabFocus);
    m_more->hide();
    m_timer.setSingleShot(true);
    m_timer.setInterval(0);
    connect(&m_timer, &QTimer::timeout, this, &ToolStrip::arrange);
}

ToolStrip::Item ToolStrip::makeButton(QAction* action)
{
    auto* button = new QToolButton(this);
    button->setDefaultAction(action);
    button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    button->setIconSize({theme::toolIcon(), theme::toolIcon()});
    button->setFocusPolicy(Qt::TabFocus); // クリックしても、紙面のキー操作を続けられるようにする
    connect(action, &QAction::changed, &m_timer, qOverload<>(&QTimer::start));
    m_pool.push_back({button, action, action->objectName()});
    return m_pool.back();
}

QToolButton* ToolStrip::addTool(QAction* action)
{
    m_items.push_back(makeButton(action));
    m_own.push_back(action);
    m_defaults << action->objectName();
    m_timer.start();
    return static_cast<QToolButton*>(m_items.back().widget);
}

void ToolStrip::addField(QWidget* widget, const QString& id)
{
    widget->setParent(this);
    m_pool.push_back({widget, nullptr, id});
    m_items.push_back(m_pool.back());
    if (!m_defaults.contains(id))
        m_defaults << id;
    m_timer.start();
}

void ToolStrip::addGap()
{
    m_items.push_back({});
    m_defaults << kGapId;
}

void ToolStrip::setPlan(const QStringList& ids, const std::function<QAction*(const QString&)>& find)
{
    m_items.clear();
    QStringList used;
    for (const QString& id : ids) {
        if (id == kGapId) {
            m_items.push_back({});
            continue;
        }
        if (id.isEmpty() || used.contains(id))
            continue;
        used << id;
        const size_t before = m_items.size();
        for (const Item& i : m_pool)
            if (i.id == id)
                m_items.push_back(i);
        if (m_items.size() == before)
            if (QAction* action = find(id)) // 前の版にあって、今はない道具は飛ばす
                m_items.push_back(makeButton(action));
    }
    for (const Item& i : m_pool)
        if (!used.contains(i.id))
            i.widget->hide();
    arrange();
}

void ToolStrip::refreshSize()
{
    for (const Item& i : m_pool)
        if (i.action)
            static_cast<QToolButton*>(i.widget)->setIconSize({theme::toolIcon(), theme::toolIcon()});
    m_more->setIconSize({theme::toolIcon(), theme::toolIcon()});
    updateGeometry();
    m_timer.start();
}

void ToolStrip::contextMenuEvent(QContextMenuEvent* event)
{
    QString id;
    for (const Item& i : m_items)
        if (i.widget && i.widget->isVisible() && i.widget->geometry().contains(event->pos()))
            id = i.id;
    emit menuRequested(id, event->globalPos());
}

int ToolStrip::buttonHeight() const { return theme::toolIcon() + fontMetrics().height() + 18; }

QSize ToolStrip::sizeHint() const { return {400, buttonHeight() + 8}; }
QSize ToolStrip::minimumSizeHint() const { return {200, buttonHeight() + 8}; }

void ToolStrip::resizeEvent(QResizeEvent*) { arrange(); }

void ToolStrip::changeEvent(QEvent* event)
{
    if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) {
        updateGeometry();
        m_timer.start();
    }
    if (event->type() == QEvent::PaletteChange)
        m_more->setIcon(theme::icon("next"));
    QWidget::changeEvent(event);
}

void ToolStrip::arrange()
{
    const int h = buttonHeight(), least = fontMetrics().horizontalAdvance(u'あ') * 4 + 10;
    const auto shown = [](const Item& i) { return i.widget && (!i.action || i.action->isVisible()); };
    // 標準の幅は余白が広すぎるので、文字の幅から決める
    const auto buttonWidth = [&](const QString& text) { return std::max(least, fontMetrics().horizontalAdvance(text) + 18); };
    const auto widthOf = [&](const Item& i) { return i.action ? buttonWidth(i.action->iconText()) : std::clamp(i.widget->sizeHint().width(), i.widget->minimumWidth(), i.widget->maximumWidth()); };
    const int moreWidth = buttonWidth(m_more->text());

    int total = kMargin * 2;
    for (const Item& i : m_items)
        total += i.widget ? (shown(i) ? widthOf(i) + kSpace : 0) : kGap;
    // 入りきらないときは、めったに使わないもの、後ろのものの順にメニューへ移す
    std::set<const Item*> moved;
    if (total > width()) {
        total += moreWidth + kSpace;
        for (const auto level : {QAction::LowPriority, QAction::NormalPriority, QAction::HighPriority})
            for (auto i = m_items.rbegin(); i != m_items.rend() && total > width(); ++i)
                if (i->action && shown(*i) && !moved.contains(&*i) && i->action->priority() == level) {
                    total -= widthOf(*i) + kSpace;
                    moved.insert(&*i);
                }
    }
    m_moreMenu->clear();
    int x = kMargin;
    bool gap = false;
    for (const Item& i : m_items) {
        if (!i.widget) {
            if (x > kMargin && !gap)
                x += kGap;
            gap = true;
            continue;
        }
        const bool visible = shown(i) && !moved.contains(&i);
        if (visible) {
            const int w = widthOf(i), tall = i.action ? h : std::min(h, i.widget->sizeHint().height());
            i.widget->setGeometry(x, (height() - tall) / 2, w, tall);
            x += w + kSpace;
            gap = false;
        } else if (moved.contains(&i)) {
            m_moreMenu->addAction(i.action);
        }
        i.widget->setVisible(visible);
    }
    m_overflow = int(moved.size());
    m_more->setGeometry(x, (height() - h) / 2, moreWidth, h);
    m_more->setVisible(!moved.empty());
}

} // namespace pagiseal::app
