#include "app/InputEdit.h"

#include "core/stamp/GlyphPath.h"

#include <QApplication>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QTextBlock>

#include <algorithm>
#include <cmath>

namespace pagiseal::app {

using stamp::VerticalLayout;

InputEdit::InputEdit(QWidget* parent) : QPlainTextEdit(parent)
{
    connect(this, &QPlainTextEdit::textChanged, this, &InputEdit::refresh);
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, &InputEdit::refresh);
    connect(this, &QPlainTextEdit::selectionChanged, this, &InputEdit::refresh);
    connect(&m_blink, &QTimer::timeout, this, [this] {
        m_caretShown = !m_caretShown;
        viewport()->update();
    });
}

void InputEdit::setVertical(const std::optional<Vertical>& vertical)
{
    m_vertical = vertical;
    if (vertical) {
        setLineWrapMode(NoWrap);
        if (!m_blink.isActive() && QApplication::cursorFlashTime() > 0)
            m_blink.start(QApplication::cursorFlashTime() / 2);
    } else {
        m_blink.stop();
    }
    viewport()->update();
}

void InputEdit::refresh()
{
    if (!m_vertical)
        return;
    m_caretShown = true;
    if (m_blink.isActive())
        m_blink.start();
    viewport()->update();
    updateMicroFocus(); // 変換の候補を、今のカーソルの近くに出す
}

QString InputEdit::shownText() const
{
    QString text = toPlainText();
    return m_composing.isEmpty() ? text : text.insert(textCursor().position(), m_composing);
}

VerticalLayout InputEdit::arrange() const { return stamp::layoutVertical(shownText(), m_vertical->perColumn, m_vertical->pairDigits); }

QSizeF InputEdit::verticalSize() const
{
    if (!m_vertical)
        return {};
    const QString text = shownText();
    const VerticalLayout layout = text.isEmpty() ? stamp::layoutVertical(placeholderText(), 0, false) : arrange();
    const double frame = 2.0 * frameWidth();
    // 最後の文字の下にも、カーソルを出す場所を空ける
    return {layout.columns * m_vertical->size * m_vertical->pitch + 2 * m_vertical->margin + frame, (layout.rows + 0.6) * m_vertical->size + 2 * m_vertical->margin + frame};
}

QRectF InputEdit::cellRect(int column, int row) const
{
    const double size = m_vertical->size, step = size * m_vertical->pitch;
    return {viewport()->width() - m_vertical->margin - step * (column + 1) + (step - size) / 2, m_vertical->margin + size * row, size, size};
}

std::pair<int, int> InputEdit::caretCell(const VerticalLayout& layout, int index) const
{
    for (const auto& cell : layout.cells)
        if (index < cell.index + cell.length)
            return {cell.column, cell.row};
    if (layout.cells.empty())
        return {0, 0};
    const auto& last = layout.cells.back();
    return last.newline ? std::pair(last.column + 1, 0) : std::pair(last.column, last.row + 1);
}

int InputEdit::indexAt(const VerticalLayout& layout, double column, double row) const
{
    const int wanted = std::clamp(int(std::floor(column)), 0, layout.columns - 1);
    int best = int(shownText().size());
    for (const auto& cell : layout.cells) {
        if (cell.column != wanted)
            continue;
        if (cell.newline || row < cell.row + 0.5)
            return cell.index;
        best = cell.index + cell.length;
    }
    return best;
}

int InputEdit::indexAt(QPointF at) const
{
    const double size = m_vertical->size, step = size * m_vertical->pitch;
    return indexAt(arrange(), (viewport()->width() - m_vertical->margin - at.x()) / step, (at.y() - m_vertical->margin) / size);
}

void InputEdit::placeCaret(const QPoint& at)
{
    if (m_vertical)
        moveTo(indexAt(QPointF(at)), false);
    else
        setTextCursor(cursorForPosition(at));
}

void InputEdit::moveTo(int index, bool select)
{
    QTextCursor cursor = textCursor();
    cursor.setPosition(std::clamp(index, 0, int(toPlainText().size())), select ? QTextCursor::KeepAnchor : QTextCursor::MoveAnchor);
    setTextCursor(cursor);
}

void InputEdit::paintEvent(QPaintEvent* event)
{
    if (!m_vertical) {
        QPlainTextEdit::paintEvent(event);
        return;
    }
    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing);
    painter.fillRect(viewport()->rect(), palette().color(QPalette::Base));
    QFont font = this->font();
    font.setPixelSize(int(stamp::kEm));
    font.setHintingPreference(QFont::PreferNoHinting);
    const QString text = shownText();
    const auto draw = [&](const QString& source, const VerticalLayout& layout, const QColor& color) {
        QPainterPath letters;
        letters.setFillRule(Qt::WindingFill);
        for (const auto& cell : layout.cells)
            if (const QString ch = source.mid(cell.index, cell.length); !cell.newline && !ch.trimmed().isEmpty())
                stamp::addGlyph(letters, ch, font, cellRect(cell.column, cell.row), true);
        painter.fillPath(letters, color);
    };
    if (text.isEmpty())
        draw(placeholderText(), stamp::layoutVertical(placeholderText(), 0, false), palette().color(QPalette::PlaceholderText));
    const VerticalLayout layout = arrange();
    const QTextCursor cursor = textCursor();
    const int composing = int(m_composing.size()), at = cursor.position();
    for (const auto& cell : layout.cells) {
        const QRectF box = cellRect(cell.column, cell.row);
        if (composing > 0) { // 変換中の文字は、右に線を引く
            if (cell.index >= at && cell.index < at + composing)
                painter.fillRect(QRectF(box.right() + 1, box.top(), 1.5, box.height()), palette().color(QPalette::Text));
        } else if (cell.index >= cursor.selectionStart() && cell.index < cursor.selectionEnd()) {
            painter.fillRect(cell.newline ? QRectF(box.left(), box.top(), box.width(), box.height() / 3) : box, QColor(0xB5D0FF));
        }
    }
    draw(text, layout, palette().color(QPalette::Text));
    if (m_caretShown && hasFocus()) {
        const auto [column, row] = caretCell(layout, at + (composing > 0 ? m_composingCursor : 0));
        const QRectF box = cellRect(column, row);
        painter.fillRect(QRectF(box.left(), box.top() - 0.75, box.width(), 1.5), palette().color(QPalette::Text));
    }
}

// 上下で前後の文字、左右で次・前の列へ動く
void InputEdit::keyPressEvent(QKeyEvent* event)
{
    const int key = event->key();
    if (!m_vertical || (key != Qt::Key_Up && key != Qt::Key_Down && key != Qt::Key_Left && key != Qt::Key_Right)) {
        QPlainTextEdit::keyPressEvent(event);
        return;
    }
    const bool select = event->modifiers() & Qt::ShiftModifier;
    if (key == Qt::Key_Up || key == Qt::Key_Down) {
        QTextCursor cursor = textCursor();
        cursor.movePosition(key == Qt::Key_Down ? QTextCursor::NextCharacter : QTextCursor::PreviousCharacter, select ? QTextCursor::KeepAnchor : QTextCursor::MoveAnchor);
        setTextCursor(cursor);
    } else {
        const VerticalLayout layout = arrange();
        const auto [column, row] = caretCell(layout, textCursor().position());
        const int to = column + (key == Qt::Key_Left ? 1 : -1);
        if (to >= 0 && to < layout.columns)
            moveTo(indexAt(layout, to + 0.5, row), select);
    }
    event->accept();
}

void InputEdit::mousePressEvent(QMouseEvent* event)
{
    if (!m_vertical || event->button() != Qt::LeftButton) {
        QPlainTextEdit::mousePressEvent(event);
        return;
    }
    if (!m_composing.isEmpty())
        QGuiApplication::inputMethod()->commit();
    moveTo(indexAt(event->position()), event->modifiers() & Qt::ShiftModifier);
}

void InputEdit::mouseMoveEvent(QMouseEvent* event)
{
    if (!m_vertical)
        QPlainTextEdit::mouseMoveEvent(event);
    else if (event->buttons() & Qt::LeftButton)
        moveTo(indexAt(event->position()), true);
}

void InputEdit::mouseReleaseEvent(QMouseEvent* event)
{
    if (!m_vertical)
        QPlainTextEdit::mouseReleaseEvent(event);
}

void InputEdit::mouseDoubleClickEvent(QMouseEvent* event)
{
    if (!m_vertical) {
        QPlainTextEdit::mouseDoubleClickEvent(event);
        return;
    }
    QTextCursor cursor = textCursor();
    cursor.setPosition(std::min(indexAt(event->position()), int(toPlainText().size())));
    cursor.select(QTextCursor::WordUnderCursor);
    setTextCursor(cursor);
}

void InputEdit::inputMethodEvent(QInputMethodEvent* event)
{
    m_composing = event->preeditString();
    m_composingCursor = int(m_composing.size());
    for (const auto& a : event->attributes())
        if (a.type == QInputMethodEvent::Cursor)
            m_composingCursor = std::clamp(a.start, 0, int(m_composing.size()));
    QPlainTextEdit::inputMethodEvent(event);
    refresh();
    emit composed();
}

void InputEdit::insertFromMimeData(const QMimeData* source)
{
    m_pasted = true; // 文字が変わった知らせより先に決めておく
    QPlainTextEdit::insertFromMimeData(source);
}

void InputEdit::focusInEvent(QFocusEvent* event)
{
    QPlainTextEdit::focusInEvent(event);
    refresh();
}

QVariant InputEdit::inputMethodQuery(Qt::InputMethodQuery query) const
{
    if (m_vertical && (query == Qt::ImCursorRectangle || query == Qt::ImAnchorRectangle)) {
        const int at = query == Qt::ImAnchorRectangle ? textCursor().anchor() : textCursor().position() + (m_composing.isEmpty() ? 0 : m_composingCursor);
        const auto [column, row] = caretCell(arrange(), at);
        return cellRect(column, row).translated(viewport()->pos());
    }
    return QPlainTextEdit::inputMethodQuery(query);
}

} // namespace pagiseal::app
