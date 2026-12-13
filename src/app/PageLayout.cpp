#include "app/PageLayout.h"

#include <algorithm>
#include <cmath>

namespace pagiseal::app {

namespace {

QSizeF turned(const pdf::PageSize& s, int rotation)
{
    return rotation % 180 == 0 ? QSizeF(s.width, s.height) : QSizeF(s.height, s.width);
}

} // namespace

std::pair<int, int> PageLayout::rowOf(int page, int count, Spread spread)
{
    if (spread == Spread::Single)
        return {page, page};
    if (spread == Spread::FacingWithCover) {
        if (page == 0)
            return {0, 0};
        const int first = (page - 1) / 2 * 2 + 1;
        return {first, std::min(first + 1, count - 1)};
    }
    const int first = page / 2 * 2;
    return {first, std::min(first + 1, count - 1)};
}

void PageLayout::update(const std::vector<pdf::PageSize>& sizes, const LayoutOptions& options, double scale,
                        int viewportWidth, int margin)
{
    m_sizes = sizes;
    m_scale = scale;
    m_rotation = options.rotation;
    const int count = int(sizes.size());
    m_pages.assign(sizes.size(), {});
    m_rows.clear();

    int y = margin, widest = 0;
    for (int i = 0; i < count;) {
        const auto [first, last] = rowOf(i, count, options.spread);
        int height = 0, width = 0;
        for (int p = first; p <= last; ++p) {
            const QSizeF s = turned(sizes[size_t(p)], options.rotation) * scale;
            m_pages[size_t(p)].setSize({std::max(1, int(std::lround(s.width()))), std::max(1, int(std::lround(s.height())))});
            height = std::max(height, m_pages[size_t(p)].height());
            width += m_pages[size_t(p)].width();
        }
        widest = std::max(widest, width);
        m_rows.push_back({y, y + height, first, last});
        y += height + margin;
        i = last + 1;
    }
    m_size = {std::max(viewportWidth, widest + 2 * margin), y};

    for (const Row& row : m_rows) {
        std::vector<int> order;
        for (int p = row.first; p <= row.last; ++p)
            order.push_back(p);
        if (options.rightToLeft)
            std::reverse(order.begin(), order.end());
        int width = 0;
        for (int p : order)
            width += m_pages[size_t(p)].width();
        // 表紙や最後の 1 ページは、見開きの正しい側に置く
        int x = (m_size.width() - width) / 2;
        if (options.spread != Spread::Single && order.size() == 1 && count > 1) {
            const bool cover = options.spread == Spread::FacingWithCover && order.front() == 0;
            const bool right = cover != options.rightToLeft;
            x = right ? m_size.width() / 2 : m_size.width() / 2 - width;
            x = std::clamp(x, 0, std::max(0, m_size.width() - width));
        }
        for (int p : order) {
            QRect& r = m_pages[size_t(p)];
            r.moveTo(x, row.top + (row.bottom - row.top - r.height()) / 2);
            x += r.width();
        }
    }
}

std::pair<int, int> PageLayout::pagesBetween(int top, int bottom) const
{
    const auto begin = std::partition_point(m_rows.begin(), m_rows.end(), [&](const Row& r) { return r.bottom < top; });
    const auto end = std::partition_point(begin, m_rows.end(), [&](const Row& r) { return r.top <= bottom; });
    if (begin == end)
        return {0, -1};
    return {begin->first, std::prev(end)->last};
}

const PageLayout::Row& PageLayout::rowAt(int y) const
{
    const auto it = std::partition_point(m_rows.begin(), m_rows.end(), [&](const Row& r) { return r.bottom < y; });
    return it == m_rows.end() ? m_rows.back() : *it;
}

int PageLayout::pageAt(int y) const { return m_rows.empty() ? 0 : rowAt(y).first; }

QTransform PageLayout::fromPage(int index) const
{
    const pdf::PageSize s = m_sizes[size_t(index)];
    const QRect r = page(index);
    QTransform t;
    t.translate(r.x(), r.y());
    t.scale(m_scale, m_scale);
    switch (m_rotation) {
    case 90: t.translate(s.height, 0); break;
    case 180: t.translate(s.width, s.height); break;
    case 270: t.translate(0, s.width); break;
    default: break;
    }
    t.rotate(m_rotation);
    return t;
}

double PageLayout::fitScale(const std::vector<pdf::PageSize>& sizes, const LayoutOptions& options, int page,
                            QSize viewport, int margin, bool wholePage)
{
    const auto [first, last] = rowOf(page, int(sizes.size()), options.spread);
    double width = 0, height = 0;
    for (int p = first; p <= last; ++p) {
        const QSizeF s = turned(sizes[size_t(p)], options.rotation);
        width += s.width();
        height = std::max(height, s.height());
    }
    // 見開きの 1 ページだけの段でも、2 ページ分の幅で考える
    if (options.spread != Spread::Single && first == last)
        width *= 2;
    double scale = std::max(1, viewport.width() - 2 * margin) / width;
    if (wholePage)
        scale = std::min(scale, std::max(1, viewport.height() - 2 * margin) / height);
    return scale;
}

} // namespace pagiseal::app
