#pragma once

#include <QFont>
#include <QPainterPath>
#include <QString>

namespace pagiseal::stamp {

// 輪郭を取り出すときの文字の大きさ。フォントの pixelSize をこの値にして使う
constexpr double kEm = 1000;

// 文字列の輪郭。横は 0 から advance まで、縦は 0 から kEm まで（文字の枠）
QPainterPath outline(const QString& text, const QFont& font, double* advance);

// 1 文字を cell いっぱいに置く。vertical なら、縦書きに合わせて向きと位置を変える
void addGlyph(QPainterPath& out, const QString& ch, const QFont& font, const QRectF& cell, bool vertical);

} // namespace pagiseal::stamp
