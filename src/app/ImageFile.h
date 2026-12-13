// 画像ファイルの読み込み
#pragma once

#include <QByteArray>
#include <QImage>
#include <QString>

namespace pagiseal::app {

// PNG と JPEG はそのまま、ほかの形式は PNG にする。読めなければ std::runtime_error
QByteArray loadImage(const QString& path, QSize* size);
// 紙面に貼る画像。大きすぎるものは、印刷できれいに見える大きさまで縮める
QByteArray loadPicture(const QString& path, QSize* size);
QByteArray pictureBytes(const QImage& image, QSize* size);
bool isImageFile(const QString& path);
QString imageFilter(); // ファイルを選ぶ画面で使う

} // namespace pagiseal::app
