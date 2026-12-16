#include "app/EditLayer.h"

#include "app/FontCatalog.h"
#include "app/InputEdit.h"
#include "app/PageView.h"
#include "app/Setup.h"
#include "app/TextFormatBar.h"
#include "app/Theme.h"
#include "core/pdf/Links.h"
#include "core/stamp/FieldLook.h"

#include <QApplication>
#include <QInputMethod>
#include <QKeyEvent>
#include <QMenu>
#include <QPainter>
#include <QPlainTextEdit>
#include <QTextBlock>

#include <algorithm>
#include <cmath>

namespace pagiseal::app {

using pdf::Field;
using pdf::FieldType;

namespace {

constexpr double kHandle = 7; // 画素

QRectF rectOf(const fz_rect& r) { return {r.x0, r.y0, double(r.x1 - r.x0), double(r.y1 - r.y0)}; }
fz_rect rectOf(const QRectF& r) { return {float(r.left()), float(r.top()), float(r.right()), float(r.bottom())}; }

QPointF corner(const QRectF& r, int i) { return i == 0 ? r.topLeft() : i == 1 ? r.topRight() : i == 2 ? r.bottomRight() : r.bottomLeft(); }

} // namespace

std::filesystem::path similarFont(bool serif, bool bold)
{
    return fontFolder() / (serif ? (bold ? "BIZUDMincho-Bold.ttf" : "BIZUDMincho-Regular.ttf") : (bold ? "BIZUDGothic-Bold.ttf" : "BIZUDGothic-Regular.ttf"));
}

EditLayer::EditLayer(PageView* view) : QObject(view), m_view(view)
{
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget*, QWidget* now) { focusMoved(now); });
}

void EditLayer::setStyleTools(QWidget* panel, TextFormatBar* bar)
{
    m_panel = panel;
    m_bar = bar;
}

QPlainTextEdit* EditLayer::input() const { return m_input ? m_input->editor : nullptr; }

void EditLayer::setWorker(DocumentWorker* worker)
{
    m_worker = worker;
    worker->setContentWanted(m_mode == EditMode::Content);
}

void EditLayer::setMode(EditMode mode)
{
    if (mode == m_mode)
        return;
    finishInput();
    m_area.reset();
    m_placing.reset();
    select(Kind::None, 0, 0);
    m_hover = {-1, -1};
    m_mode = mode;
    if (m_worker)
        m_worker->setContentWanted(mode == EditMode::Content);
    emit modeChanged();
    emit changed();
}

// 直した結果が見た目を崩していれば、画面に知らせる（裏のスレッドで呼ばれる）
static void tell(DocumentWorker* worker, const pdf::TextEditResult& result)
{
    if (result.overlapsNext || result.outsidePage)
        emit worker->textEdited(result.overlapsNext, result.outsidePage);
}

void EditLayer::askArea(AreaCallback done, bool repeat)
{
    finishInput();
    m_placing.reset();
    m_area = Area{std::move(done), repeat};
    emit changed();
}

void EditLayer::startAddingText(const ContentStyle& style)
{
    finishInput();
    m_area.reset();
    m_placing = style;
    emit changed();
}

// ---- 選択

const std::vector<Field>& EditLayer::fieldsOn(int page) const
{
    static const std::vector<Field> none;
    const auto it = m_pages.constFind(page);
    return it == m_pages.constEnd() ? none : it->fields;
}

const Field* EditLayer::fieldAt(int page, QPointF at) const
{
    const auto& fields = fieldsOn(page);
    for (auto it = fields.rbegin(); it != fields.rend(); ++it)
        if (rectOf(it->area).contains(at))
            return &*it;
    return nullptr;
}

int EditLayer::lineAt(int page, QPointF at) const
{
    const auto it = m_pages.constFind(page);
    if (it == m_pages.constEnd())
        return -1;
    for (size_t i = 0; i < it->lines.size(); ++i)
        if (rectOf(it->lines[i].area).adjusted(-2, -1, 2, 1).contains(at))
            return int(i);
    return -1;
}

int EditLayer::imageAt(int page, QPointF at) const
{
    const auto it = m_pages.constFind(page);
    if (it == m_pages.constEnd())
        return -1;
    for (size_t i = it->images.size(); i-- > 0;)
        if (rectOf(it->images[i].area).contains(at))
            return int(i);
    return -1;
}

const pdf::Link* EditLayer::linkAt(int page, QPointF at) const
{
    const auto it = m_pages.constFind(page);
    if (it != m_pages.constEnd())
        for (const pdf::Link& l : it->links)
            if (rectOf(l.area).contains(at))
                return &l;
    return nullptr;
}

const pdf::TextLine* EditLayer::selectedLine() const
{
    const auto it = m_pages.constFind(m_page);
    return m_kind == Kind::Line && it != m_pages.constEnd() && m_index < int(it->lines.size()) ? &it->lines[size_t(m_index)] : nullptr;
}

const pdf::PageImage* EditLayer::selectedImage() const
{
    const auto it = m_pages.constFind(m_page);
    return m_kind == Kind::Image && it != m_pages.constEnd() && m_index < int(it->images.size()) ? &it->images[size_t(m_index)] : nullptr;
}

const Field* EditLayer::selectedField() const
{
    if (m_kind == Kind::Field)
        for (const Field& f : fieldsOn(m_page))
            if (f.id == m_index)
                return &f;
    return nullptr;
}

QRectF EditLayer::selectedArea() const
{
    if (const Field* f = selectedField())
        return rectOf(f->area);
    if (const pdf::PageImage* i = selectedImage())
        return rectOf(i->area);
    if (const pdf::TextLine* l = selectedLine())
        return m_paragraph ? paragraphArea(m_page, m_index, nullptr) : rectOf(l->area);
    return {};
}

void EditLayer::select(Kind kind, int page, int index)
{
    if (kind == m_kind && (kind == Kind::None || (page == m_page && index == m_index)))
        return;
    m_kind = kind;
    m_page = page;
    m_index = index;
    emit selectionChanged();
    emit changed();
}

QRectF EditLayer::paragraphArea(int page, int index, QString* text) const
{
    const auto& lines = m_pages[page].lines;
    const int block = lines[size_t(index)].block;
    QRectF area;
    QString all;
    for (const pdf::TextLine& l : lines) {
        if (l.block != block)
            continue;
        area = area.isNull() ? rectOf(l.area) : area.united(rectOf(l.area));
        const QString s = QString::fromStdString(l.text).trimmed();
        if (!all.isEmpty() && !s.isEmpty() && all.back().unicode() < 0x80 && s.front().unicode() < 0x80)
            all += u' '; // 英語の行のつなぎ目
        all += s;
    }
    if (text)
        *text = all;
    return area;
}

// ---- 入力

void EditLayer::startInput(Input input, const QString& text)
{
    finishInput();
    auto* editor = new InputEdit(m_view->viewport());
    input.editor = editor;
    input.before = text;
    m_input = std::move(input);
    editor->setPlainText(text);
    editor->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    editor->setVerticalScrollBarPolicy(m_input->multiline ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
    editor->document()->setDocumentMargin(1);
    QPalette colors = editor->palette();
    colors.setColor(QPalette::Base, Qt::white);
    colors.setColor(QPalette::Text, m_input->kind == Kind::Field ? QColor(Qt::black) : m_input->style.color);
    editor->setPalette(colors);
    editor->setAccessibleName(m_input->kind == Kind::Field ? tr("入力欄") : tr("本文の文字"));
    editor->installEventFilter(this);
    connect(editor, &QPlainTextEdit::textChanged, this, &EditLayer::placeInput);
    emit typingChanged();
    placeInput();
    editor->show();
    editor->setFocus();
    if (m_input->kind == Kind::Field)
        editor->selectAll();
    else
        editor->moveCursor(QTextCursor::End);
}

constexpr double kSheetEdge = 20; // 紙の端から空ける長さ（pt）

// 長さ room に入る文字数
static int fits(double room, double size) { return std::max(1, int(room / std::max(1.0, size) + 1e-6)); }

// 書き足す文字の、書き始めから紙の端の手前までの長さ（pt）。折り返せないほど端に近ければ 0
static double roomFor(const ContentStyle& style, QPointF corner, QSizeF sheet)
{
    const double room = (style.vertical ? sheet.height() - corner.y() : sheet.width() - corner.x()) - kSheetEdge;
    return room > style.size * 2 ? room : 0;
}

// 貼り付けた文字の幅が紙の端で縮まないように、書き始めの場所をずらす
void EditLayer::makeRoom()
{
    const ContentStyle& style = m_input->style;
    const QSizeF sheet = m_view->pageSize(m_input->page);
    const QString text = m_input->editor->toPlainText();
    double need = 0;
    if (style.vertical) {
        need = stamp::layoutVertical(text, 0, false).rows * style.size;
    } else {
        QFont font = style.screen;
        font.setPixelSize(100);
        font.setHintingPreference(QFont::PreferNoHinting);
        for (const QString& line : text.split(u'\n'))
            need = std::max(need, QFontMetricsF(font).horizontalAdvance(line) * style.size / 100 + 1);
    }
    const double whole = (style.vertical ? sheet.height() : sheet.width()) - 2 * kSheetEdge;
    const double wanted = need <= whole ? need : whole / 2; // 紙より長い文字は、折り返す
    const double lack = wanted - ((style.vertical ? sheet.height() - m_input->corner.y() : sheet.width() - m_input->corner.x()) - kSheetEdge);
    if (lack <= 0)
        return;
    const QPointF by = style.vertical ? QPointF(0, -lack) : QPointF(-lack, 0);
    m_input->corner += by;
    m_input->area.translate(by);
}

void EditLayer::placeInput()
{
    if (!m_input)
        return;
    if (m_input->kind == Kind::None && m_input->editor->hasPasted())
        makeRoom();
    const double room = m_input->kind == Kind::None ? roomFor(m_input->style, m_input->corner, m_view->pageSize(m_input->page)) : 0;
    const QPointF a = m_view->viewportPoint(m_input->page, m_input->area.topLeft()), b = m_view->viewportPoint(m_input->page, m_input->area.bottomRight());
    QRectF box = QRectF(a, b).normalized();
    const double k = m_view->zoom() * 96.0 / 72.0;
    InputEdit* editor = m_input->editor;
    const bool field = m_input->kind == Kind::Field, down = m_input->style.vertical;
    QFont font = field ? QFont(QStringLiteral("BIZ UDGothic")) : m_input->style.screen;
    font.setHintingPreference(QFont::PreferNoHinting); // 小さい文字でも、紙の上と同じ字間にする
    const double size = std::clamp(m_input->fontSize * k, 9.0, 400.0);
    font.setPixelSize(int(std::lround(size)));
    editor->setFont(font);
    const QSize view = m_view->viewport()->size();
    if (down) {
        const double frame = editor->frameWidth(), step = size * m_input->pitch;
        int perColumn = 0;
        if (field && m_input->multiline)
            perColumn = fits(box.height() - 2 * stamp::kTextPadding * k, size);
        else if (m_input->kind == Kind::Line && m_input->paragraph)
            perColumn = fits(m_input->wasVertical ? box.height() + size * 0.2 : (m_view->pageSize(m_input->page).height() - m_input->corner.y() - 20) * k, size);
        else if (room > 0)
            perColumn = fits(room * k, size);
        const double margin = field ? stamp::kTextPadding * k : 1;
        editor->setVertical(InputEdit::Vertical{size, m_input->pitch, margin, perColumn, field});
        const QSizeF need = editor->verticalSize().expandedTo({0, size * 4});
        if (field) {
            const double right = box.right() + frame, top = box.top() - frame;
            box.setSize(need.expandedTo(box.size() + QSizeF(2 * frame, 2 * frame)));
            box.moveTopRight({right, top});
        } else {
            const QPointF first = m_view->viewportPoint(m_input->page, m_input->corner);
            box = {QPointF(first.x() + (size + step) / 2 + margin + frame - need.width(), first.y() - margin - frame), need};
        }
    } else {
        editor->setVertical({});
        editor->setLineWrapMode(m_input->multiline && m_input->kind != Kind::None ? QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap);
        if (m_input->wasVertical && !field) { // 縦の列を横書きにするので、元の大きさは使わない
            const QPointF first = m_view->viewportPoint(m_input->page, m_input->corner);
            box = {first, QSizeF(m_input->paragraph ? std::max(120.0, (m_view->pageSize(m_input->page).width() - m_input->corner.x() - 20) * k) : 60.0, size * 1.4)};
        }
        const QFontMetricsF metrics(font);
        double widest = 0;
        for (const QString& line : editor->toPlainText().split(u'\n'))
            widest = std::max(widest, metrics.horizontalAdvance(line));
        if (!m_input->composing.isEmpty()) // 変換中の文字も、欄からはみ出さないようにする
            widest = std::max(widest, metrics.horizontalAdvance(editor->textCursor().block().text() + m_input->composing));
        const bool folded = room > 0 && widest > room * k; // 紙の端で折り返す
        if (folded) {
            editor->setLineWrapMode(QPlainTextEdit::WidgetWidth);
            box.setWidth(std::min(room * k + 8, std::max(80.0, double(view.width()) - 20)));
        } else if (!m_input->multiline || m_input->kind == Kind::None)
            box.setWidth(std::clamp(widest + font.pixelSize() * 2, std::max(60.0, box.width()), std::max(80.0, double(view.width()) - 20)));
        else
            box.setWidth(std::max(60.0, box.width() + 10));
        const qsizetype rows = folded ? stamp::breakText(editor->shownText(), font, font.pixelSize(), box.width() - 8, false).size()
                             : m_input->kind == Kind::None ? editor->blockCount() : 1;
        box.setHeight(std::max(box.height(), metrics.lineSpacing() * double(rows) + 8));
        if (m_input->kind == Kind::Line && m_input->paragraph)
            box.setHeight(std::max(box.height() * 1.15, editor->document()->size().height() * metrics.lineSpacing() + 10));
        box.adjust(-2, -2, 2, 2);
    }
    box.moveLeft(std::clamp(box.left(), 0.0, std::max(0.0, view.width() - box.width())));
    box.moveTop(std::clamp(box.top(), -box.height() + 20, std::max(0.0, double(view.height()) - 20)));
    editor->setGeometry(box.toAlignedRect());
    if (m_bar)
        m_bar->placeNear(m_view->viewport(), editor->geometry());
}

void EditLayer::moveInput(QPoint delta)
{
    if (!m_input || m_input->kind == Kind::Field)
        return;
    const QPointF by = m_view->pageDelta(m_input->page, delta);
    m_input->corner += by;
    m_input->area.translate(by);
    m_input->moved = true;
    placeInput();
}

// corner は、最初の文字の左上。pitch は、縦書きの列の間隔
static std::vector<pdf::TextPiece> piecesOf(const ContentStyle& style, QPointF corner, const QStringList& lines, double pitch)
{
    std::vector<pdf::TextPiece> pieces;
    double x = corner.x(), y = corner.y();
    for (const QString& line : lines) {
        if (!line.trimmed().isEmpty())
            pieces.push_back({line.toStdString(), {float(x), float(style.vertical ? y : y + style.size * 0.88)}, float(style.size), 0, 0, style.color.rgb() & 0xFFFFFF, style.vertical});
        if (style.vertical)
            x -= style.size * pitch; // 縦書きは、左の列へ進む
        else
            y += style.size * 1.4;
    }
    return pieces;
}

void EditLayer::finishInput()
{
    if (m_input && !m_input->composing.isEmpty())
        QGuiApplication::inputMethod()->commit(); // 変換の途中でほかの場所を押しても、打った文字をなくさない
    if (!m_input)
        return;
    const Input input = *std::exchange(m_input, std::nullopt);
    const QString text = input.editor->toPlainText();
    input.editor->removeEventFilter(this);
    const QWidget* focus = QApplication::focusWidget();
    if (input.editor->hasFocus() || (m_bar && focus && m_bar->isAncestorOf(focus)))
        m_view->setFocus();
    if (m_bar)
        m_bar->hide();
    input.editor->hide();
    input.editor->deleteLater();
    emit typingChanged();
    const bool turned = input.style.vertical != input.wasVertical;
    if (!m_worker || (text == input.before && (input.kind == Kind::None || (!input.styled && !input.moved && !turned))))
        return;
    if (input.kind == Kind::Field) {
        m_worker->edit([page = input.page, id = input.index, value = text.toStdString(), restyled = input.styled || turned, written = text != input.before,
                        size = input.change.size, down = input.style.vertical](pdf::Document& d) {
            if (restyled)
                pdf::setFieldStyle(d, page, id, float(size), down, stamp::paintField);
            if (written && !pdf::setFieldValue(d, page, id, value, stamp::paintField))
                throw std::runtime_error(tr("この欄の決まりに合わない値です").toStdString());
        });
    } else if (input.kind == Kind::Line) {
        if (input.moved || turned)
            rewriteLine(input, text);
        else
            commitLine(input, text);
    } else if (!text.trimmed().isEmpty()) {
        // 紙の外に出る文字は、端で折り返す
        const double room = roomFor(input.style, input.corner, m_view->pageSize(input.page));
        const QStringList lines = room > 0 ? stamp::breakText(text, input.style.screen, input.style.size, room, input.style.vertical) : text.split(u'\n');
        m_worker->edit([page = input.page, pieces = piecesOf(input.style, input.corner, lines, input.pitch), font = input.style.font](pdf::Document& d) {
            pdf::addText(d, {{page, pieces}}, font, false);
        });
    }
}

// 向きや場所を変えた行は、元の文字を消して、新しい場所に書き直す
void EditLayer::rewriteLine(const Input& input, const QString& text)
{
    const pdf::TextLine line = m_pages[input.page].lines[size_t(input.index)];
    ContentStyle style = input.style;
    if (style.font.empty())
        style.font = substituteFont(line.font, line.serif, line.bold).file;
    style.size = input.fontSize;
    QStringList lines = text.split(u'\n');
    if (input.paragraph) { // 段落は、元の長さか、紙の端で折り返す
        const QSizeF sheet = m_view->pageSize(input.page);
        const double whole = (style.vertical ? sheet.height() - input.corner.y() : sheet.width() - input.corner.x()) - 20;
        const double room = style.vertical != input.wasVertical ? whole : (style.vertical ? input.area.height() : input.area.width()) + style.size * 0.2;
        lines = stamp::breakText(text, style.screen, style.size, std::max(style.size, room), style.vertical);
    }
    pdf::TextEditOptions options;
    options.line = input.index;
    options.paragraph = input.paragraph;
    options.fallbackFont = style.font;
    const QString before = QString::fromStdString(line.text).trimmed();
    m_worker->edit([page = input.page, options, find = input.paragraph ? std::string() : before.toStdString(), font = style.font,
                    pieces = piecesOf(style, input.corner, lines, input.pitch)](pdf::Document& d) {
        pdf::replaceText(d, page, find, {}, options);
        if (!pieces.empty())
            pdf::addText(d, {{page, pieces}}, font, false);
    });
    select(Kind::None, 0, 0);
}

// 変わったところだけを書き換える。同じ行のほかの文字の位置を、できるだけ保つため
void EditLayer::commitLine(const Input& input, const QString& text)
{
    const pdf::TextLine& line = m_pages[input.page].lines[size_t(input.index)];
    pdf::TextEditOptions options;
    options.line = input.index;
    options.fallbackFont = substituteFont(line.font, line.serif, line.bold).file;
    if (input.styled) {
        options.font = input.change.font;
        options.size = float(input.change.size);
        if (input.change.color)
            options.color = input.change.color->rgb() & 0xFFFFFF;
        if (input.change.spacing)
            options.spacing = float(*input.change.spacing);
        options.pitch = float(input.change.pitch);
        options.align = input.change.align;
    }
    if (input.styled && !input.paragraph) { // 書式を変えたときは、行のすべてを書き換える
        const std::string from = QString::fromStdString(line.text).trimmed().toStdString(), to = QString(text).remove(u'\n').trimmed().toStdString();
        m_worker->edit([w = m_worker.data(), page = input.page, from, to, options](pdf::Document& d) { tell(w, pdf::replaceText(d, page, from, to, options)); });
        return;
    }
    if (input.paragraph) {
        options.paragraph = true;
        m_worker->edit([w = m_worker.data(), page = input.page, s = text.toStdString(), options](pdf::Document& d) { tell(w, pdf::replaceText(d, page, {}, s, options)); });
        return;
    }
    const std::u32string before = input.before.toStdU32String(), after = QString(text).remove(u'\n').toStdU32String();
    size_t head = 0, tail = 0;
    while (head < before.size() && head < after.size() && before[head] == after[head])
        ++head;
    while (tail < before.size() - head && tail < after.size() - head && before[before.size() - 1 - tail] == after[after.size() - 1 - tail])
        ++tail;
    // 足すだけのときは、隣の文字も一緒に書き換える。空白は実際の文字ではないことがあるので、空白でない文字まで広げる
    const auto blank = [&](size_t i) { return before[i] == U' '; };
    while (head > 0 && (head + tail == before.size() || blank(head)))
        --head;
    while (tail > 0 && (head + tail == before.size() || blank(head)))
        --tail;
    const std::u32string from = before.substr(head, before.size() - head - tail), to = after.substr(head, after.size() - head - tail);
    if (from.empty())
        return;
    for (size_t at = before.find(from); at < head; at = before.find(from, at + 1))
        ++options.occurrence;
    m_worker->edit([w = m_worker.data(), page = input.page, a = QString::fromStdU32String(from).toStdString(), b = QString::fromStdU32String(to).toStdString(), options](pdf::Document& d) {
        tell(w, pdf::replaceText(d, page, a, b, options));
    });
}

double EditLayer::selectedPitch() const
{
    const pdf::TextLine* line = selectedLine();
    if (!line || line->size <= 0)
        return 0;
    for (const pdf::TextLine& other : m_pages[m_page].lines) {
        const double step = std::abs(other.area.y1 - line->area.y1);
        if (other.block == line->block && step > line->size * 0.5 && step < line->size * 4)
            return step / line->size;
    }
    return 0;
}

void EditLayer::setVerticalText(bool on)
{
    if (m_input) {
        if (m_input->style.vertical == on)
            return;
        m_input->style.vertical = on;
        placeInput();
        emit typingChanged();
    } else if (m_placing) {
        m_placing->vertical = on;
    } else if (const pdf::TextLine* line = selectedLine(); line && m_worker && line->vertical != on) {
        Input input = inputFor(m_page, m_index);
        input.style.vertical = on;
        rewriteLine(input, input.before);
    }
}

void EditLayer::restyle(const LineStyle& style)
{
    if (m_input || m_placing) {
        ContentStyle& now = m_input ? m_input->style : *m_placing;
        if (!style.font.empty()) {
            now.font = style.font;
            now.screen = style.screen;
        }
        if (style.size > 0)
            now.size = style.size;
        if (style.color)
            now.color = *style.color;
        if (!m_input)
            return;
        LineStyle& change = m_input->change;
        if (!style.font.empty())
            change.font = style.font;
        if (style.size > 0)
            change.size = m_input->fontSize = style.size;
        if (style.color)
            change.color = style.color;
        if (style.spacing)
            change.spacing = style.spacing;
        if (style.pitch > 0)
            change.pitch = style.pitch;
        if (style.align != pdf::TextEditOptions::Align::Keep)
            change.align = style.align;
        m_input->styled = true;
        if (m_input->kind != Kind::Field) {
            QPalette colors = m_input->editor->palette();
            colors.setColor(QPalette::Text, now.color);
            m_input->editor->setPalette(colors);
        }
        placeInput();
        return;
    }
    const pdf::TextLine* line = selectedLine();
    if (!line || !m_worker)
        return;
    pdf::TextEditOptions options;
    options.line = m_index;
    options.fallbackFont = substituteFont(line->font, line->serif, line->bold).file;
    options.font = style.font;
    options.size = float(style.size);
    if (style.color)
        options.color = style.color->rgb() & 0xFFFFFF;
    if (style.spacing)
        options.spacing = float(*style.spacing);
    else if (m_paragraph && line->spacing != 0)
        options.spacing = line->spacing;
    options.pitch = float(style.pitch);
    options.align = style.align;
    QString text = QString::fromStdString(line->text).trimmed();
    options.paragraph = m_paragraph;
    if (m_paragraph)
        paragraphArea(m_page, m_index, &text);
    m_worker->edit([w = m_worker.data(), page = m_page, s = text.toStdString(), options](pdf::Document& d) { tell(w, pdf::replaceText(d, page, options.paragraph ? std::string() : s, s, options)); });
}

void EditLayer::changeImage(const pdf::ImageChange& change)
{
    if (const pdf::PageImage* image = selectedImage(); image && m_worker)
        m_worker->edit([page = m_page, index = image->index, change](pdf::Document& d) { pdf::changeImage(d, page, index, change); });
}

EditLayer::Input EditLayer::inputFor(int page, int index) const
{
    const auto& lines = m_pages[page].lines; // const の [] は写しを返すので、行だけを参照しない
    const pdf::TextLine& line = lines[size_t(index)];
    Input input;
    input.page = page;
    input.kind = Kind::Line;
    input.index = index;
    input.paragraph = input.multiline = m_paragraph;
    input.fontSize = line.size;
    input.style.color = QColor(QRgb(0xFF000000u | line.color));
    input.style.screen = substituteFont(line.font, line.serif, line.bold).screen;
    input.style.vertical = input.wasVertical = line.vertical;
    input.before = QString::fromStdString(line.text);
    input.area = rectOf(line.area);
    QRectF first = input.area;
    if (m_paragraph) {
        input.area = paragraphArea(page, index, &input.before);
        for (const pdf::TextLine& l : lines)
            if (l.block == line.block) {
                first = rectOf(l.area);
                break;
            }
    }
    // 文字の範囲には上下・左右の余りがあるので、中央から求める
    input.corner = line.vertical ? QPointF(first.center().x() - line.size / 2, first.top()) : QPointF(first.left(), first.center().y() - line.size / 2);
    return input;
}

void EditLayer::startLine(int page, int index, std::optional<QPointF> at)
{
    Input input = inputFor(page, index);
    const QString text = input.before;
    startInput(std::move(input), text);
    if (at && m_input)
        m_input->editor->placeCaret(m_input->editor->viewport()->mapFrom(m_view->viewport(), m_view->viewportPoint(page, *at).toPoint()));
}

void EditLayer::startField(int page, const Field& f)
{
    if (f.type == FieldType::Signature) {
        emit signatureChosen(page, f);
        return;
    }
    if (f.readOnly || !m_worker || f.type == FieldType::Button)
        return;
    const auto setValue = [this, page, id = f.id](const std::string& value) {
        m_worker->edit([page, id, value](pdf::Document& d) { pdf::setFieldValue(d, page, id, value, stamp::paintField); });
    };
    const auto openMenu = [&] {
        QMenu menu(m_view);
        const QStringList chosen = QString::fromStdString(f.value).split(u'\n', Qt::SkipEmptyParts);
        for (const auto& [value, label] : f.options) {
            QString shown = QString::fromStdString(label);
            QAction* a = menu.addAction(shown.replace(u'&', "&&"));
            a->setData(QString::fromStdString(value));
            a->setCheckable(true);
            a->setChecked(chosen.contains(QString::fromStdString(value)));
        }
        if (QAction* picked = menu.exec(m_view->viewport()->mapToGlobal(m_view->viewportPoint(page, {f.area.x0, f.area.y1}).toPoint()))) {
            QStringList values = chosen;
            const QString value = picked->data().toString();
            if (!f.multiSelect)
                values = {value};
            else if (!values.removeOne(value))
                values << value;
            setValue(values.join(u'\n').toStdString());
        }
    };
    switch (f.type) {
    case FieldType::Check:
    case FieldType::Radio: m_worker->edit([page, id = f.id](pdf::Document& d) { pdf::toggleField(d, page, id); }); return;
    case FieldType::List: openMenu(); return;
    case FieldType::Combo:
        if (!f.editable) {
            openMenu();
            return;
        }
        break;
    default: break;
    }
    Input input;
    input.page = page;
    input.kind = Kind::Field;
    input.index = f.id;
    input.multiline = f.multiline;
    input.area = rectOf(f.area);
    input.style.vertical = input.wasVertical = f.vertical;
    input.pitch = stamp::kLineHeight;
    input.change.size = f.fontSize; // 0 なら欄に合わせる
    input.fontSize = f.fontSize > 0 ? double(f.fontSize) : f.multiline ? 12 : std::clamp((f.vertical ? input.area.width() : input.area.height()) * 0.65, 6.0, 24.0);
    startInput(std::move(input), QString::fromStdString(f.value));
}

// Tab で次の欄へ移る
void EditLayer::stepField(int page, int id, int direction)
{
    finishInput();
    const auto usable = [](const Field& f) { return !f.readOnly && (f.type == FieldType::Text || (f.type == FieldType::Combo && f.editable)); };
    const int count = m_view->pageCount();
    for (int p = page, tries = 0; tries < count && p >= 0 && p < count; p += direction, ++tries) {
        const auto& fields = fieldsOn(p);
        int at = direction > 0 ? -1 : int(fields.size());
        if (p == page)
            for (size_t i = 0; i < fields.size(); ++i)
                if (fields[i].id == id)
                    at = int(i);
        for (at += direction; at >= 0 && at < int(fields.size()); at += direction)
            if (usable(fields[size_t(at)])) {
                const Field f = fields[size_t(at)];
                const QRect shown(m_view->viewportPoint(p, {f.area.x0, f.area.y0}).toPoint(), QSize(10, 10));
                if (!m_view->viewport()->rect().adjusted(0, 20, 0, -40).contains(shown))
                    m_view->goToPage(p, std::max(0.1f, f.area.y0 - 100));
                startField(p, f);
                return;
            }
        if (!m_pages.contains(p + direction))
            return; // 次のページは、まだ読み込んでいない
    }
}

bool EditLayer::eventFilter(QObject* watched, QEvent* event)
{
    if (!m_input || watched != m_input->editor)
        return QObject::eventFilter(watched, event);
    if (event->type() == QEvent::KeyPress) {
        const auto* key = static_cast<QKeyEvent*>(event);
        const bool enter = key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter;
        if (key->key() == Qt::Key_Escape) {
            m_input->editor->setPlainText(m_input->before); // 取り消す
            finishInput();
            return true;
        }
        if (enter && (key->modifiers() & Qt::ControlModifier || (!(key->modifiers() & Qt::ShiftModifier) && m_input->kind != Kind::None && !m_input->multiline))) {
            finishInput();
            return true;
        }
        if (enter && m_input->kind == Kind::Line && !m_input->multiline)
            return true;
        if ((key->key() == Qt::Key_Tab || key->key() == Qt::Key_Backtab) && m_input->kind == Kind::Field) {
            stepField(m_input->page, m_input->index, key->key() == Qt::Key_Tab ? 1 : -1);
            return true;
        }
    } else if (event->type() == QEvent::InputMethod) {
        m_input->composing = static_cast<QInputMethodEvent*>(event)->preeditString();
        placeInput();
    }
    return QObject::eventFilter(watched, event);
}

// 入力欄・書式の道具・右の欄から離れたら、入力を終わる。変換の候補・メニュー・ほかのウィンドウでは終わらせない
void EditLayer::focusMoved(QWidget* now)
{
    const auto kept = [this](const QWidget* w) { return w == m_input->editor || (m_bar && m_bar->isAncestorOf(w)) || (m_panel && m_panel->isAncestorOf(w)); };
    if (!m_input || !now || now->window() != m_view->window() || kept(now))
        return;
    QMetaObject::invokeMethod(this, [this, kept, editor = QPointer<QWidget>(m_input->editor)] {
        const QWidget* focus = QApplication::focusWidget();
        if (m_input && m_input->editor == editor && !(focus && kept(focus)))
            finishInput();
    }, Qt::QueuedConnection);
}

// ---- マウスとキー

bool EditLayer::press(int page, QPointF at, double scale)
{
    finishInput(); // 入力欄の外を押した
    m_dragPage = page;
    m_start = at;
    m_dragArea = {};
    if (m_area) {
        m_drag = Drag::Area;
        return true;
    }
    if (m_placing) {
        // もとの文字の上なら、新しい欄を重ねずに、その行の押した所へ足す
        if (const int line = lineAt(page, at); line >= 0) {
            m_placing.reset();
            select(Kind::Line, page, line);
            startLine(page, line, at);
            return true;
        }
        Input input;
        input.page = page;
        input.style = *std::exchange(m_placing, std::nullopt);
        input.fontSize = input.style.size;
        input.multiline = true;
        input.corner = {at.x(), at.y() - input.style.size / 2};
        input.area = {input.corner, QSizeF(100, input.style.size * 1.4)};
        startInput(std::move(input), {});
        return true;
    }
    if (m_mode == EditMode::View) {
        const Field* f = fieldAt(page, at);
        if (!f)
            return false;
        startField(page, Field(*f));
        return true;
    }
    // 選んでいるものの角をつかむ
    const double reach = (kHandle + 3) / scale;
    if (m_kind == Kind::Image || m_kind == Kind::Field)
        if (const QRectF area = selectedArea(); m_page == page && !area.isEmpty())
            for (int i = 0; i < 4; ++i)
                if (QLineF(corner(area, i), at).length() < reach) {
                    m_corner = i;
                    m_startArea = m_dragArea = area;
                    m_drag = Drag::Resize;
                    return true;
                }
    if (m_mode == EditMode::Form) {
        const Field* f = fieldAt(page, at);
        f ? select(Kind::Field, page, f->id) : select(Kind::None, 0, 0);
    } else if (const int line = lineAt(page, at); line >= 0) {
        // 1 回目のクリックで選び、もう 1 回で直す
        const bool again = m_kind == Kind::Line && m_page == page && m_index == line;
        select(Kind::Line, page, line);
        if (again)
            startLine(page, line, at);
        return true;
    } else if (const int image = imageAt(page, at); image >= 0) {
        select(Kind::Image, page, image);
    } else {
        select(Kind::None, 0, 0);
    }
    if (m_kind == Kind::Image || m_kind == Kind::Field) {
        m_startArea = selectedArea();
        m_drag = Drag::Move;
    }
    return true;
}

void EditLayer::drag(QPointF at, Qt::KeyboardModifiers modifiers)
{
    if (m_drag == Drag::Area) {
        m_dragArea = QRectF(m_start, at).normalized();
    } else if (m_drag == Drag::Move) {
        QPointF d = at - m_start;
        if (modifiers & Qt::ShiftModifier)
            std::abs(d.x()) > std::abs(d.y()) ? d.setY(0) : d.setX(0);
        if (m_dragArea.isNull() && d.manhattanLength() < 2)
            return;
        m_dragArea = m_startArea.translated(d);
    } else if (m_drag == Drag::Resize) {
        const QPointF fixed = corner(m_startArea, (m_corner + 2) % 4);
        const double sx = m_corner == 0 || m_corner == 3 ? -1 : 1, sy = m_corner < 2 ? -1 : 1;
        double w = std::max(5.0, (at.x() - fixed.x()) * sx), h = std::max(5.0, (at.y() - fixed.y()) * sy);
        // 画像は縦横の比を保つ（Shift で自由に変えられる）
        if ((m_kind == Kind::Image) != bool(modifiers & Qt::ShiftModifier)) {
            const double k = std::max(w / m_startArea.width(), h / m_startArea.height());
            w = m_startArea.width() * k, h = m_startArea.height() * k;
        }
        m_dragArea = QRectF(fixed, fixed + QPointF(w * sx, h * sy)).normalized();
    }
    emit changed();
}

void EditLayer::release()
{
    const Drag drag = std::exchange(m_drag, Drag::None);
    const QRectF area = std::exchange(m_dragArea, {});
    if (drag == Drag::Area && m_area) {
        const AreaCallback done = m_area->done; // done の中で m_area が変わることがある
        if (!m_area->repeat)
            m_area.reset();
        const QSizeF page = m_view->pageSize(m_dragPage);
        done(m_dragPage, area.isEmpty() ? QRectF(m_start, QSizeF(0, 0)) : area.intersected(QRectF({0, 0}, page)));
    } else if (!area.isEmpty() && area != m_startArea && m_worker) {
        if (const Field* f = selectedField()) {
            Field moved = *f;
            moved.area = rectOf(area);
            m_worker->edit([page = m_page, moved](pdf::Document& d) { pdf::updateField(d, page, moved, stamp::paintField); });
        } else if (const pdf::PageImage* image = selectedImage()) {
            pdf::ImageChange change;
            fz_matrix m = fz_concat(image->matrix, fz_translate(float(-m_startArea.left()), float(-m_startArea.top())));
            m = fz_concat(m, fz_scale(float(area.width() / m_startArea.width()), float(area.height() / m_startArea.height())));
            change.matrix = fz_concat(m, fz_translate(float(area.left()), float(area.top())));
            changeImage(change);
        }
    }
    emit changed();
}

bool EditLayer::doubleClick(int page, QPointF at)
{
    if (m_mode == EditMode::View)
        return fieldAt(page, at) != nullptr;
    if (m_mode == EditMode::Form) {
        if (const Field* f = fieldAt(page, at))
            emit fieldEditRequested(page, *f);
    } else if (const int line = lineAt(page, at); line >= 0 && !m_input) {
        select(Kind::Line, page, line);
        startLine(page, line);
    }
    return true;
}

bool EditLayer::keyPress(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Escape)
        return cancel();
    if (m_mode == EditMode::View)
        return false;
    const bool remove = event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace;
    const double step = event->modifiers() & Qt::ShiftModifier ? 10 : 1;
    QPointF d;
    switch (event->key()) {
    case Qt::Key_Left: d = {-step, 0}; break;
    case Qt::Key_Right: d = {step, 0}; break;
    case Qt::Key_Up: d = {0, -step}; break;
    case Qt::Key_Down: d = {0, step}; break;
    default: break;
    }
    if (const Field* f = selectedField(); f && m_worker) {
        if (remove) {
            const int page = m_page, id = f->id;
            select(Kind::None, 0, 0);
            m_worker->edit([page, id](pdf::Document& doc) { pdf::deleteField(doc, page, id); });
            return true;
        }
        if (!d.isNull()) {
            Field moved = *f;
            moved.area = fz_translate_rect(moved.area, float(d.x()), float(d.y()));
            m_worker->edit([page = m_page, moved](pdf::Document& doc) { pdf::updateField(doc, page, moved, stamp::paintField); });
            return true;
        }
        if (event->key() == Qt::Key_Return) {
            emit fieldEditRequested(m_page, *f);
            return true;
        }
    } else if (const pdf::PageImage* image = selectedImage()) {
        pdf::ImageChange change;
        change.remove = remove;
        if (!d.isNull())
            change.matrix = fz_concat(image->matrix, fz_translate(float(d.x()), float(d.y())));
        if (remove || change.matrix) {
            changeImage(change);
            if (remove)
                select(Kind::None, 0, 0);
            return true;
        }
    } else if (const pdf::TextLine* line = selectedLine(); line && m_worker) {
        if (remove) {
            pdf::TextEditOptions options;
            options.line = m_index;
            const std::string text = QString::fromStdString(line->text).trimmed().toStdString();
            m_worker->edit([page = m_page, text, options](pdf::Document& doc) { pdf::replaceText(doc, page, text, {}, options); });
            select(Kind::None, 0, 0);
            return true;
        }
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_F2) {
            startLine(m_page, m_index);
            return true;
        }
    }
    return false;
}

bool EditLayer::cancel()
{
    if (m_drag != Drag::None) {
        m_drag = Drag::None;
        m_dragArea = {};
        emit changed();
        return true;
    }
    if (m_area || m_placing) {
        m_area.reset();
        m_placing.reset();
        emit changed();
        return true;
    }
    if (m_kind != Kind::None) {
        select(Kind::None, 0, 0);
        return true;
    }
    if (m_mode != EditMode::View) {
        setMode(EditMode::View);
        return true;
    }
    return false;
}

void EditLayer::hover(int page, QPointF at)
{
    const std::pair now = m_mode == EditMode::Content ? std::pair{page, lineAt(page, at)} : std::pair{-1, -1};
    if (now == m_hover)
        return;
    m_hover = now;
    emit changed();
}

std::optional<Qt::CursorShape> EditLayer::cursorAt(int page, QPointF at, double scale) const
{
    if (m_area)
        return Qt::CrossCursor;
    if (m_placing)
        return Qt::IBeamCursor;
    if (m_mode == EditMode::View) {
        const Field* f = fieldAt(page, at);
        if (!f)
            return std::nullopt;
        return f->type == FieldType::Text && !f->readOnly ? Qt::IBeamCursor : Qt::PointingHandCursor;
    }
    if ((m_kind == Kind::Image || m_kind == Kind::Field) && m_page == page) {
        const QRectF area = selectedArea();
        for (int i = 0; i < 4; ++i)
            if (QLineF(corner(area, i), at).length() < (kHandle + 3) / scale)
                return i % 2 ? Qt::SizeBDiagCursor : Qt::SizeFDiagCursor;
    }
    if (m_mode == EditMode::Form)
        return fieldAt(page, at) ? Qt::SizeAllCursor : Qt::ArrowCursor;
    return lineAt(page, at) >= 0 ? Qt::IBeamCursor : imageAt(page, at) >= 0 ? Qt::SizeAllCursor : Qt::ArrowCursor;
}

QString EditLayer::toolTipAt(int page, QPointF at) const
{
    const Field* f = fieldAt(page, at);
    return f && m_mode != EditMode::Content ? QString::fromStdString(f->label.empty() ? f->name : f->label).toHtmlEscaped() : QString();
}

bool EditLayer::fillMenu(QMenu& menu, int page, QPointF at)
{
    if (m_mode == EditMode::View)
        return false;
    if (m_mode == EditMode::Form) {
        if (const Field* f = fieldAt(page, at)) {
            select(Kind::Field, page, f->id);
            menu.addAction(tr("欄の設定…"), this, [this, page, f = *f] { emit fieldEditRequested(page, f); });
            menu.addAction(tr("複製"), this, [this, page, f = *f] {
                Field copy = f;
                copy.area = fz_translate_rect(f.area, 0, f.area.y1 - f.area.y0 + 6);
                copy.value.clear();
                copy.checked = false;
                m_worker->edit([page, copy](pdf::Document& d) { pdf::addField(d, page, copy, stamp::paintField); });
            });
            menu.addAction(tr("削除"), this, [this, page, id = f->id] { m_worker->edit([page, id](pdf::Document& d) { pdf::deleteField(d, page, id); }); });
        }
    } else {
        fillContentMenu(menu, page, at);
        if (const pdf::Link* link = linkAt(page, at)) {
            menu.addSeparator();
            menu.addAction(tr("リンクを直す…"), this, [this, page, l = *link] { emit linkEditRequested(page, l); });
            menu.addAction(tr("リンクを削除"), this, [this, page, index = link->index] {
                m_worker->edit([page, index](pdf::Document& d) { pdf::deleteLink(d, page, index); });
            });
        }
    }
    return true;
}

void EditLayer::fillContentMenu(QMenu& menu, int page, QPointF at)
{
    if (const int line = lineAt(page, at); line >= 0) {
        select(Kind::Line, page, line);
        menu.addAction(m_paragraph ? tr("この段落を直す") : tr("この行を直す"), this, [=, this] { startLine(page, line); });
        menu.addAction(tr("この行を消す"), this, [this] {
            QKeyEvent key(QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier);
            keyPress(&key);
        });
    } else if (const int image = imageAt(page, at); image >= 0) {
        select(Kind::Image, page, image);
        const auto turn = [this](float degrees) {
            const pdf::PageImage* i = selectedImage();
            if (!i)
                return;
            const fz_point c{(i->area.x0 + i->area.x1) / 2, (i->area.y0 + i->area.y1) / 2};
            pdf::ImageChange change;
            change.matrix = fz_concat(fz_concat(fz_concat(i->matrix, fz_translate(-c.x, -c.y)), fz_rotate(degrees)), fz_translate(c.x, c.y));
            changeImage(change);
        };
        menu.addAction(tr("ほかの画像に差し替える…"), this, &EditLayer::imageReplaceRequested);
        menu.addAction(tr("画像をコピー"), this, &EditLayer::imageCopyRequested);
        menu.addAction(tr("画像を取り出す…"), this, &EditLayer::imageExportRequested);
        menu.addAction(tr("右に 90° 回す"), this, [turn] { turn(90); });
        menu.addAction(tr("左に 90° 回す"), this, [turn] { turn(-90); });
        menu.addSeparator();
        menu.addAction(tr("画像を削除"), this, [this] {
            pdf::ImageChange change;
            change.remove = true;
            changeImage(change);
            select(Kind::None, 0, 0);
        });
    }
}

// ---- 内容と描画

void EditLayer::pageLoaded(int page, const PageText& text)
{
    m_pages[page] = text;
    if (m_kind != Kind::None && m_page == page) {
        const bool there = m_kind == Kind::Line ? selectedLine() != nullptr : m_kind == Kind::Image ? selectedImage() != nullptr : selectedField() != nullptr;
        if (!there)
            select(Kind::None, 0, 0);
        else
            emit selectionChanged();
    }
}

void EditLayer::forgetPages()
{
    finishInput();
    m_pages.clear();
    m_drag = Drag::None;
    m_hover = {-1, -1};
    select(Kind::None, 0, 0);
}

void EditLayer::paint(QPainter& painter, int page, double scale) const
{
    const auto it = m_pages.constFind(page);
    painter.save();
    const QColor accent = theme::light().accent;
    QColor faint = accent;
    faint.setAlpha(120);
    if (it != m_pages.constEnd()) {
        if (m_mode == EditMode::Content) {
            painter.setPen(QPen(faint, 0.7 / scale, Qt::DotLine));
            for (const pdf::TextLine& l : it->lines)
                painter.drawRect(rectOf(l.area));
            QColor link(0x1F, 0x7A, 0x3D, 40);
            for (const pdf::Link& l : it->links)
                painter.fillRect(rectOf(l.area), link);
            painter.setPen(QPen(faint, 1 / scale, Qt::DashLine));
            for (const pdf::PageImage& i : it->images)
                painter.drawRect(rectOf(i.area));
            if (m_hover.first == page && m_hover.second >= 0 && m_hover.second < int(it->lines.size())) {
                QColor wash = accent;
                wash.setAlpha(28);
                painter.fillRect(m_paragraph ? paragraphArea(page, m_hover.second, nullptr) : rectOf(it->lines[size_t(m_hover.second)].area), wash);
            }
        } else {
            QColor wash(0x2F, 0x6B, 0xD8, m_mode == EditMode::Form ? 46 : 30);
            for (const Field& f : it->fields) {
                if (m_mode == EditMode::View && (f.readOnly || f.type == FieldType::Button || f.signedField))
                    continue;
                painter.fillRect(rectOf(f.area), wash);
                if (m_mode == EditMode::View && f.required) {
                    painter.setPen(QPen(QColor(0xD2, 0x30, 0x1F), 1 / scale));
                    painter.drawRect(rectOf(f.area));
                }
                if (m_mode == EditMode::Form) {
                    painter.setPen(QPen(accent, 1 / scale));
                    painter.drawRect(rectOf(f.area));
                    QFont font = painter.font();
                    font.setPixelSize(std::max(1, int(std::min(10.0, double(f.area.y1 - f.area.y0) * 0.6))));
                    painter.setFont(font);
                    if (f.area.x1 - f.area.x0 > 24 && f.value.empty())
                        painter.drawText(rectOf(f.area).adjusted(2, 0, -2, 0), Qt::AlignVCenter | Qt::AlignLeft, QString::fromStdString(f.name));
                }
            }
        }
    }
    if (m_kind != Kind::None && m_page == page && it != m_pages.constEnd()) {
        const bool moving = (m_drag == Drag::Move || m_drag == Drag::Resize) && !m_dragArea.isNull();
        const QRectF area = moving ? m_dragArea : selectedArea();
        painter.setPen(QPen(accent, 1.5 / scale));
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(area);
        if (m_kind != Kind::Line) {
            painter.setBrush(Qt::white);
            const double r = (kHandle / 2 + 1) / scale;
            for (int i = 0; i < 4; ++i)
                painter.drawRect(QRectF(corner(area, i) - QPointF(r, r), QSizeF(r * 2, r * 2)));
        }
    }
    if (m_drag == Drag::Area && m_dragPage == page && !m_dragArea.isNull()) {
        QColor wash = accent;
        wash.setAlpha(40);
        painter.setPen(QPen(accent, 1.5 / scale, Qt::DashLine));
        painter.setBrush(wash);
        painter.drawRect(m_dragArea);
    }
    painter.restore();
}

} // namespace pagiseal::app
