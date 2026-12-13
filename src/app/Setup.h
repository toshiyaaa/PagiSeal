#pragma once

#include <filesystem>
#include <functional>

class QImage;
class QMimeData;
class QString;

namespace pagiseal::app {

// 名前・アイコン・言語など、起動時に 1 度だけ行う設定
void setupApplication();
std::filesystem::path fontFolder();
// 使い方ガイドの PDF。見つからなければ空
QString guideFile();

// クリップボードに入れる。ほかのアプリが使用中なら、空くまで少し待ってやり直す。入らなければ false
bool copyToClipboard(const std::function<QMimeData*()>& make);
bool copyToClipboard(const QString& text);
bool copyToClipboard(const QImage& image);

} // namespace pagiseal::app
