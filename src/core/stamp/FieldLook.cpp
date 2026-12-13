#include "core/stamp/FieldLook.h"

#include "core/stamp/Drawing.h"
#include "core/stamp/GlyphPath.h"
#include "core/stamp/MarkSpec.h"

#include <algorithm>

namespace pagiseal::stamp {

using pdf::FieldType;

namespace {

constexpr double kPad = 2;

QColor colorOf(int64_t rgb) { return rgb < 0 ? QColor() : QColor(QRgb(0xFF000000u | uint32_t(rgb))); }

void addText(Drawing& d, const QString& text, const MarkStyle& style, double width, double x, double y)
{
    const Drawing t = drawText(text, style, width);
    for (Drawing::Shape s : t.shapes) {
        s.path.translate(x, y);
        d.shapes.push_back(std::move(s));
    }
}

void addSingleLine(Drawing& d, const QString& text, MarkStyle style, int align, double size, const QRectF& box)
{
    if (text.isEmpty())
        return;
    const bool down = style.vertical;
    style.fontSize = size > 0 ? size : std::clamp((down ? box.width() : box.height()) * 0.68, 4.0, 24.0);
    QSizeF natural = drawText(text, style, 0).size;
    const double length = down ? natural.height() : natural.width(), room = down ? box.height() : box.width();
    if (size <= 0 && length > room) {
        style.fontSize = std::max(4.0, style.fontSize * room / length);
        natural = drawText(text, style, 0).size;
    }
    if (style.vertical) {
        const double y = align == 1 ? box.center().y() - natural.height() / 2 : align == 2 ? box.bottom() - natural.height() : box.top() - kTextPadding;
        addText(d, text, style, 0, box.center().x() - natural.width() / 2, y);
        return;
    }
    const double x = align == 1 ? box.center().x() - natural.width() / 2 : align == 2 ? box.right() - natural.width() : box.left();
    addText(d, text, style, 0, x, box.center().y() - natural.height() / 2);
}

} // namespace

pdf::Appearance paintField(const pdf::Field& f)
{
    Drawing d;
    d.size = {double(f.area.x1 - f.area.x0), double(f.area.y1 - f.area.y0)};
    const QRectF all({0, 0}, d.size);
    const bool round = f.type == FieldType::Radio;
    const QColor border = colorOf(f.border), fill = colorOf(f.fill), ink = colorOf(f.color);
    QPainterPath box;
    const QRectF frame = all.adjusted(0.5, 0.5, -0.5, -0.5);
    if (round) {
        const double side = std::min(frame.width(), frame.height());
        box.addEllipse(QRectF(frame.center() - QPointF(side, side) / 2, QSizeF(side, side)));
    } else {
        box.addRect(frame);
    }
    if (border.isValid() || fill.isValid())
        d.shapes.push_back({box, fill, border, 1});
    // はみ出した文字が隣に重ならないよう、欄の外は何も描かない
    MarkStyle style;
    style.color = ink;
    style.vertical = f.vertical && (f.type == FieldType::Text || f.type == FieldType::Combo);
    const QRectF inside = all.adjusted(kPad, kPad, -kPad, -kPad);
    QString text = QString::fromStdString(f.value);
    switch (f.type) {
    case FieldType::Check:
    case FieldType::Radio:
        if (f.checked) {
            QPainterPath mark;
            const double side = std::min(all.width(), all.height());
            const QPointF c = all.center();
            if (round) {
                mark.addEllipse(c, side * 0.25, side * 0.25);
                d.shapes.push_back({mark, ink, {}, 0});
            } else {
                mark.moveTo(c + QPointF(-0.28, 0.02) * side);
                mark.lineTo(c + QPointF(-0.07, 0.25) * side);
                mark.lineTo(c + QPointF(0.31, -0.27) * side);
                d.shapes.push_back({mark, {}, ink, std::max(1.0, side * 0.12)});
            }
        }
        break;
    case FieldType::Button: addSingleLine(d, QString::fromStdString(f.label.empty() ? f.name : f.label), style, 1, f.fontSize, inside); break;
    case FieldType::List: {
        const QStringList chosen = text.split(u'\n');
        style.fontSize = f.fontSize > 0 ? double(f.fontSize) : 10;
        double y = kPad;
        for (const auto& [value, label] : f.options) {
            const double step = style.fontSize * 1.4 + 2;
            if (y + step > d.size.height() + 1)
                break;
            if (chosen.contains(QString::fromStdString(value)) || chosen.contains(QString::fromStdString(label))) {
                QPainterPath bar;
                bar.addRect(1, y, d.size.width() - 2, step);
                d.shapes.push_back({bar, QColor(0xB5, 0xD0, 0xFF), {}, 0});
            }
            addText(d, QString::fromStdString(label), style, 0, kPad, y - 1);
            y += step;
        }
        break;
    }
    case FieldType::Combo:
        for (const auto& [value, label] : f.options)
            if (value == f.value)
                text = QString::fromStdString(label);
        addSingleLine(d, text, style, f.align, f.fontSize, inside);
        break;
    case FieldType::Text: {
        if (f.password)
            text = QString(text.size(), u'●');
        if (text.isEmpty())
            break;
        if (f.comb && f.maxLength > 0) {
            const bool down = style.vertical;
            const double cell = (down ? d.size.height() : d.size.width()) / f.maxLength;
            style.fontSize = f.fontSize > 0 ? double(f.fontSize) : std::min(cell, down ? d.size.width() : d.size.height()) * 0.75;
            int i = 0;
            for (const char32_t c : text.toStdU32String()) {
                const QString ch = QString::fromUcs4(&c, 1);
                const QSizeF s = drawText(ch, style, 0).size;
                const double along = cell * i++;
                if (down)
                    addText(d, ch, style, 0, (d.size.width() - s.width()) / 2, along + (cell - s.height()) / 2);
                else
                    addText(d, ch, style, 0, along + (cell - s.width()) / 2, (d.size.height() - s.height()) / 2);
            }
            if (border.isValid()) {
                QPainterPath lines;
                for (int k = 1; k < f.maxLength; ++k) {
                    lines.moveTo(down ? QPointF(0, cell * k) : QPointF(cell * k, 0));
                    lines.lineTo(down ? QPointF(d.size.width(), cell * k) : QPointF(cell * k, d.size.height()));
                }
                d.shapes.push_back({lines, {}, border, 0.5});
            }
        } else if (f.multiline && style.vertical) {
            // 右の列から左へ。はみ出すときは、文字を小さくする
            style.fontSize = f.fontSize > 0 ? double(f.fontSize) : 12;
            while (f.fontSize <= 0 && style.fontSize > 4 && drawText(text, style, inside.height()).size.width() > inside.width())
                style.fontSize -= 0.5;
            addText(d, text, style, inside.height(), inside.right() - drawText(text, style, inside.height()).size.width(), kPad);
        } else if (f.multiline) {
            style.fontSize = f.fontSize > 0 ? double(f.fontSize) : 12;
            while (f.fontSize <= 0 && style.fontSize > 4 && drawText(text, style, inside.width()).size.height() > inside.height())
                style.fontSize -= 0.5;
            // 行ごとにそろえる
            if (f.align == 0) {
                addText(d, text, style, inside.width(), kPad, kPad);
            } else {
                double y = kPad;
                for (const QString& line : text.split(u'\n')) {
                    const QSizeF s = drawText(line, style, 0).size;
                    const double w = std::min(s.width(), inside.width());
                    addText(d, line, style, inside.width() + 0.1 < s.width() ? inside.width() : 0, f.align == 1 ? inside.center().x() - w / 2 : inside.right() - w, y);
                    y += drawText(line, style, s.width() > inside.width() ? inside.width() : 0).size.height() - 4;
                }
            }
        } else {
            addSingleLine(d, text, style, f.align, f.fontSize, inside);
        }
        break;
    }
    case FieldType::Signature: break;
    }
    pdf::Appearance look = d.appearance();
    // 枠の外に文字を描かない
    look.content = "q 0 0 " + std::to_string(look.width) + " " + std::to_string(look.height) + " re W n\n" + look.content + "Q\n";
    return look;
}

} // namespace pagiseal::stamp
