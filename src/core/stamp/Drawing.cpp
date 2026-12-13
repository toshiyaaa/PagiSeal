#include "core/stamp/Drawing.h"

#include <QPainter>

namespace pagiseal::stamp {

namespace {

QByteArray number(double v)
{
    QByteArray s = QByteArray::number(v, 'f', 3);
    while (s.endsWith('0'))
        s.chop(1);
    if (s.endsWith('.'))
        s.chop(1);
    return s == "-0" || s.isEmpty() ? QByteArray("0") : s;
}

void writePath(QByteArray& out, const QPainterPath& path, double height)
{
    const auto point = [&](int i) {
        const QPainterPath::Element e = path.elementAt(i);
        out += number(e.x) + ' ' + number(height - e.y) + ' ';
    };
    for (int i = 0; i < path.elementCount(); ++i) {
        switch (path.elementAt(i).type) {
        case QPainterPath::MoveToElement:
            point(i);
            out += "m\n";
            break;
        case QPainterPath::LineToElement:
            point(i);
            out += "l\n";
            break;
        case QPainterPath::CurveToElement:
            point(i);
            point(i + 1);
            point(i + 2);
            out += "c\n";
            i += 2;
            break;
        case QPainterPath::CurveToDataElement: break;
        }
    }
}

QByteArray colorOf(const QColor& c)
{
    return number(c.redF()) + ' ' + number(c.greenF()) + ' ' + number(c.blueF());
}

} // namespace

void Drawing::paint(QPainter& painter) const
{
    painter.save();
    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    painter.setOpacity(painter.opacity() * opacity);
    if (multiply)
        painter.setCompositionMode(QPainter::CompositionMode_Multiply);
    QPainterPath area;
    area.addRect(QRectF({0, 0}, size));
    if (!holes.isEmpty())
        area = area.subtracted(holes);
    painter.setClipPath(area, Qt::IntersectClip);
    for (const Picture& p : pictures)
        painter.drawImage(p.area, p.image);
    for (const Shape& s : shapes) {
        if (s.fill.isValid())
            painter.fillPath(s.path, s.fill);
        if (s.stroke.isValid())
            painter.strokePath(s.path, QPen(s.stroke, s.width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    }
    painter.restore();
}

pdf::Appearance Drawing::appearance() const
{
    pdf::Appearance look;
    look.width = float(size.width());
    look.height = float(size.height());
    look.opacity = float(opacity);
    look.multiply = multiply;
    const double h = size.height();
    QByteArray out = "q /G0 gs\n";
    if (!holes.isEmpty()) {
        // 全体の四角から穴を除いた範囲にだけ描く
        out += "0 0 " + number(size.width()) + ' ' + number(h) + " re\n";
        writePath(out, holes, h);
        out += "W* n\n";
    }
    for (const Picture& p : pictures) {
        out += "q " + number(p.area.width()) + " 0 0 " + number(p.area.height()) + ' ' + number(p.area.x()) + ' '
            + number(h - p.area.bottom()) + " cm /I" + QByteArray::number(look.images.size()) + " Do Q\n";
        look.images.emplace_back(p.file.begin(), p.file.end());
    }
    for (const Shape& s : shapes) {
        if (s.fill.isValid()) {
            out += colorOf(s.fill) + " rg\n";
            writePath(out, s.path, h);
            out += s.path.fillRule() == Qt::OddEvenFill ? "f*\n" : "f\n";
        }
        if (s.stroke.isValid()) {
            out += colorOf(s.stroke) + " RG " + number(s.width) + " w 1 J 1 j\n";
            writePath(out, s.path, h);
            out += "S\n";
        }
    }
    out += "Q\n";
    look.content = out.toStdString();
    return look;
}

Drawing Drawing::part(const QRectF& area) const
{
    Drawing d = *this;
    d.size = area.size();
    for (Picture& p : d.pictures)
        p.area.translate(-area.topLeft());
    for (Shape& s : d.shapes)
        s.path.translate(-area.topLeft());
    d.holes.translate(-area.topLeft());
    return d;
}

} // namespace pagiseal::stamp
