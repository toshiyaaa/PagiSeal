#include "core/stamp/GlyphPath.h"

#include <QFontMetricsF>

#include <algorithm>

namespace pagiseal::stamp {

// 文字列の輪郭。横は 0 から advance まで、縦は 0 から kEm まで（文字の枠）
QPainterPath outline(const QString& text, const QFont& font, double* advance)
{
    QPainterPath path;
    path.addText(0, kEm * 0.88, font, text);
    path.setFillRule(Qt::WindingFill);
    *advance = std::max(1.0, QFontMetricsF(font).horizontalAdvance(text));
    return path;
}

// 縦に並べるときに横倒しにする文字
static bool turnsInVertical(QChar c) { return QStringLiteral("ー〜～…‥－―—–-（）()「」『』［］【】〔〕〈〉《》：；＝=").contains(c); }

// 1 文字を cell いっぱいに置く
void addGlyph(QPainterPath& out, const QString& ch, const QFont& font, const QRectF& cell, bool vertical)
{
    double advance = 0;
    QPainterPath p = outline(ch, font, &advance);
    // 半角の文字も、全角の枠の中央に置く。2 桁の数字などで広すぎるときは、幅を詰める
    if (advance > kEm) {
        p = QTransform::fromScale(kEm / advance, 1).map(p);
        advance = kEm;
    }
    p.translate((kEm - advance) / 2, 0);
    QTransform t;
    t.translate(cell.x(), cell.y());
    t.scale(cell.width() / kEm, cell.height() / kEm);
    if (vertical && ch.size() == 1 && turnsInVertical(ch[0])) {
        t.translate(kEm, 0);
        t.rotate(90);
    } else if (vertical && (ch == u"、" || ch == u"。")) {
        t.translate(kEm * 0.55, -kEm * 0.55);
    }
    out.addPath(t.map(p));
}

} // namespace pagiseal::stamp
