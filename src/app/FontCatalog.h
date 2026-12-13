#pragma once

#include "core/pdf/FontEmbed.h"

#include <QFont>
#include <QString>
#include <QStringList>

#include <vector>

namespace pagiseal::app {

// 1 つの太さの書体
struct FontFace {
    QString style; // 標準、太い など
    pdf::FontFile file;
    QFont screen;  // 画面で使うときの指定
    int weight = 400;
    bool italic = false;
    QStringList keys; // PDF の中のフォントの名前と照らし合わせる言葉
};

struct FontFamily {
    QString name;
    bool japanese = false;
    std::vector<FontFace> faces; // 細い順
};

// PC に入っていて、PDF に入れることが許されている書体と、アプリに入れてある書体。
// 日本語の書体が先で、よく使うものから並ぶ。初めて呼んだときに調べる
const std::vector<FontFamily>& installedFonts();

// 1 つのファイルから読む（許されていない書体は入れない）
std::vector<FontFamily> readFontFile(const QString& path);

// PDF の中のフォントの名前に当たる書体。なければ nullptr
const FontFace* findFont(const QString& pdfName, QString* family = nullptr);

// 元の書体にない文字を書くときの書体。同じ書体が PC にあればそれを、なければ同梱の近いものを使う
FontFace substituteFont(const std::string& pdfName, bool serif, bool bold);

} // namespace pagiseal::app
