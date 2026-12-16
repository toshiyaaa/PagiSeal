#include "core/stamp/MarkSpec.h"

#include "core/stamp/GlyphPath.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QTextLayout>

#include <algorithm>
#include <cmath>

namespace pagiseal::stamp {

namespace {

using pdf::MarkType;


struct KindName {
    MarkType type;
    const char* name;
};
constexpr KindName kKinds[] = {{MarkType::Stamp, "stamp"},         {MarkType::Text, "text"},
                               {MarkType::Note, "note"},           {MarkType::Highlight, "highlight"},
                               {MarkType::Underline, "underline"}, {MarkType::StrikeOut, "strikeout"},
                               {MarkType::Ink, "ink"},             {MarkType::Line, "line"},
                               {MarkType::Rectangle, "rectangle"}, {MarkType::Ellipse, "ellipse"},
                               {MarkType::Polygon, "polygon"},     {MarkType::PolyLine, "polyline"}};

constexpr const char* kSigns[] = {"", "check", "tick", "cross", "circle", "double-circle", "triangle", "dot", "block"};
constexpr const char16_t* kSignTexts[] = {u"", u"✓", u"レ", u"×", u"○", u"◎", u"△", u"●", u"■"};

QJsonArray toArray(const std::vector<QPolygonF>& lines)
{
    QJsonArray all;
    for (const QPolygonF& line : lines) {
        QJsonArray points;
        for (const QPointF& p : line) {
            points.append(std::round(p.x() * 100) / 100);
            points.append(std::round(p.y() * 100) / 100);
        }
        all.append(points);
    }
    return all;
}

std::vector<QPolygonF> toPolygons(const QJsonArray& all)
{
    std::vector<QPolygonF> lines;
    for (const QJsonValue& v : all) {
        const QJsonArray points = v.toArray();
        QPolygonF line;
        for (qsizetype i = 0; i + 1 < points.size(); i += 2)
            line << QPointF(points[i].toDouble(), points[i + 1].toDouble());
        if (!line.isEmpty())
            lines.push_back(line);
    }
    return lines;
}

QRectF boundsOf(const std::vector<QPolygonF>& lines)
{
    QRectF r;
    for (const QPolygonF& line : lines)
        for (const QPointF& p : line)
            r = r.isNull() && r.topLeft().isNull() ? QRectF(p, QSizeF(1e-6, 1e-6)) : r.united(QRectF(p, QSizeF(1e-6, 1e-6)));
    return r;
}

QPointF nearest(const QRectF& box, QPointF p)
{
    return {std::clamp(p.x(), box.left(), box.right()), std::clamp(p.y(), box.top(), box.bottom())};
}

void addArrow(Drawing& d, QPointF from, QPointF to, const MarkStyle& style)
{
    const QPointF v = to - from;
    const double length = std::max(1e-6, std::hypot(v.x(), v.y()));
    const QPointF u = v / length, n(-u.y(), u.x());
    const double head = std::min(length, style.lineWidth * 3 + 4);
    QPainterPath tip;
    tip.addPolygon(QPolygonF({to, to - u * head + n * head * 0.42, to - u * head - n * head * 0.42}));
    tip.closeSubpath();
    d.shapes.push_back({tip, style.color, {}, 0});
    QPainterPath line(from);
    line.lineTo(to - u * head * 0.8);
    d.shapes.push_back({line, {}, style.color, style.lineWidth});
}

// 測った値の札
Drawing measureLabel(const QString& text, const MarkStyle& given)
{
    MarkStyle style = given;
    style.fontSize = 9;
    style.fill = QColor(255, 255, 255);
    style.vertical = false;
    style.opacity = 1;
    return drawText(text, style, 0);
}

// 札の中心。線は真ん中、多角形は重心の近く
QPointF labelAt(const MarkSpec& s, QSizeF label)
{
    const QPolygonF& p = s.strokes[0];
    if (s.type == MarkType::Polygon)
        return boundsOf(s.strokes).center();
    if (s.type == MarkType::PolyLine)
        return p.back() + QPointF(0, label.height() / 2 + 4);
    const QPointF v = p[1] - p[0];
    const double length = std::max(1e-6, std::hypot(v.x(), v.y()));
    QPointF up(v.y() / length, -v.x() / length);
    if (up.y() > 0)
        up = -up;
    return (p[0] + p[1]) / 2 + QPointF(up.x() * (label.width() / 2 + 3), up.y() * (label.height() / 2 + 3));
}

// 手書きの点をなめらかにつなぐ
QPainterPath smooth(const QPolygonF& line)
{
    QPainterPath path;
    if (line.isEmpty())
        return path;
    path.moveTo(line.front());
    if (line.size() < 3) {
        path.lineTo(line.back() + (line.size() == 1 ? QPointF(0.01, 0) : QPointF()));
        return path;
    }
    for (qsizetype i = 1; i + 1 < line.size(); ++i)
        path.quadTo(line[i], (line[i] + line[i + 1]) / 2);
    path.lineTo(line.back());
    return path;
}

} // namespace

VerticalLayout layoutVertical(const QString& text, int perColumn, bool pairDigits)
{
    // 行の先頭に置けない文字は前の列の下にはみ出させ、始めかっこは列の最後に残さない
    static const QString kNotFirst = QStringLiteral("、。，．・：；？！」』）］】〕〉》ー々ぁぃぅぇぉっゃゅょァィゥェォッャュョ");
    static const QString kNotLast = QStringLiteral("「『（［【〔〈《");
    const auto digit = [&](qsizetype i) { return i >= 0 && i < text.size() && text[i] >= u'0' && text[i] <= u'9'; };
    VerticalLayout all;
    int column = 0, row = 0;
    for (int i = 0; i < int(text.size());) {
        if (text[i] == u'\n') {
            all.cells.push_back({i++, 1, column++, row, true});
            row = 0;
            continue;
        }
        int length = text[i].isHighSurrogate() && i + 1 < text.size() ? 2 : 1;
        if (pairDigits && digit(i) && digit(i + 1) && !digit(i - 1) && !digit(i + 2))
            length = 2;
        if (perColumn > 0 && row >= perColumn && !(length == 1 && kNotFirst.contains(text[i]))) {
            ++column;
            size_t carried = 0;
            while (carried + 1 < size_t(row) && carried < all.cells.size() && kNotLast.contains(text[all.cells[all.cells.size() - 1 - carried].index]))
                ++carried;
            row = 0;
            for (size_t k = all.cells.size() - carried; k < all.cells.size(); ++k) {
                all.cells[k].column = column;
                all.cells[k].row = row++;
            }
        }
        all.cells.push_back({i, length, column, row++, false});
        i += length;
    }
    all.columns = column + 1;
    for (const VerticalLayout::Cell& cell : all.cells)
        if (!cell.newline)
            all.rows = std::max(all.rows, cell.row + 1);
    return all;
}

QStringList breakText(const QString& text, const QFont& given, double size, double length, bool vertical)
{
    QStringList lines;
    if (vertical) {
        for (const VerticalLayout::Cell& cell : layoutVertical(text, std::max(1, int(length / size)), false).cells) {
            while (lines.size() <= cell.column)
                lines << QString();
            if (!cell.newline)
                lines[cell.column] += text.mid(cell.index, cell.length);
        }
        return lines;
    }
    QFont font = given;
    font.setPixelSize(int(kEm));
    for (const QString& paragraph : text.split(u'\n')) {
        QTextLayout layout(paragraph, font);
        QTextOption option;
        option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        layout.setTextOption(option);
        layout.beginLayout();
        const qsizetype before = lines.size();
        for (QTextLine line = layout.createLine(); line.isValid(); line = layout.createLine()) {
            line.setLineWidth(length * kEm / size);
            lines << paragraph.mid(line.textStart(), line.textLength());
        }
        layout.endLayout();
        if (lines.size() == before) // 空の行も 1 行と数える
            lines << QString();
    }
    return lines;
}

Drawing drawText(const QString& given, const MarkStyle& style, double width)
{
    QFont font(style.font);
    font.setPixelSize(int(kEm));
    font.setBold(style.bold);
    font.setHintingPreference(QFont::PreferNoHinting);
    const double size = style.fontSize, step = size * kLineHeight;
    QString text = given;
    text.replace("\r\n", "\n");
    QPainterPath letters;
    letters.setFillRule(Qt::WindingFill);
    Drawing d;

    if (style.vertical) {
        const int perColumn = width > 0 ? std::max(1, int((width - 2 * kTextPadding) / size)) : 0;
        const VerticalLayout placed = layoutVertical(text, perColumn, true);
        d.size = {placed.columns * step + 2 * kTextPadding, std::max(width, placed.rows * size + 2 * kTextPadding)};
        for (const VerticalLayout::Cell& cell : placed.cells) {
            const QString ch = text.mid(cell.index, cell.length);
            if (!cell.newline && !ch.trimmed().isEmpty())
                addGlyph(letters, ch, font,
                         {d.size.width() - kTextPadding - step * (cell.column + 1) + (step - size) / 2, kTextPadding + size * cell.row, size, size}, true);
        }
    } else {
        double y = kTextPadding, widest = 0;
        const double k = size / kEm;
        for (const QString& paragraph : text.split(u'\n')) {
            QTextLayout layout(paragraph, font);
            QTextOption option;
            option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
            layout.setTextOption(option);
            layout.beginLayout();
            bool any = false;
            for (QTextLine line = layout.createLine(); line.isValid(); line = layout.createLine()) {
                line.setLineWidth(width > 0 ? (width - 2 * kTextPadding) / k : 1e7);
                double advance = 0;
                const QPainterPath p = outline(paragraph.mid(line.textStart(), line.textLength()), font, &advance);
                letters.addPath(QTransform(k, 0, 0, k, kTextPadding, y + (step - size) / 2).map(p));
                widest = std::max(widest, line.naturalTextWidth() * k);
                y += step;
                any = true;
            }
            layout.endLayout();
            if (!any)
                y += step;
        }
        d.size = {std::max(width, widest + 2 * kTextPadding), y + kTextPadding};
    }
    if (style.fill.isValid()) {
        QPainterPath box;
        box.addRect({{0, 0}, d.size});
        d.shapes.push_back({box, style.fill, {}, 0});
    }
    d.shapes.push_back({letters, style.color, {}, 0});
    d.opacity = style.opacity;
    return d;
}

Drawing drawSign(Sign sign, QSizeF size, const QColor& color)
{
    // 1 辺が 1 の正方形の中に描き、最後に広げる
    QPainterPath path;
    const auto pen = [&](const QPainterPath& line, double width) {
        QPainterPathStroker stroker;
        stroker.setWidth(width);
        stroker.setCapStyle(Qt::RoundCap);
        stroker.setJoinStyle(Qt::RoundJoin);
        stroker.setCurveThreshold(0.002);
        path.addPath(stroker.createStroke(line));
    };
    QPainterPath line;
    path.setFillRule(Qt::WindingFill);
    switch (sign) {
    case Sign::Check: // 筆で書いたように、先が細くなる
        path.moveTo(0.06, 0.56);
        path.cubicTo(0.10, 0.50, 0.17, 0.47, 0.22, 0.49);
        path.cubicTo(0.29, 0.54, 0.34, 0.62, 0.38, 0.70);
        path.cubicTo(0.52, 0.42, 0.70, 0.20, 0.93, 0.04);
        path.cubicTo(0.96, 0.03, 0.98, 0.06, 0.96, 0.08);
        path.cubicTo(0.76, 0.30, 0.60, 0.58, 0.48, 0.90);
        path.cubicTo(0.45, 0.96, 0.36, 0.96, 0.33, 0.90);
        path.cubicTo(0.26, 0.76, 0.18, 0.64, 0.06, 0.56);
        path.closeSubpath();
        break;
    case Sign::Tick:
        line.moveTo(0.12, 0.42);
        line.lineTo(0.34, 0.88);
        line.lineTo(0.90, 0.12);
        pen(line, 0.09);
        break;
    case Sign::Cross:
        line.moveTo(0.12, 0.12);
        line.lineTo(0.88, 0.88);
        line.moveTo(0.88, 0.12);
        line.lineTo(0.12, 0.88);
        pen(line, 0.11);
        break;
    case Sign::Circle:
        line.addEllipse(QPointF(0.5, 0.5), 0.44, 0.44);
        pen(line, 0.09);
        break;
    case Sign::DoubleCircle:
        line.addEllipse(QPointF(0.5, 0.5), 0.45, 0.45);
        line.addEllipse(QPointF(0.5, 0.5), 0.26, 0.26);
        pen(line, 0.075);
        break;
    case Sign::Triangle:
        line.addPolygon(QPolygonF({{0.5, 0.09}, {0.94, 0.87}, {0.06, 0.87}}));
        line.closeSubpath();
        pen(line, 0.09);
        break;
    case Sign::Dot: path.addEllipse(QPointF(0.5, 0.5), 0.36, 0.36); break;
    case Sign::Block: path.addRect(0.06, 0.06, 0.88, 0.88); break;
    case Sign::None: break;
    }
    Drawing d;
    d.size = size;
    d.shapes.push_back({QTransform::fromScale(size.width(), size.height()).map(path), color, {}, 0});
    return d;
}

StampTemplate pictureStamp(const QByteArray& file, QSizeF size)
{
    StampTemplate s;
    s.id = QStringLiteral("picture");
    s.name = QStringLiteral("画像");
    s.shape = Shape::Image;
    s.border = Border::None;
    s.opacity = 1;
    s.width = std::clamp(size.width() / kPointsPerMm, 3.0, 300.0);
    s.height = std::clamp(size.height() / kPointsPerMm, 3.0, 300.0);
    s.image = file;
    return s;
}

bool MarkSpec::isPicture() const { return type == MarkType::Stamp && !isSign() && stamp.shape == Shape::Image && stamp.id == QStringLiteral("picture"); }

bool MarkSpec::canResize() const
{
    return type == MarkType::Stamp || type == MarkType::Text || type == MarkType::Rectangle || type == MarkType::Ellipse;
}

void MarkSpec::moveTo(QPointF to)
{
    const QPointF d = to - center;
    for (QPolygonF& line : strokes)
        line.translate(d);
    for (QPolygonF& quad : quads)
        quad.translate(d);
    center = to;
}

void MarkSpec::resize(QSizeF to)
{
    if (type == MarkType::Text) {
        // 左上（縦書きは右上）を動かさずに、折り返しの幅だけを変える
        const double length = style.vertical ? to.height() : to.width();
        size = textSize(length); // drawing() は、吹き出しでは線まで含む大きさになる
        return;
    }
    size = {std::max(4.0, to.width()), std::max(4.0, to.height())};
}

QSizeF MarkSpec::textSize(double length) const { return drawText(text, style, length).size; }

bool MarkSpec::wraps() const
{
    const QSizeF natural = textSize(0);
    return !size.isEmpty() && std::abs(textLength() - (style.vertical ? natural.height() : natural.width())) > 0.5;
}

static QPointF turned(double x, double y, double angle)
{
    QTransform t;
    t.rotate(angle);
    return t.map(QPointF(x, y));
}

QPointF MarkSpec::textCorner() const { return center + turned((style.vertical ? 1 : -1) * size.width() / 2, -size.height() / 2, angle); }

double MarkSpec::textRoom(QPointF corner, QSizeF sheet) const
{
    const bool down = style.vertical;
    switch (int(std::lround(angle)) % 360) {
    case 0: return down ? sheet.height() - corner.y() : sheet.width() - corner.x();
    case 90: return down ? corner.x() : sheet.height() - corner.y();
    case 180: return down ? corner.y() : corner.x();
    case 270: return down ? sheet.width() - corner.x() : corner.y();
    default: return 0;
    }
}

QPointF MarkSpec::roomyCorner(QPointF corner, QSizeF sheet) const
{
    constexpr double kEdge = 20, kClear = 14; // 紙の端と、吹き出しの線の先から空ける長さ（pt）
    if (std::lround(angle) % 360 != 0)
        return corner;
    const bool down = style.vertical;
    const QSizeF natural = textSize(0);
    const double need = down ? natural.height() : natural.width(), whole = (down ? sheet.height() : sheet.width()) - 2 * kEdge, room = textRoom(corner, sheet);
    // 紙より長い文字は折り返すしかないので、紙の半分の長さがあればよい
    const double wanted = need <= whole ? need : whole / 2;
    if (room >= wanted)
        return corner;
    (down ? corner.ry() : corner.rx()) -= wanted + kEdge - room;
    if (isCallout()) { // ずらした枠で、指している場所を隠さない
        const QSizeF box = textSize(need <= whole ? 0 : wanted + kEdge);
        const QRectF area(down ? corner - QPointF(box.width(), 0) : corner, box);
        const QPointF tip = strokes[0][0];
        if (area.adjusted(-kClear, -kClear, kClear, kClear).contains(tip)) {
            if (down)
                corner.setX(tip.x() - kClear - box.width() > 0 ? tip.x() - kClear : tip.x() + kClear + box.width());
            else
                corner.setY(tip.y() + kClear + box.height() < sheet.height() ? tip.y() + kClear : tip.y() - kClear - box.height());
        }
    }
    return corner;
}

void MarkSpec::placeText(QPointF corner, QSizeF sheet, double wrap)
{
    size = textSize(0);
    const double length = wrap > 0 ? wrap : textRoom(corner, sheet);
    if (length > 40 && (wrap > 0 || textLength() > length))
        size = textSize(length);
    center = corner + turned((style.vertical ? -1 : 1) * size.width() / 2, size.height() / 2, angle);
}

Drawing MarkSpec::drawing() const
{
    Drawing d;
    switch (type) {
    case MarkType::Stamp: {
        if (isSign())
            return drawSign(sign, size, style.color);
        d = render(stamp, values);
        if (!crop.isEmpty())
            d = d.part(crop);
        const QSizeF target = size.isEmpty() ? d.size : size;
        const double sx = target.width() / d.size.width(), sy = target.height() / d.size.height();
        if (std::abs(sx - 1) > 1e-6 || std::abs(sy - 1) > 1e-6) {
            const QTransform t = QTransform::fromScale(sx, sy);
            for (auto& s : d.shapes)
                s.path = t.map(s.path);
            for (auto& p : d.pictures)
                p.area = t.mapRect(p.area);
            d.holes = t.map(d.holes);
            d.size = target;
        }
        return d;
    }
    case MarkType::Text: {
        d = drawText(text, style, style.vertical ? size.height() : size.width());
        if (!isCallout())
            return d;
        const QRectF area = frame();
        const QPointF shift = center - QPointF(d.size.width(), d.size.height()) / 2 - area.topLeft();
        const QRectF box(shift, d.size);
        Drawing whole;
        whole.size = area.size();
        whole.opacity = d.opacity;
        const QPointF tip = strokes[0][0] - area.topLeft();
        if (!box.contains(tip))
            addArrow(whole, nearest(box, tip), tip, style);
        QPainterPath border;
        border.addRect(box);
        whole.shapes.push_back({border, style.fill.isValid() ? style.fill : QColor(Qt::white), style.color, style.lineWidth});
        for (Drawing::Shape s : d.shapes) {
            s.path.translate(shift);
            whole.shapes.push_back(std::move(s));
        }
        return whole;
    }
    case MarkType::Note: {
        d.size = {20, 20};
        QPainterPath box;
        box.addRoundedRect(QRectF(1, 1, 18, 14), 2.5, 2.5);
        box.moveTo(5, 15);
        box.lineTo(5, 19);
        box.lineTo(10, 15);
        d.shapes.push_back({box.simplified(), QColor(0xFF, 0xD7, 0x5E), QColor(0x8A, 0x6A, 0x10), 1});
        QPainterPath lines;
        for (const double y : {5.0, 8.0, 11.0}) {
            lines.moveTo(5, y);
            lines.lineTo(y > 10 ? 11 : 15, y);
        }
        d.shapes.push_back({lines, {}, QColor(0x8A, 0x6A, 0x10), 1});
        return d;
    }
    case MarkType::Rectangle:
    case MarkType::Ellipse: {
        d.size = size;
        d.opacity = style.opacity;
        const double in = style.lineWidth / 2;
        const QRectF r = QRectF({0, 0}, size).adjusted(in, in, -in, -in);
        QPainterPath path;
        type == MarkType::Rectangle ? path.addRect(r) : path.addEllipse(r);
        d.shapes.push_back({path, style.fill, style.lineWidth > 0 ? style.color : QColor(), style.lineWidth});
        return d;
    }
    case MarkType::Highlight:
    case MarkType::Underline:
    case MarkType::StrikeOut: {
        const QRectF area = boundsOf(quads).adjusted(-1, -1, 1, 1);
        d.size = area.size();
        d.opacity = type == MarkType::Highlight ? 1 : style.opacity;
        d.multiply = type == MarkType::Highlight;
        QPainterPath path;
        path.setFillRule(Qt::WindingFill);
        for (const QPolygonF& q : quads) {
            if (q.size() != 4)
                continue;
            const QPolygonF p = q.translated(-area.topLeft());
            const double height = QLineF(p[0], p[3]).length();
            if (type == MarkType::Highlight) {
                path.addPolygon(p);
                path.closeSubpath();
            } else {
                const double at = type == MarkType::Underline ? 0.97 : 0.55, w = std::max(0.6, height * 0.06);
                const QPointF a = p[0] + (p[3] - p[0]) * at, b = p[1] + (p[2] - p[1]) * at;
                const QPointF n = (p[3] - p[0]) / std::max(1e-6, height) * w / 2;
                path.addPolygon(QPolygonF({a - n, b - n, b + n, a + n}));
                path.closeSubpath();
            }
        }
        d.shapes.push_back({path, style.color, {}, 0});
        return d;
    }
    case MarkType::Polygon:
    case MarkType::PolyLine:
    case MarkType::Ink:
    case MarkType::Line: {
        const QRectF area = frame();
        d.size = area.size();
        d.opacity = style.opacity;
        for (const QPolygonF& line : strokes) {
            QPolygonF p = line.translated(-area.topLeft());
            if (type == MarkType::Line && p.size() == 2) {
                if (arrow) {
                    addArrow(d, p[0], p[1], style);
                } else {
                    QPainterPath path(p[0]);
                    path.lineTo(p[1]);
                    if (perPoint > 0) { // 両端に、短い線を付ける
                        const QPointF v = p[1] - p[0];
                        const QPointF n = QPointF(-v.y(), v.x()) / std::max(1e-6, std::hypot(v.x(), v.y())) * 4;
                        for (const QPointF& end : {p[0], p[1]}) {
                            path.moveTo(end - n);
                            path.lineTo(end + n);
                        }
                    }
                    d.shapes.push_back({path, {}, style.color, style.lineWidth});
                }
            } else if (type == MarkType::Polygon || type == MarkType::PolyLine) {
                QPainterPath path;
                path.addPolygon(p);
                if (type == MarkType::Polygon)
                    path.closeSubpath();
                d.shapes.push_back({path, type == MarkType::Polygon ? style.fill : QColor(), style.color, style.lineWidth});
            } else {
                d.shapes.push_back({smooth(p), {}, style.color, style.lineWidth});
            }
        }
        if (const QString value = measured(); !value.isEmpty()) {
            const Drawing label = measureLabel(value, style);
            const QPointF at = labelAt(*this, label.size) - QPointF(label.size.width(), label.size.height()) / 2 - area.topLeft();
            for (Drawing::Shape s : label.shapes) {
                s.path.translate(at);
                d.shapes.push_back(std::move(s));
            }
        }
        return d;
    }
    default: return d;
    }
}

QString MarkSpec::measured() const
{
    if (perPoint <= 0 || strokes.empty() || strokes[0].size() < 2)
        return {};
    const QPolygonF& p = strokes[0];
    double value = 0;
    if (type == MarkType::Polygon) {
        for (qsizetype i = 0; i < p.size(); ++i) {
            const QPointF &a = p[i], &b = p[(i + 1) % p.size()];
            value += a.x() * b.y() - b.x() * a.y();
        }
        value = std::abs(value) / 2 * perPoint * perPoint;
    } else {
        for (qsizetype i = 0; i + 1 < p.size(); ++i)
            value += std::hypot(p[i + 1].x() - p[i].x(), p[i + 1].y() - p[i].y());
        value *= perPoint;
    }
    return QStringLiteral("%1 %2%3").arg(value, 0, 'f', value >= 100 ? 0 : value >= 10 ? 1 : 2).arg(unit, type == MarkType::Polygon ? QStringLiteral("²") : QString());
}

QRectF MarkSpec::frame() const
{
    if (isCallout()) {
        const double margin = style.lineWidth * 5 + 1;
        const QRectF box(center - QPointF(size.width(), size.height()) / 2, size);
        const QPointF tip = strokes[0][0];
        return box.adjusted(-style.lineWidth, -style.lineWidth, style.lineWidth, style.lineWidth).united(QRectF(tip - QPointF(margin, margin), tip + QPointF(margin, margin)));
    }
    if (!quads.empty())
        return boundsOf(quads).adjusted(-1, -1, 1, 1);
    if (strokes.empty())
        return {center - QPointF(size.width(), size.height()) / 2, size};
    const double margin = std::max(style.lineWidth * (arrow ? 5 : 1) + 1, perPoint > 0 ? 6.0 : type == MarkType::Polygon || type == MarkType::PolyLine ? style.lineWidth * 2 : 0.0);
    QRectF area = boundsOf(strokes).adjusted(-margin, -margin, margin, margin);
    if (const QString value = measured(); !value.isEmpty()) {
        const QSizeF label = measureLabel(value, style).size;
        area = area.united(QRectF(labelAt(*this, label) - QPointF(label.width(), label.height()) / 2, label));
    }
    return area;
}

pdf::Mark MarkSpec::build() const
{
    MarkSpec s = *this;
    if (isCallout()) {
        if (s.size.isEmpty())
            s.size = drawText(text, style, 0).size;
        s.strokes[0].resize(1); // 線の先だけを覚える。もう一方は、いつも文字の枠から出す
    } else if (!quads.empty() || !strokes.empty()) {
        s.center = boundsOf(quads.empty() ? strokes : quads).center();
    }
    if (const QString value = measured(); !value.isEmpty())
        s.text = value;
    const Drawing d = s.drawing();
    if (s.size.isEmpty())
        s.size = d.size;
    const QPointF middle = s.frame().center();
    pdf::Mark mark;
    mark.type = type;
    mark.center = {float(middle.x()), float(middle.y())};
    mark.angle = float(angle);
    mark.look = d.appearance();
    mark.contents = (isSign() ? QString::fromUtf16(kSignTexts[int(sign)]) : type == MarkType::Stamp ? plainText(stamp, values) : s.text).toStdString();
    mark.author = author.toStdString();
    mark.color = style.color.rgb() & 0xFFFFFF;
    mark.lineWidth = float(style.lineWidth);
    mark.arrow = arrow;
    mark.dimension = perPoint > 0;
    for (const QPolygonF& q : quads)
        if (q.size() == 4) {
            const auto p = [&](int i) { return fz_point{float(q[i].x()), float(q[i].y())}; };
            mark.quads.push_back({p(0), p(1), p(3), p(2)});
        }
    if (isCallout()) {
        const QPointF tip = strokes[0][0], end = nearest(QRectF(s.center - QPointF(s.size.width(), s.size.height()) / 2, s.size), tip);
        mark.strokes = {{{float(tip.x()), float(tip.y())}, {float(end.x()), float(end.y())}}};
    }
    for (const QPolygonF& line : isCallout() ? std::vector<QPolygonF>() : strokes) {
        auto& out = mark.strokes.emplace_back();
        for (const QPointF& p : line)
            out.push_back({float(p.x()), float(p.y())});
    }
    mark.data = s.toJson().toStdString();
    return mark;
}

QByteArray MarkSpec::toJson() const
{
    QJsonObject o{{"version", 1}, {"x", center.x()}, {"y", center.y()}, {"angle", angle}};
    for (const KindName& k : kKinds)
        if (k.type == type)
            o["kind"] = k.name;
    if (!size.isEmpty()) {
        o["w"] = size.width();
        o["h"] = size.height();
    }
    if (isSign()) {
        o["sign"] = kSigns[int(sign)];
        o["color"] = style.color.name();
    } else if (type == MarkType::Stamp) {
        o["stamp"] = stamp.toJson();
        o["when"] = values.when.toString(Qt::ISODate);
        o["name"] = values.name;
        o["department"] = values.department;
        o["company"] = values.company;
        o["file"] = values.fileName;
        o["serial"] = values.serial;
        if (!crop.isEmpty())
            o["crop"] = QJsonArray{crop.x(), crop.y(), crop.width(), crop.height()};
    } else {
        o["color"] = style.color.name();
        if (style.fill.isValid())
            o["fill"] = style.fill.name();
        o["line"] = style.lineWidth;
        o["opacity"] = style.opacity;
    }
    if (perPoint > 0) {
        o["per"] = perPoint;
        o["unit"] = unit;
    }
    if (type == MarkType::Text || type == MarkType::Note) {
        o["text"] = text;
        o["font"] = style.font;
        o["size"] = style.fontSize;
        o["bold"] = style.bold;
        o["vertical"] = style.vertical;
    }
    if (arrow)
        o["arrow"] = true;
    if (!strokes.empty())
        o["strokes"] = toArray(strokes);
    if (!quads.empty())
        o["quads"] = toArray(quads);
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

std::optional<MarkSpec> MarkSpec::fromJson(const QByteArray& json)
{
    const QJsonObject o = QJsonDocument::fromJson(json).object();
    if (o["version"].toInt() != 1)
        return std::nullopt;
    MarkSpec s;
    bool known = false;
    for (const KindName& k : kKinds)
        if (o["kind"].toString() == QLatin1String(k.name)) {
            s.type = k.type;
            known = true;
        }
    if (!known)
        return std::nullopt;
    s.center = {o["x"].toDouble(), o["y"].toDouble()};
    s.angle = o["angle"].toDouble();
    s.size = {std::clamp(o["w"].toDouble(), 0.0, 20000.0), std::clamp(o["h"].toDouble(), 0.0, 20000.0)};
    if (const QString sign = o["sign"].toString(); s.type == MarkType::Stamp && !sign.isEmpty()) {
        for (int i = 1; i <= kSignCount; ++i)
            if (sign == QLatin1String(kSigns[i]))
                s.sign = Sign(i);
        if (!s.isSign() || s.size.isEmpty())
            return std::nullopt;
    } else if (s.type == MarkType::Stamp) {
        const auto stamp = StampTemplate::fromJson(o["stamp"].toObject());
        if (!stamp)
            return std::nullopt;
        s.stamp = *stamp;
        s.values = {QDateTime::fromString(o["when"].toString(), Qt::ISODate), o["name"].toString(), o["department"].toString(),
                    o["company"].toString(), o["file"].toString(), o["serial"].toInt(1)};
        const QJsonArray c = o["crop"].toArray();
        if (c.size() == 4)
            s.crop = {c[0].toDouble(), c[1].toDouble(), c[2].toDouble(), c[3].toDouble()};
    }
    s.style.color = QColor(o["color"].toString("#D2301F"));
    if (o.contains("fill"))
        s.style.fill = QColor(o["fill"].toString());
    s.style.lineWidth = std::clamp(o["line"].toDouble(1.5), 0.0, 100.0);
    s.style.opacity = std::clamp(o["opacity"].toDouble(1), 0.05, 1.0);
    s.text = o["text"].toString();
    s.style.font = o["font"].toString(s.style.font);
    s.style.fontSize = std::clamp(o["size"].toDouble(12), 1.0, 1000.0);
    if (s.isSign())
        s.style.fontSize = std::max(s.size.width(), s.size.height()); // 設定の欄に出す大きさ
    s.style.bold = o["bold"].toBool();
    s.style.vertical = o["vertical"].toBool();
    s.arrow = o["arrow"].toBool();
    s.strokes = toPolygons(o["strokes"].toArray());
    s.perPoint = std::clamp(o["per"].toDouble(), 0.0, 1e9);
    s.unit = o["unit"].toString().left(8);
    if ((s.type == MarkType::Line || s.type == MarkType::Polygon || s.type == MarkType::PolyLine) && (s.strokes.empty() || s.strokes[0].size() < 2))
        return std::nullopt; // 書き換えられて壊れている
    s.quads = toPolygons(o["quads"].toArray());
    return s;
}

} // namespace pagiseal::stamp
