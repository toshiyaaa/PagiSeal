#include "app/MarkLayer.h"

#include "app/Theme.h"

#include <QPainter>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace pagiseal::app {

using pdf::MarkType;
using stamp::MarkSpec;

namespace {

constexpr double kHandle = 7; // 画素
constexpr double kRotateDistance = 26;
constexpr double kMinSize = 6; // pt

QPointF rotated(QPointF p, double degrees)
{
    const double r = degrees * std::numbers::pi / 180;
    return {p.x() * std::cos(r) - p.y() * std::sin(r), p.x() * std::sin(r) + p.y() * std::cos(r)};
}

double length(QPointF p) { return std::hypot(p.x(), p.y()); }

QRectF rectOf(const fz_rect& r) { return {r.x0, r.y0, double(r.x1 - r.x0), double(r.y1 - r.y0)}; }

bool isTextMark(MarkType t) { return t == MarkType::Highlight || t == MarkType::Underline || t == MarkType::StrikeOut; }

} // namespace

QPointF MarkLayer::Box::corner(int i) const
{
    const QPointF p((i == 0 || i == 3 ? -1 : 1) * size.width() / 2, (i < 2 ? -1 : 1) * size.height() / 2);
    return center + rotated(p, angle);
}

QPointF MarkLayer::Box::rotateHandle(double scale) const
{
    return center + rotated({0, -size.height() / 2 - kRotateDistance / scale}, angle);
}

void MarkLayer::setWorker(DocumentWorker* worker)
{
    m_worker = worker;
    connect(worker, &DocumentWorker::markAdded, this, [this](int page, int id) {
        if (m_selectAdded)
            m_selectWhenReady = {page, id};
        m_selectAdded = false;
    });
    connect(worker, &DocumentWorker::boxFound, this, &MarkLayer::placeSign);
    connect(worker, &DocumentWorker::editFailed, this, [this] {
        m_ghost.reset();
        m_selectAdded = false;
        emit changed();
    });
}

void MarkLayer::setTool(Tool tool)
{
    m_hover.reset();
    if (std::exchange(m_path, false))
        m_ghost.reset();
    if (tool != Tool::Select)
        clearSelection();
    if (tool == m_tool)
        return;
    m_tool = tool;
    emit toolChanged();
    emit changed();
}

void MarkLayer::setStamp(const stamp::StampTemplate& s, std::function<stamp::StampValues()> nextValues, bool keep)
{
    m_stamp = s;
    m_nextValues = std::move(nextValues);
    m_keep = keep;
    setTool(Tool::Stamp);
}

void MarkLayer::setSign(stamp::Sign sign, bool fit)
{
    m_sign = sign;
    m_fitSign = fit;
    m_hover.reset();
    setTool(Tool::Sign);
}

void MarkLayer::changeSign(stamp::Sign sign)
{
    if (!m_selected || !m_selected->spec || !m_selected->spec->isSign() || m_selected->info.locked)
        return;
    MarkSpec spec = *m_selected->spec;
    spec.sign = sign;
    apply(m_selected->page, m_selected->info.id, spec);
}

void MarkLayer::setPicture(const QByteArray& file, QSizeF size)
{
    m_stamp = stamp::pictureStamp(file, size);
    m_nextValues = [] { return stamp::StampValues(); };
    m_keep = false;
    m_pictureSize = size;
    m_hover.reset();
    setTool(Tool::Picture);
}

void MarkLayer::placePicture(int page, QPointF at, const QByteArray& file, QSizeF size)
{
    MarkSpec spec;
    spec.stamp = stamp::pictureStamp(file, size);
    spec.center = at;
    spec.size = size;
    setTool(Tool::Select);
    add(page, spec, true);
}

void MarkLayer::setStyle(const stamp::MarkStyle& style)
{
    m_style = style;
    m_hover.reset();
    if (!m_selected || !m_selected->spec || (m_selected->spec->type == MarkType::Stamp && !m_selected->spec->isSign()))
        return;
    MarkSpec spec = *m_selected->spec;
    if (spec.isSign() && spec.style.fontSize > 0)
        spec.size *= style.fontSize / spec.style.fontSize;
    const QPointF topLeft = spec.center - QPointF(spec.size.width(), spec.size.height()) / 2;
    const bool text = spec.type == MarkType::Text, turned = spec.style.vertical != style.vertical;
    const double wrap = text && spec.wraps() ? spec.textLength() : 0; // 幅を決めていない枠は、新しい文字の長さに合わせる
    const QPointF corner = spec.textCorner();
    spec.style = style;
    if (text && turned) {
        spec.size = spec.textSize(0);
        spec.center = topLeft + QPointF(spec.size.width(), spec.size.height()) / 2;
    } else if (text) {
        spec.placeText(corner, m_pageSize(m_selected->page), wrap);
    }
    apply(m_selected->page, m_selected->info.id, spec);
}

// ---- 選択

const std::vector<pdf::MarkInfo>& MarkLayer::marksOn(int page) const
{
    static const std::vector<pdf::MarkInfo> none;
    const auto it = m_marks.constFind(page);
    return it == m_marks.constEnd() ? none : *it;
}

void MarkLayer::marksLoaded(int page, const std::vector<pdf::MarkInfo>& marks)
{
    m_specs.removeIf([page](const auto& it) { return it.key().first == page; });
    auto& kept = m_marks[page];
    kept = marks;
    std::erase_if(kept, [](const pdf::MarkInfo& m) { return m.replyTo != 0; }); // 返信は紙面に出ない
    const auto [readyPage, readyId] = m_selectWhenReady;
    if (readyPage == page) {
        for (const pdf::MarkInfo& m : marks)
            if (m.id == readyId) {
                m_selectWhenReady = {-1, 0};
                select(page, m);
                return;
            }
    }
    if (m_selected && m_selected->page == page && m_drag == Drag::None) {
        for (const pdf::MarkInfo& m : marks)
            if (m.id == m_selected->info.id) {
                if (m.data != m_selected->info.data || rectOf(m.area) != rectOf(m_selected->info.area)
                    || m.contents != m_selected->info.contents)
                    select(page, m);
                return;
            }
        clearSelection(); // 元に戻して、なくなった
    }
}

void MarkLayer::forgetPages()
{
    m_marks.clear();
    m_specs.clear();
    m_signs.clear();
    m_ghost.reset();
    m_hover.reset();
    m_drag = Drag::None;
    m_selectWhenReady = {-1, 0};
    clearSelection();
}

void MarkLayer::pageRedrawn()
{
    if (m_ghost && m_ghostCommitted) {
        m_ghost.reset();
        emit changed();
    }
}

void MarkLayer::select(int page, const pdf::MarkInfo& info)
{
    m_selected = Selected{page, info, MarkSpec::fromJson(QByteArray::fromStdString(info.data))};
    if (m_selected->spec && (m_selected->spec->type != MarkType::Stamp || m_selected->spec->isSign()))
        m_style = m_selected->spec->style;
    emit selectionChanged();
    emit changed();
}

void MarkLayer::clearSelection()
{
    if (!m_selected)
        return;
    m_selected.reset();
    emit selectionChanged();
    emit changed();
}

MarkLayer::Box MarkLayer::selectedBox() const
{
    if (m_selected->spec && m_selected->spec->quads.empty() && (m_selected->spec->strokes.empty() || m_selected->spec->isCallout()) && !m_selected->spec->size.isEmpty())
        return {m_selected->spec->center, m_selected->spec->size, m_selected->spec->angle};
    const QRectF r = rectOf(m_selected->info.area);
    return {r.center(), r.size(), 0};
}

// 画像の入った注釈は読み取りに時間がかかるので、マウスを動かすたびに読み直さない
const std::optional<MarkSpec>& MarkLayer::specOf(int page, const pdf::MarkInfo& mark) const
{
    const std::pair key(page, mark.id);
    const auto it = m_specs.constFind(key);
    return it != m_specs.constEnd() ? *it : *m_specs.insert(key, MarkSpec::fromJson(QByteArray::fromStdString(mark.data)));
}

const pdf::MarkInfo* MarkLayer::markAt(int page, QPointF at, double tolerance) const
{
    const auto& marks = marksOn(page);
    for (auto it = marks.rbegin(); it != marks.rend(); ++it) {
        if (!rectOf(it->area).adjusted(-tolerance, -tolerance, tolerance, tolerance).contains(at))
            continue;
        auto spec = specOf(page, *it);
        if (!spec)
            return &*it;
        if (!spec->quads.empty()) {
            if (std::ranges::any_of(spec->quads, [&](const QPolygonF& q) { return q.containsPoint(at, Qt::WindingFill); }))
                return &*it;
            continue;
        }
        if (spec->isCallout() && QRectF(spec->center - QPointF(spec->size.width(), spec->size.height()) / 2, spec->size).contains(at))
            return &*it;
        if (spec->type == MarkType::Polygon && spec->style.fill.isValid() && spec->strokes[0].containsPoint(at, Qt::OddEvenFill))
            return &*it;
        if (!spec->strokes.empty()) {
            if (spec->isCallout())
                spec->strokes[0] << spec->center;
            else if (spec->type == MarkType::Polygon)
                spec->strokes[0] << spec->strokes[0].front();
            const double near = tolerance + spec->style.lineWidth / 2;
            for (const QPolygonF& line : spec->strokes)
                for (qsizetype i = 0; i < line.size(); ++i) {
                    const QPointF a = line[i], b = line[std::min(i + 1, line.size() - 1)], v = b - a;
                    const double l = QPointF::dotProduct(v, v);
                    const double t = l > 0 ? std::clamp(QPointF::dotProduct(at - a, v) / l, 0.0, 1.0) : 0;
                    if (length(at - a - v * t) <= near)
                        return &*it;
                }
            continue;
        }
        const QPointF local = rotated(at - spec->center, -spec->angle);
        const QRectF box(-spec->size.width() / 2, -spec->size.height() / 2, spec->size.width(), spec->size.height());
        if (!spec->size.isEmpty() && !box.adjusted(-tolerance, -tolerance, tolerance, tolerance).contains(local))
            continue;
        // 塗りのない図形は、線の上だけで選ぶ。中の文字を選べるようにするため
        if ((spec->type == MarkType::Rectangle || spec->type == MarkType::Ellipse) && !spec->style.fill.isValid()) {
            const double edge = tolerance + spec->style.lineWidth;
            if (box.adjusted(edge, edge, -edge, -edge).contains(local) && spec->type == MarkType::Rectangle)
                continue;
            if (spec->type == MarkType::Ellipse) {
                const double k = length({local.x() / (box.width() / 2), local.y() / (box.height() / 2)});
                if (std::abs(k - 1) * std::min(box.width(), box.height()) / 2 > edge)
                    continue;
            }
        }
        return &*it;
    }
    return nullptr;
}

// ---- 変更

void MarkLayer::add(int page, const MarkSpec& given, bool selectAfter)
{
    if (!m_worker)
        return;
    MarkSpec spec = given;
    spec.author = m_author;
    m_ghost = {page, spec};
    m_ghostCommitted = true;
    m_selectAdded = selectAfter;
    pdf::Mark mark = spec.build();
    mark.author = m_author.toStdString();
    m_worker->addMark(page, std::move(mark));
    emit changed();
}

void MarkLayer::apply(int page, int id, const MarkSpec& spec)
{
    if (!m_worker)
        return;
    if (m_selected && m_selected->page == page && m_selected->info.id == id)
        m_selected->spec = spec;
    m_ghost = {page, spec};
    m_ghostCommitted = true;
    pdf::Mark mark = spec.build();
    m_worker->edit([page, id, mark = std::move(mark)](pdf::Document& d) { pdf::updateMark(d, page, id, mark); });
    emit changed();
}

void MarkLayer::deleteSelected()
{
    if (!m_selected || m_selected->info.locked || !m_worker)
        return;
    const int page = m_selected->page, id = m_selected->info.id;
    clearSelection();
    m_worker->edit([page, id](pdf::Document& d) { pdf::deleteMark(d, page, id); });
}

void MarkLayer::remove(int page, int id)
{
    clearSelection();
    if (m_worker)
        m_worker->edit([page, id](pdf::Document& d) { pdf::deleteMark(d, page, id); });
}

void MarkLayer::nudge(double dx, double dy)
{
    if (!m_selected || m_selected->info.locked || isTextMark(m_selected->info.type))
        return;
    if (m_selected->spec) {
        MarkSpec spec = *m_selected->spec;
        spec.moveTo(spec.center + QPointF(dx, dy));
        apply(m_selected->page, m_selected->info.id, spec);
    } else if (m_worker) {
        const int page = m_selected->page, id = m_selected->info.id;
        m_worker->edit([page, id, dx, dy](pdf::Document& d) { pdf::moveMark(d, page, id, float(dx), float(dy)); });
    }
}

void MarkLayer::rotateSelected(double degrees)
{
    if (!m_selected || !m_selected->spec || !m_selected->spec->canRotate())
        return;
    MarkSpec spec = *m_selected->spec;
    spec.angle = std::fmod(spec.angle + degrees + 360, 360);
    apply(m_selected->page, m_selected->info.id, spec);
}

void MarkLayer::repeatSelected(const std::vector<int>& pages)
{
    if (!m_selected || !m_selected->spec || !m_worker)
        return;
    pdf::Mark mark = m_selected->spec->build();
    mark.author = m_author.toStdString();
    m_worker->edit([mark = std::move(mark), pages, own = m_selected->page](pdf::Document& d) {
        for (const int page : pages)
            if (page != own)
                pdf::addMark(d, page, mark);
    });
}

void MarkLayer::replaceText(int page, int id, const QString& text)
{
    for (const pdf::MarkInfo& m : marksOn(page)) {
        if (m.id != id)
            continue;
        if (auto spec = MarkSpec::fromJson(QByteArray::fromStdString(m.data))) {
            const bool box = spec->type == MarkType::Text;
            const double wrap = box && spec->wraps() ? spec->textLength() : 0;
            const QPointF corner = spec->textCorner();
            spec->text = text;
            if (box) // 幅を決めてある枠は、幅を変えない。決めていなければ、新しい文字の長さに合わせる
                spec->placeText(wrap > 0 ? corner : spec->roomyCorner(corner, m_pageSize(page)), m_pageSize(page), wrap);
            apply(page, id, *spec);
            return;
        }
    }
    if (m_worker)
        m_worker->edit([page, id, s = text.toStdString()](pdf::Document& d) { pdf::setMarkContents(d, page, id, s); });
}

QByteArray MarkLayer::copySelected() const
{
    return m_selected && m_selected->spec ? m_selected->spec->toJson() : QByteArray();
}

void MarkLayer::paste(const QByteArray& json, int page, QPointF at)
{
    if (auto spec = MarkSpec::fromJson(json)) {
        spec->moveTo(at);
        setTool(Tool::Select);
        add(page, *spec, true);
    }
}

// 縦書きの行は、右側を「下」とみなす（傍線は右に引く）
static QPolygonF quadOf(const QRectF& r, bool down)
{
    return down ? QPolygonF({r.topLeft(), r.bottomLeft(), r.bottomRight(), r.topRight()}) : QPolygonF({r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft()});
}

static MarkType textMarkOf(Tool tool) { return tool == Tool::Underline ? MarkType::Underline : tool == Tool::StrikeOut ? MarkType::StrikeOut : MarkType::Highlight; }

// 文字のないところ（読み取った書類など）では、囲んだ範囲に付ける。縦長に囲めば縦書き、横長なら横書きとみなす
void MarkLayer::startBand(int page, QPointF at)
{
    m_dragPage = page;
    m_start = m_last = at;
    m_moved = false;
    MarkSpec spec;
    spec.type = textMarkOf(m_tool);
    spec.style = m_style;
    m_ghost = {page, spec};
    m_ghostCommitted = false;
    m_drag = Drag::Create;
}

void MarkLayer::markText(int page, const std::vector<pdf::TextChar>& chars)
{
    MarkSpec spec;
    spec.type = textMarkOf(m_tool);
    spec.style = m_style;
    std::vector<QRectF> line;
    bool down = false;
    const auto flush = [&] {
        if (line.empty())
            return;
        QRectF r = line.front();
        for (const QRectF& c : line)
            r = r.united(c);
        const QPointF way = line.back().center() - line.front().center();
        spec.quads.push_back(quadOf(r, down || std::abs(way.y()) > std::abs(way.x())));
        line.clear();
        down = false;
    };
    // 1 文字ずつ置かれた縦書きは、行がすべて 1 文字になる。真下に続く文字なら、1 つの列とみなす
    const auto below = [](const QRectF& a, const QRectF& b) {
        return std::abs(a.center().x() - b.center().x()) < a.width() * 0.3 && b.center().y() > a.center().y() && b.top() - a.bottom() < a.height() * 0.5
            && std::abs(a.width() - b.width()) < a.width() * 0.4;
    };
    for (size_t i = 0; i < chars.size(); ++i) {
        const pdf::TextChar& ch = chars[i];
        const QRectF r = rectOf(fz_rect_from_quad(ch.quad));
        const bool alone = line.empty() || down;
        line.push_back(r);
        down = down || ch.vertical;
        spec.text += QString::fromUcs4(&ch.code, 1);
        if (!ch.lineEnd)
            continue;
        if (alone && i + 1 < chars.size() && !ch.vertical && chars[i + 1].lineEnd && below(r, rectOf(fz_rect_from_quad(chars[i + 1].quad))))
            down = true;
        else
            flush();
    }
    flush();
    if (!spec.quads.empty())
        add(page, spec, false);
}

// 隣り合うページの、左のページの右端と右のページの左端に、半分ずつ押す
void MarkLayer::addSeam(const stamp::StampTemplate& s, const stamp::StampValues& values, const std::vector<int>& pages,
                        const std::vector<pdf::PageSize>& sizes, double fromTop)
{
    if (!m_worker || pages.size() < 2)
        return;
    MarkSpec whole;
    whole.type = MarkType::Stamp;
    whole.stamp = s;
    whole.values = values;
    const QSizeF size = whole.drawing().size;
    std::vector<std::pair<int, pdf::Mark>> marks;
    for (size_t i = 0; i + 1 < pages.size(); ++i)
        for (const bool left : {true, false}) {
            const int page = pages[i + (left ? 0 : 1)];
            const pdf::PageSize& sheet = sizes[size_t(page)];
            MarkSpec half = whole;
            half.crop = {left ? 0 : size.width() / 2, 0, size.width() / 2, size.height()};
            half.size = half.crop.size();
            half.center = {left ? sheet.width - size.width() / 4 : size.width() / 4,
                           std::clamp(sheet.height * fromTop, size.height() / 2, std::max(size.height() / 2, sheet.height - size.height() / 2))};
            pdf::Mark mark = half.build();
            mark.author = m_author.toStdString();
            marks.emplace_back(page, std::move(mark));
        }
    m_worker->edit([marks = std::move(marks)](pdf::Document& d) {
        for (const auto& [page, mark] : marks)
            pdf::addMark(d, page, mark);
    });
}

// ---- マウスの操作

MarkSpec MarkLayer::stampAt(QPointF at, int turn, const stamp::StampValues& values) const
{
    MarkSpec spec;
    spec.type = MarkType::Stamp;
    spec.stamp = *m_stamp;
    spec.values = values;
    spec.center = at;
    spec.angle = (360 - turn) % 360; // 画面で見た向きに押す
    spec.size = m_tool == Tool::Picture ? m_pictureSize : spec.drawing().size;
    return spec;
}

MarkSpec MarkLayer::signAt(QPointF at, int turn) const
{
    MarkSpec spec;
    spec.type = MarkType::Stamp;
    spec.sign = m_sign;
    spec.style = m_style;
    spec.center = at;
    spec.angle = (360 - turn) % 360;
    spec.size = {m_style.fontSize, m_style.fontSize};
    return spec;
}

void MarkLayer::pressSign(int page, QPointF at, int turn)
{
    // すばやく 2 回押しても、重ねて付けない
    const bool again = m_lastSign.first == page && m_signClock.isValid() && m_signClock.elapsed() < 500 && length(at - m_lastSign.second) < 6;
    m_lastSign = {page, at};
    m_signClock.start();
    if (again)
        return;
    // すでに印がある場所なら、形と色だけを替える
    if (const pdf::MarkInfo* mark = markAt(page, at, 0)) {
        if (const auto& old = specOf(page, *mark); old && old->isSign() && !mark->locked) {
            if (old->sign == m_sign && old->style.color == m_style.color)
                return;
            MarkSpec spec = *old;
            spec.sign = m_sign;
            spec.style.color = m_style.color;
            apply(page, mark->id, spec);
            return;
        }
    }
    const MarkSpec spec = signAt(at, turn);
    m_hover.reset();
    if (!m_fitSign || !m_worker) {
        add(page, spec, false);
        return;
    }
    m_ghost = {page, spec};
    m_ghostCommitted = false;
    m_signs.emplace_back(page, spec);
    m_worker->findBox(page, at);
    emit changed();
}

void MarkLayer::placeSign(const QRectF& box)
{
    if (m_signs.empty())
        return; // 待っている間に、ページの並びが変わった
    auto [page, spec] = m_signs.front();
    m_signs.pop_front();
    if (!box.isEmpty()) {
        const double side = std::min(box.width(), box.height());
        constexpr double kCheckBox = 22; // これより大きい枠は、チェック欄ではなく表のます目とみなす
        const double size = side <= kCheckBox ? side * (spec.sign == stamp::Sign::Block || spec.sign == stamp::Sign::Dot ? 0.95 : 1.15) : std::min(spec.style.fontSize, side * 0.9);
        spec.center = box.center();
        spec.size = {size, size};
        spec.style.fontSize = size;
    }
    add(page, spec, false);
}

bool MarkLayer::startPath(int page, QPointF at, double scale)
{
    if (m_path && m_ghost && m_ghost->first == page) {
        QPolygonF& line = m_ghost->second.strokes[0];
        const bool closes = m_ghost->second.type == MarkType::Polygon && line.size() > 3 && length(at - line.front()) < 8 / scale;
        if (closes) {
            finishPath();
            return true;
        }
        line.back() = at;
        line << at;
    } else {
        MarkSpec spec;
        spec.type = m_tool == Tool::PolyLine ? MarkType::PolyLine : MarkType::Polygon;
        spec.style = m_style;
        if (m_tool == Tool::PolyLine)
            spec.style.fill = {};
        if (m_tool == Tool::Area) {
            spec.perPoint = m_perPoint;
            spec.unit = m_unit;
        }
        spec.strokes = {QPolygonF({at, at})};
        m_ghost = {page, spec};
        m_ghostCommitted = false;
        m_path = true;
    }
    emit changed();
    return true;
}

void MarkLayer::finishPath()
{
    if (!std::exchange(m_path, false) || !m_ghost)
        return;
    const auto [page, given] = *m_ghost;
    MarkSpec spec = given;
    spec.strokes[0].removeLast(); // マウスに付いて動いていた点
    QPolygonF& line = spec.strokes[0];
    while (line.size() > 1 && length(line.back() - line[line.size() - 2]) < 1)
        line.removeLast();
    m_ghost.reset();
    setTool(Tool::Select);
    if (line.size() >= (spec.type == MarkType::Polygon ? 3 : 2))
        add(page, spec, true);
    emit changed();
}

void MarkLayer::hover(int page, QPointF at, int turn)
{
    if (m_path && m_ghost && m_ghost->first == page) {
        m_ghost->second.strokes[0].back() = at;
        emit changed();
        return;
    }
    const bool sign = m_tool == Tool::Sign;
    if (!sign && ((m_tool != Tool::Stamp && m_tool != Tool::Picture) || !m_stamp))
        return;
    if (!m_hover)
        m_hover = {page, sign ? signAt(at, turn) : stampAt(at, turn, m_nextValues())};
    m_hover->first = page;
    m_hover->second.center = at;
    emit changed();
}

void MarkLayer::leave()
{
    if (m_hover) {
        m_hover.reset();
        emit changed();
    }
}

std::optional<Qt::CursorShape> MarkLayer::cursorAt(int page, QPointF at, double scale) const
{
    if (marksText())
        return Qt::IBeamCursor;
    if (m_tool != Tool::Select)
        return Qt::CrossCursor;
    if (m_selected && m_selected->page == page && !m_selected->info.locked) {
        const Box box = selectedBox();
        const double reach = (kHandle + 3) / scale;
        if (m_selected->spec && m_selected->spec->canResize()) {
            if (m_selected->spec->canRotate() && length(at - box.rotateHandle(scale)) < reach)
                return Qt::PointingHandCursor;
            if (m_selected->spec->isCallout() && length(at - m_selected->spec->strokes[0][0]) < reach)
                return Qt::PointingHandCursor;
            for (int i = 0; i < 4; ++i)
                if (length(at - box.corner(i)) < reach)
                    return i % 2 ? Qt::SizeBDiagCursor : Qt::SizeFDiagCursor;
        }
    }
    if (const pdf::MarkInfo* m = markAt(page, at, 3 / scale))
        return isTextMark(m->type) ? Qt::PointingHandCursor : Qt::SizeAllCursor;
    return std::nullopt;
}

bool MarkLayer::press(int page, QPointF at, double scale, int turn)
{
    m_dragPage = page;
    m_dragTurn = turn;
    m_start = m_last = at;
    m_moved = false;
    switch (m_tool) {
    case Tool::Select: {
        if (m_selected && m_selected->page == page && !m_selected->info.locked && m_selected->spec && m_selected->spec->canResize()) {
            const Box box = selectedBox();
            const double reach = (kHandle + 3) / scale;
            m_startBox = box;
            m_startSpec = m_selected->spec;
            if (m_startSpec->canRotate() && length(at - box.rotateHandle(scale)) < reach) {
                m_drag = Drag::Rotate;
                return true;
            }
            if (m_startSpec->isCallout() && length(at - m_startSpec->strokes[0][0]) < reach) {
                m_drag = Drag::Tip;
                return true;
            }
            for (int i = 0; i < 4; ++i)
                if (length(at - box.corner(i)) < reach) {
                    m_corner = i;
                    m_drag = Drag::Resize;
                    return true;
                }
        }
        const pdf::MarkInfo* mark = markAt(page, at, 3 / scale);
        if (!mark) {
            clearSelection();
            return false;
        }
        if (isTextMark(mark->type))
            return false; // 文字の選択を優先し、クリックだけなら release 側で選ぶ
        if (!m_selected || m_selected->page != page || m_selected->info.id != mark->id)
            select(page, *mark);
        m_startBox = selectedBox();
        m_startSpec = m_selected->spec;
        m_drag = mark->locked ? Drag::None : Drag::Move;
        return true;
    }
    case Tool::Highlight:
    case Tool::Underline:
    case Tool::StrikeOut: return false;
    case Tool::Sign: pressSign(page, at, turn); return true;
    case Tool::Picture:
    case Tool::Stamp: {
        if (!m_stamp)
            return true;
        const MarkSpec spec = stampAt(at, turn, m_nextValues());
        m_hover.reset();
        const bool keep = m_keep;
        if (m_tool == Tool::Stamp)
            emit stamped(m_stamp->id);
        if (!keep)
            setTool(Tool::Select);
        add(page, spec, !keep);
        return true;
    }
    case Tool::Text:
    case Tool::Note: {
        MarkSpec spec;
        spec.type = m_tool == Tool::Text ? MarkType::Text : MarkType::Note;
        spec.style = m_style;
        spec.angle = (360 - turn) % 360;
        spec.center = at; // 文字は、入力が終わってから左上がここに来るように直す
        setTool(Tool::Select);
        emit textRequested(page, spec, 0);
        return true;
    }
    case Tool::Polygon:
    case Tool::PolyLine:
    case Tool::Area: return startPath(page, at, scale);
    default: break;
    }
    MarkSpec spec;
    spec.style = m_style;
    spec.center = at;
    if (m_tool == Tool::Ink || m_tool == Tool::Line || m_tool == Tool::Arrow || m_tool == Tool::Distance || m_tool == Tool::Callout) {
        spec.type = m_tool == Tool::Ink ? MarkType::Ink : MarkType::Line;
        spec.arrow = m_tool == Tool::Arrow;
        spec.strokes = {QPolygonF({at})};
        if (m_tool == Tool::Distance) {
            spec.perPoint = m_perPoint;
            spec.unit = m_unit;
        }
        if (m_tool != Tool::Ink)
            spec.strokes[0] << at;
        spec.style.fill = {};
    } else {
        spec.type = m_tool == Tool::Ellipse ? MarkType::Ellipse : MarkType::Rectangle;
        spec.size = {0.1, 0.1};
    }
    m_ghost = {page, spec};
    m_ghostCommitted = false;
    m_drag = Drag::Create;
    emit changed();
    return true;
}

void MarkLayer::drag(QPointF at, Qt::KeyboardModifiers modifiers)
{
    const bool shift = modifiers & Qt::ShiftModifier;
    m_last = at;
    if (m_drag != Drag::Create && !m_moved && length(at - m_start) < 1)
        return;
    m_moved = true;
    if (m_drag == Drag::Create) {
        MarkSpec& spec = m_ghost->second;
        if (isTextMark(spec.type)) {
            QRectF r = QRectF(m_start, at).normalized();
            // まっすぐなぞっただけなら、文字 1 つ分ほどの幅を付ける
            constexpr double kThin = 4, kText = 12; // pt
            if (r.width() < kThin && r.height() > kText)
                r.adjust((r.width() - kText) / 2, 0, (kText - r.width()) / 2, 0);
            else if (r.height() < kThin && r.width() > kText)
                r.adjust(0, (r.height() - kText) / 2, 0, (kText - r.height()) / 2);
            spec.quads = {quadOf(r, r.height() > r.width())};
        } else if (spec.type == MarkType::Ink) {
            if (length(at - spec.strokes[0].back()) > 0.8)
                spec.strokes[0] << at;
        } else if (spec.type == MarkType::Line) {
            QPointF v = at - m_start;
            if (shift) { // 45 度ごとにそろえる
                const double step = std::numbers::pi / 4, angle = std::round(std::atan2(v.y(), v.x()) / step) * step;
                v = QPointF(std::cos(angle), std::sin(angle)) * length(v);
            }
            spec.strokes[0][1] = m_start + v;
        } else {
            QPointF v = at - m_start;
            if (shift) {
                const double side = std::max(std::abs(v.x()), std::abs(v.y()));
                v = {std::copysign(side, v.x()), std::copysign(side, v.y())};
            }
            const QRectF r = QRectF(m_start, m_start + v).normalized();
            spec.center = r.center();
            spec.size = {std::max(0.1, r.width()), std::max(0.1, r.height())};
        }
        emit changed();
        return;
    }
    if (!m_selected)
        return;
    if (!m_startSpec) { // ほかのソフトの注釈は、枠だけを動かして見せる
        emit changed();
        return;
    }
    MarkSpec spec = *m_startSpec;
    if (m_drag == Drag::Move) {
        QPointF d = at - m_start;
        if (shift)
            std::abs(d.x()) > std::abs(d.y()) ? d.setY(0) : d.setX(0);
        if (spec.isCallout())
            spec.center += d; // 指している場所は変えない
        else
            spec.moveTo(spec.center + d);
    } else if (m_drag == Drag::Tip) {
        spec.strokes[0][0] = at;
    } else if (m_drag == Drag::Rotate) {
        const QPointF v = at - m_startBox.center;
        double angle = std::atan2(v.x(), -v.y()) * 180 / std::numbers::pi;
        const double nearest = std::round(angle / 15) * 15;
        if (shift || std::abs(angle - std::round(angle / 90) * 90) < 3)
            angle = shift ? nearest : std::round(angle / 90) * 90;
        spec.angle = std::fmod(angle + 360, 360);
    } else {
        // 反対側の角を動かさずに、大きさを変える
        const QPointF fixed = m_startBox.corner((m_corner + 2) % 4);
        const QPointF v = rotated(at - fixed, -m_startBox.angle);
        const double sx = m_corner == 0 || m_corner == 3 ? -1 : 1, sy = m_corner < 2 ? -1 : 1;
        QSizeF size(std::max(kMinSize, v.x() * sx), std::max(kMinSize, v.y() * sy));
        if (spec.keepsRatio() || (shift && spec.type != MarkType::Text)) {
            const double k = std::max(size.width() / m_startBox.size.width(), size.height() / m_startBox.size.height());
            size = m_startBox.size * k;
        }
        spec.resize(size);
        spec.center = fixed + rotated({sx * spec.size.width() / 2, sy * spec.size.height() / 2}, spec.angle);
    }
    m_selected->spec = spec;
    m_ghost = {m_dragPage, spec};
    m_ghostCommitted = false;
    emit changed();
}

void MarkLayer::release(QSizeF pageSize)
{
    const Drag drag = std::exchange(m_drag, Drag::None);
    if (drag == Drag::Create) {
        MarkSpec spec = m_ghost->second;
        if (isTextMark(spec.type)) {
            const QRectF r = spec.quads.empty() ? QRectF() : spec.quads[0].boundingRect();
            m_ghost.reset();
            if (r.width() > 3 && r.height() > 3)
                add(m_dragPage, spec, false); // 続けて付けられる
            emit changed();
            return;
        }
        const bool small = spec.type == MarkType::Line ? length(spec.strokes[0][1] - spec.strokes[0][0]) < 3
                         : spec.type != MarkType::Ink  && spec.size.width() < 3 && spec.size.height() < 3;
        if (small) {
            m_ghost.reset();
            emit changed();
            return;
        }
        if (m_tool == Tool::Callout) { // 線の先から引いた場所に、文字を書く
            MarkSpec callout;
            callout.type = MarkType::Text;
            callout.style = m_style;
            callout.strokes = {QPolygonF({spec.strokes[0][0]})};
            callout.center = spec.strokes[0][1];
            m_ghost.reset();
            setTool(Tool::Select);
            emit textRequested(m_dragPage, callout, 0);
            return;
        }
        const bool keep = m_tool == Tool::Ink; // 手書きは続けて書くことが多い
        if (!keep)
            setTool(Tool::Select);
        add(m_dragPage, spec, !keep);
        return;
    }
    if (!m_moved || !m_selected || drag == Drag::None)
        return;
    if (!m_startSpec) {
        const int page = m_dragPage, id = m_selected->info.id;
        const QPointF d = m_last - m_start;
        if (m_worker)
            m_worker->edit([page, id, d](pdf::Document& doc) { pdf::moveMark(doc, page, id, float(d.x()), float(d.y())); });
        return;
    }
    MarkSpec spec = *m_selected->spec;
    // ページの外に出して見失わないようにする
    const QPointF inside(std::clamp(spec.center.x(), 0.0, pageSize.width()), std::clamp(spec.center.y(), 0.0, pageSize.height()));
    if (inside != spec.center)
        spec.moveTo(inside);
    apply(m_dragPage, m_selected->info.id, spec);
}

bool MarkLayer::cancel()
{
    if (m_drag != Drag::None) {
        m_drag = Drag::None;
        m_ghost.reset();
        if (m_selected && m_startSpec)
            m_selected->spec = m_startSpec;
        emit changed();
        return true;
    }
    if (m_tool != Tool::Select) {
        setTool(Tool::Select);
        return true;
    }
    if (m_selected) {
        clearSelection();
        return true;
    }
    return false;
}

// ---- 描画

void MarkLayer::paint(QPainter& painter, int page, double scale) const
{
    const auto paintSpec = [&](const MarkSpec& spec, double opacity) {
        const stamp::Drawing d = spec.drawing();
        const QPointF center = spec.size.isEmpty() && spec.strokes.empty() && spec.quads.empty() ? spec.center : spec.frame().center();
        painter.save();
        painter.setOpacity(opacity);
        painter.translate(center);
        painter.rotate(spec.angle);
        painter.translate(-d.size.width() / 2, -d.size.height() / 2);
        d.paint(painter);
        painter.restore();
    };
    if (m_ghost && m_ghost->first == page)
        paintSpec(m_ghost->second, 1);
    if (m_hover && m_hover->first == page)
        paintSpec(m_hover->second, 0.6);
    if (!m_selected || m_selected->page != page)
        return;

    Box box = selectedBox();
    if (m_drag == Drag::Move && m_moved)
        if (!m_startSpec || (!m_startSpec->strokes.empty() && !m_startSpec->isCallout()))
            box.center = m_startBox.center + (m_last - m_start);
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    QPen pen(theme::light().accent, 1.5 / scale);
    if (m_selected->info.locked)
        pen.setStyle(Qt::DashLine);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    painter.drawPolygon(QPolygonF({box.corner(0), box.corner(1), box.corner(2), box.corner(3)}));
    if (m_selected->spec && m_selected->spec->canResize() && !m_selected->info.locked) {
        const double r = kHandle / 2 / scale + 1 / scale;
        painter.setBrush(Qt::white);
        if (m_selected->spec->canRotate()) {
            painter.drawLine((box.corner(0) + box.corner(1)) / 2, box.rotateHandle(scale));
            painter.drawEllipse(box.rotateHandle(scale), r, r);
        } else if (m_selected->spec->isCallout()) {
            painter.drawEllipse(m_selected->spec->strokes[0][0], r, r);
        }
        for (int i = 0; i < 4; ++i) {
            const QPointF c = box.corner(i);
            painter.drawRect(QRectF(c.x() - r, c.y() - r, r * 2, r * 2));
        }
    }
    painter.restore();
}

} // namespace pagiseal::app
