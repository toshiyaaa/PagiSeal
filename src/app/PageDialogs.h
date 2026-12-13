#pragma once

#include "core/pdf/Pages.h"
#include "core/stamp/MarkSpec.h"

#include <QImage>

#include <functional>
#include <optional>

class QWidget;

namespace pagiseal::app {

// 見本に使う、今のページ
struct PageSample {
    QImage image;
    pdf::PageSize size;
    int page = 0;
    int count = 1;
    QString fileName;
    QString initialPages; // 対象ページの初期値
};

// ページごとに描くもの。空なら、そのページには描かない
struct Overlay {
    std::vector<int> pages;
    bool behind = false;
    std::function<std::optional<stamp::MarkSpec>(int page, pdf::PageSize size)> make;
};

std::optional<Overlay> askPageNumbers(QWidget* parent, const PageSample& sample);
std::optional<Overlay> askBackground(QWidget* parent, const PageSample& sample);
std::optional<Overlay> askWatermark(QWidget* parent, const PageSample& sample);

struct Crop {
    std::vector<int> pages;
    pdf::Margins margins;
};
std::optional<Crop> askCrop(QWidget* parent, const PageSample& sample);

// 分け方。parts[i] が i 番目のファイルのページ
struct Split {
    std::vector<std::vector<int>> parts;
    QString folder;
    QString baseName;
};
std::optional<Split> askSplit(QWidget* parent, const PageSample& sample, const std::vector<pdf::OutlineItem>& outline, const QString& folder);

std::optional<pdf::SaveOptions> askProtection(QWidget* parent);
std::optional<pdf::SaveOptions> askCompression(QWidget* parent);
std::optional<pdf::Properties> askProperties(QWidget* parent, const pdf::Properties& current);

} // namespace pagiseal::app
