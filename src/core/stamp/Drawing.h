#pragma once

#include "core/pdf/Marks.h"

#include <QColor>
#include <QImage>
#include <QPainterPath>

#include <vector>

class QPainter;

namespace pagiseal::stamp {

constexpr double kPointsPerMm = 72.0 / 25.4;

// 印鑑や注釈の図形。画面の見本と PDF の外観を、同じデータから作る（単位は pt、左上が原点）。
// 文字も輪郭の図形にするので、どの PC・どのソフトでも同じ見た目になる
struct Drawing {
    struct Shape {
        QPainterPath path;
        QColor fill;   // 無効な色なら塗らない
        QColor stroke; // 無効な色なら線を描かない
        double width = 1;
    };
    struct Picture {
        QRectF area;
        QByteArray file; // PNG か JPEG
        QImage image;
    };

    QSizeF size;
    std::vector<Picture> pictures; // 図形より下に描く
    std::vector<Shape> shapes;
    QPainterPath holes; // かすれ（この部分は何も描かない）
    double opacity = 1;
    bool multiply = false;

    void paint(QPainter& painter) const; // 原点から size の大きさに描く
    pdf::Appearance appearance() const;
    Drawing part(const QRectF& area) const; // 一部だけを切り出す（割印）
};

} // namespace pagiseal::stamp
