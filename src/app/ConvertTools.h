#pragma once

#include "app/ToolDialog.h"
#include "core/pdf/Convert.h"

#include <QImage>

namespace pagiseal::app {

void convertPdf(const ToolContext& tools);     // Word・Excel・画像などへ
void officeToPdf(const ToolContext& tools, QStringList files = {}); // Microsoft Office で PDF に。files が空なら、選んでもらう
QString officeFilter();                        // ファイルを選ぶ画面で使う
void blankPdf(const ToolContext& tools);       // 何も書いていない PDF を作る
void rewriteInOffice(const ToolContext& tools); // 大きな書き直しの手順
void clipboardToPdf(const ToolContext& tools);
void saveArchive(const ToolContext& tools);    // PDF/A

enum class ImageFormat { Png, Jpeg, Tiff };
// ページを画像にする。PNG と JPEG はページごとのファイル、TIFF は 1 つのファイル。作ったファイルを返す
QStringList writeImages(const pdf::Document& document, const std::vector<int>& pages, ImageFormat format, int dpi, const QString& output,
                        const std::function<bool(int)>& progress);

} // namespace pagiseal::app
