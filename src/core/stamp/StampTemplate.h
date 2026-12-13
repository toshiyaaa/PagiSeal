#pragma once

#include "core/stamp/Drawing.h"

#include <QByteArray>
#include <QDateTime>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <optional>
#include <vector>

namespace pagiseal::stamp {

enum class Shape { Circle, Oval, Square, Rectangle, RoundRectangle, DateCircle, Plain, Image };
enum class Border { Single, Double, None };

struct Row {
    QString text; // {date:書式} {time:書式} {name} {department} {company} {serial:桁数} {filename} を使える
    double scale = 1;
};

// 印鑑のひな形
struct StampTemplate {
    QString id;
    QString name;
    QString category; // receipt, approval, process, handling, document, mine
    Shape shape = Shape::RoundRectangle;
    double width = 20; // mm
    double height = 10;
    QColor color{0xD2, 0x30, 0x1F};
    double opacity = 0.92;
    Border border = Border::Single;
    double borderWidth = 0.45; // mm
    QString font = QStringLiteral("BIZ UDMincho");
    bool bold = true;
    bool vertical = false; // 縦書き。四角と枠なしの印鑑で使う（丸印・角印は、いつも縦に並べる）
    double worn = 0; // かすれ（0〜1）
    std::vector<Row> rows;
    QByteArray image; // 画像の印鑑（PNG）

    bool uses(const QString& item) const; // 例：uses("date")
    QJsonObject toJson() const;
    static std::optional<StampTemplate> fromJson(const QJsonObject& object);
};

// 押すときに決まる値
struct StampValues {
    QDateTime when;
    QString name, department, company, fileName;
    int serial = 1;
};

QString expand(const QString& text, const StampValues& values);
// 印影を作る。文字の項目が空の行は省く
Drawing render(const StampTemplate& stamp, const StampValues& values);
// 検索や一覧に使う文字
QString plainText(const StampTemplate& stamp, const StampValues& values);

const std::vector<StampTemplate>& builtInStamps();

// 文字だけから、形に合う初期設定を作る（丸印・角印など）
StampTemplate stampFromText(const QString& text, Shape shape);

// 画像から印鑑を作るときの加工
struct ImageOptions {
    bool removeBackground = true; // 白い背景を透明にする
    bool trim = true;             // まわりの余白を切り取る
    bool recolor = false;         // 色を統一する
    QColor color{0xD2, 0x30, 0x1F};
    double angle = 0; // 傾きの補正（度、時計回り）
    int threshold = 60; // 背景とみなす強さ（0〜200）
};
QImage prepareImage(const QImage& source, const ImageOptions& options);

} // namespace pagiseal::stamp
