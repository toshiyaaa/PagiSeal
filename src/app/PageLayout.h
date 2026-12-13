#pragma once

#include "core/pdf/Document.h"

#include <QRect>
#include <QTransform>

#include <vector>

namespace pagiseal::app {

enum class Spread { Single, Facing, FacingWithCover };

struct LayoutOptions {
    Spread spread = Spread::Single;
    bool rightToLeft = false; // 見開きの右とじ
    int rotation = 0;         // 表示だけの回転（時計回り）
    bool operator==(const LayoutOptions&) const = default;
};

// 連続表示のページの並び。単位は画面の画素（device pixel）
class PageLayout {
public:
    void update(const std::vector<pdf::PageSize>& sizes, const LayoutOptions& options, double scale,
                int viewportWidth, int margin);

    int pageCount() const { return int(m_pages.size()); }
    QSize size() const { return m_size; }
    const QRect& page(int index) const { return m_pages[size_t(index)]; }
    // 縦の範囲に入る最初と最後のページ（なければ first > last）
    std::pair<int, int> pagesBetween(int top, int bottom) const;
    // 画面の中央に近いページ
    int pageAt(int y) const;
    // ページの座標（pt、左上が原点）から、並び全体の座標へ
    QTransform fromPage(int index) const;

    // page を含む段が、幅・全体に収まる倍率
    static double fitScale(const std::vector<pdf::PageSize>& sizes, const LayoutOptions& options, int page,
                           QSize viewport, int margin, bool wholePage);

private:
    struct Row {
        int top;
        int bottom;
        int first;
        int last;
    };
    static std::pair<int, int> rowOf(int page, int count, Spread spread);
    const Row& rowAt(int y) const;

    std::vector<pdf::PageSize> m_sizes;
    std::vector<QRect> m_pages;
    std::vector<Row> m_rows;
    QSize m_size;
    double m_scale = 1;
    int m_rotation = 0;
};

} // namespace pagiseal::app
