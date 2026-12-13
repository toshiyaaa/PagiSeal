#include "app/TextFormatBar.h"

#include "app/ColorButton.h"
#include "app/Theme.h"

#include <QButtonGroup>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QToolButton>

namespace pagiseal::app {

namespace {

QToolButton* button(const QString& text, const QString& hint, bool checkable)
{
    auto* b = new QToolButton;
    b->setText(text);
    b->setToolTip(hint);
    b->setAccessibleName(hint);
    b->setCheckable(checkable);
    b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    b->setFocusPolicy(Qt::NoFocus); // 押しても、入力欄から離れない
    b->setIconSize({20, 20});
    return b;
}

} // namespace

WritingSwitch::WritingSwitch(QWidget* parent) : QWidget(parent)
{
    auto* row = new QHBoxLayout(this);
    row->setContentsMargins({});
    row->setSpacing(2);
    m_across = button(tr("横書き"), tr("文字を横に並べる"), true);
    m_down = button(tr("縦書き"), tr("文字を縦に並べ、列は右から左へ進む"), true);
    auto* group = new QButtonGroup(this);
    for (QToolButton* b : {m_across, m_down}) {
        group->addButton(b);
        row->addWidget(b);
        connect(b, &QToolButton::clicked, this, [this] { emit changed(isVertical()); });
    }
    m_across->setChecked(true);
    refreshIcons();
}

bool WritingSwitch::isVertical() const { return m_down->isChecked(); }

void WritingSwitch::setVertical(bool on) { (on ? m_down : m_across)->setChecked(true); }

void WritingSwitch::refreshIcons()
{
    m_across->setIcon(theme::icon("horizontal"));
    m_down->setIcon(theme::icon("vertical"));
}

TextFormatBar::TextFormatBar(QComboBox* font, QWidget* parent) : QFrame(parent), m_font(font)
{
    setObjectName("formatBar");
    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(6, 5, 6, 5);
    row->setSpacing(6);
    m_move = button(tr("動かす"), tr("押したまま引くと、文字の位置を動かせます"), false);
    m_move->setCursor(Qt::SizeAllCursor);
    m_move->installEventFilter(this);
    row->addWidget(m_move);
    m_font->setFixedWidth(190);
    m_font->setAccessibleName(tr("書体"));
    m_font->setToolTip(tr("書体"));
    row->addWidget(m_font);
    m_size = new QDoubleSpinBox;
    m_size->setRange(4, 400);
    m_size->setDecimals(1);
    m_size->setSuffix(" pt");
    m_size->setKeyboardTracking(false);
    m_size->setAccessibleName(tr("文字の大きさ"));
    m_size->setToolTip(tr("文字の大きさ"));
    row->addWidget(m_size);
    m_bold = button(tr("太字"), tr("太字にする"), true);
    row->addWidget(m_bold);
    m_color = new ColorButton(tr("文字の色"));
    m_color->setFocusPolicy(Qt::NoFocus);
    row->addWidget(m_color);
    m_writing = new WritingSwitch;
    row->addWidget(m_writing);
    m_done = button(tr("決定"), tr("入力を終わる（Ctrl+Enter）"), false);
    m_done->setObjectName("done");
    connect(m_done, &QToolButton::clicked, this, &TextFormatBar::finished);
    row->addWidget(m_done);
    refreshIcons();
    hide();
}

void TextFormatBar::setParts(const Parts& parts)
{
    m_move->setVisible(parts.move);
    m_font->setVisible(parts.font);
    m_bold->setVisible(parts.bold);
    m_color->setVisible(parts.color);
}

void TextFormatBar::refreshIcons()
{
    m_move->setIcon(theme::icon("move"));
    m_bold->setIcon(theme::icon("bold"));
    m_writing->refreshIcons();
}

void TextFormatBar::placeNear(const QWidget* view, const QRect& box)
{
    QWidget* window = view->window();
    if (parentWidget() != window)
        setParent(window);
    if (isHidden()) {
        refreshIcons();
        show();
    }
    adjustSize();
    constexpr int kGap = 10;
    const QRect sheet(view->mapTo(window, QPoint()), view->size()), target(view->mapTo(window, box.topLeft()), box.size());
    int y = target.top() - kGap - height();
    if (y < sheet.top())
        y = std::min(target.bottom() + kGap, std::max(sheet.top(), sheet.bottom() - height()));
    const int last = std::max(4, window->width() - width() - 4), left = std::min(sheet.left() + 4, last);
    move(std::clamp(target.center().x() - width() / 2, left, std::clamp(sheet.right() - width() - 4, left, last)), std::min(y, sheet.bottom() - height()));
    raise();
}

bool TextFormatBar::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_move) {
        if (event->type() == QEvent::MouseButtonPress)
            m_grabbed = static_cast<QMouseEvent*>(event)->globalPosition().toPoint();
        if (const auto* mouse = static_cast<QMouseEvent*>(event); event->type() == QEvent::MouseMove && mouse->buttons() & Qt::LeftButton) {
            const QPoint now = mouse->globalPosition().toPoint();
            emit moved(now - std::exchange(m_grabbed, now));
            return true;
        }
    }
    return QFrame::eventFilter(watched, event);
}

} // namespace pagiseal::app
