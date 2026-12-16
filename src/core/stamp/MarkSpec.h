#pragma once

#include "core/pdf/Marks.h"
#include "core/stamp/Drawing.h"
#include "core/stamp/StampTemplate.h"

#include <QPolygonF>

#include <optional>

namespace pagiseal::stamp {

// チェック欄などに付ける印
enum class Sign { None, Check, Tick, Cross, Circle, DoubleCircle, Triangle, Dot, Block };
constexpr int kSignCount = 8; // None を除く

// 書き込みの色・線・文字の設定
struct MarkStyle {
    QColor color{0xD2, 0x30, 0x1F};
    QColor fill; // 無効なら塗らない
    double lineWidth = 1.5;
    double opacity = 1;
    QString font = QStringLiteral("BIZ UDGothic");
    double fontSize = 12; // pt
    bool bold = false;
    bool vertical = false;
};

// 置いたあとも編集できる書き込み。座標はページの左上が原点（pt）
struct MarkSpec {
    pdf::MarkType type = pdf::MarkType::Stamp;
    bool arrow = false;
    QPointF center;
    QSizeF size;      // 印鑑・文字・図形の大きさ
    double angle = 0; // 時計回り（度）
    MarkStyle style;
    QString text;     // 文字の書き込み、付箋の内容
    QString author;
    StampTemplate stamp;
    StampValues values;
    std::vector<QPolygonF> strokes; // 手書き・直線（ページの座標）
    std::vector<QPolygonF> quads;   // ハイライトなど（ページの座標。左上・右上・右下・左下）
    QRectF crop;                    // 割印で使う部分（印鑑の中の座標。空なら全体）
    double perPoint = 0;            // 測った図形の、1 pt あたりの長さ（0 なら測らない）
    QString unit;                   // 長さの単位

    Sign sign = Sign::None;         // type は Stamp。大きさは size、色は style.color

    bool isSign() const { return sign != Sign::None; }
    bool isPicture() const; // 紙面に貼った画像（印鑑ではないもの）
    bool isCallout() const { return type == pdf::MarkType::Text && !strokes.empty(); } // strokes[0][0] が線の先
    QString measured() const; // 測った長さか面積
    QRectF frame() const;     // 回す前の、図形全体の範囲

    void moveTo(QPointF newCenter);
    void resize(QSizeF newSize); // 印鑑と図形は拡大・縮小、文字は折り返しの幅が変わる
    // 文字の書き込みの、文字だけの大きさ（吹き出しの線は含まない）。length で折り返し、0 なら折り返さない
    QSizeF textSize(double length) const;
    double textLength() const { return style.vertical ? size.height() : size.width(); } // 行（縦書きは列）の向きの長さ
    bool wraps() const;         // 文字の長さより狭い（広い）枠に、幅を決めてある
    QPointF textCorner() const; // 書き始めの角。横書きは左上、縦書きは右上（ページの座標）
    double textRoom(QPointF corner, QSizeF sheet) const; // 角から紙の端までの長さ
    // 折り返さなくても紙に収まるように、書き始めの角をずらした場所
    QPointF roomyCorner(QPointF corner, QSizeF sheet) const;
    // 角の場所に文字を置き、大きさを決める。wrap が 0 なら、紙の端に届くときだけ折り返す
    void placeText(QPointF corner, QSizeF sheet, double wrap);
    bool canResize() const;
    bool canRotate() const { return canResize() && !isCallout(); }
    bool keepsRatio() const { return type == pdf::MarkType::Stamp; }

    Drawing drawing() const;
    pdf::Mark build() const;
    QByteArray toJson() const;
    static std::optional<MarkSpec> fromJson(const QByteArray& json);
};

constexpr double kTextPadding = 2;    // 文字のまわりの余白（pt）
constexpr double kLineHeight = 1.4;  // 行・列の間隔（文字の大きさの何倍か）

// 文字の書き込みの図形。width（縦書きでは高さ）で折り返し、0 なら折り返さない
Drawing drawText(const QString& text, const MarkStyle& style, double width);

// 縦書きの並べ方。列は右から左へ進む。入力中の欄と、置いたあとの書き込みで同じものを使う
struct VerticalLayout {
    struct Cell {
        int index = 0;  // 文字の位置（UTF-16）
        int length = 1; // 2 桁の数字は 1 マスに並べる（縦中横）
        int column = 0, row = 0;
        bool newline = false;
    };
    std::vector<Cell> cells;
    int columns = 1, rows = 1;
};
// perColumn 文字で次の列へ折り返す（0 なら折り返さない）
VerticalLayout layoutVertical(const QString& text, int perColumn, bool pairDigits);
// length（pt）で折り返した行・列に分ける
QStringList breakText(const QString& text, const QFont& font, double size, double length, bool vertical);
Drawing drawSign(Sign sign, QSizeF size, const QColor& color);
// 紙面に貼る画像の部品。size は置くときの大きさ（pt）
StampTemplate pictureStamp(const QByteArray& file, QSizeF size);

} // namespace pagiseal::stamp
