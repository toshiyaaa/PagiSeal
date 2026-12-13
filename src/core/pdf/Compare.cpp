#include "core/pdf/Compare.h"

#include "core/pdf/Guard.h"
#include "core/pdf/TextLayout.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace pagiseal::pdf {

namespace {

struct Letter {
    char32_t code;
    int page;
    fz_rect area;
};

using Matches = std::vector<std::pair<int, int>>; // 同じとみなした要素の組

// 2 つの並びの、共通の部分を求める（Myers の方法）。違いが多すぎるときは false
template <class T>
bool match(const std::vector<T>& a, int a0, int a1, const std::vector<T>& b, int b0, int b1, int limit, Matches& out)
{
    while (a0 < a1 && b0 < b1 && a[size_t(a0)] == b[size_t(b0)])
        out.push_back({a0++, b0++});
    Matches tail;
    while (a1 > a0 && b1 > b0 && a[size_t(a1 - 1)] == b[size_t(b1 - 1)])
        tail.push_back({--a1, --b1});
    const int n = a1 - a0, m = b1 - b0;
    bool good = true;
    if (n > 0 && m > 0) {
        const int most = std::min(n + m, limit);
        std::vector<std::vector<int>> trace;
        std::vector<int> v(size_t(2 * most + 3));
        const int middle = most + 1;
        int found = -1;
        for (int d = 0; d <= most && found < 0; ++d) {
            trace.push_back({v.begin() + (middle - d - 1), v.begin() + (middle + d + 2)});
            for (int k = -d; k <= d; k += 2) {
                int x = k == -d || (k != d && v[size_t(middle + k - 1)] < v[size_t(middle + k + 1)]) ? v[size_t(middle + k + 1)] : v[size_t(middle + k - 1)] + 1;
                int y = x - k;
                while (x < n && y < m && a[size_t(a0 + x)] == b[size_t(b0 + y)])
                    ++x, ++y;
                v[size_t(middle + k)] = x;
                if (x >= n && y >= m) {
                    found = d;
                    break;
                }
            }
        }
        good = found >= 0;
        if (good) {
            Matches inside;
            int x = n, y = m;
            for (int d = found; d >= 0; --d) {
                const std::vector<int>& t = trace[size_t(d)]; // k = -d-1 から
                const auto at = [&](int k) { return t[size_t(k + d + 1)]; };
                const int k = x - y;
                const int pk = k == -d || (k != d && at(k - 1) < at(k + 1)) ? k + 1 : k - 1;
                const int px = d == 0 ? 0 : at(pk), py = d == 0 ? 0 : px - pk;
                while (x > px && y > py && x > 0 && y > 0 && a[size_t(a0 + x - 1)] == b[size_t(b0 + y - 1)]) {
                    --x, --y;
                    inside.push_back({a0 + x, b0 + y});
                }
                x = px, y = py;
            }
            out.insert(out.end(), inside.rbegin(), inside.rend());
        }
    }
    out.insert(out.end(), tail.rbegin(), tail.rend());
    return good;
}

// 隣り合う文字の枠を、行ごとにまとめる
std::vector<fz_rect> areasOf(const std::vector<Letter>& letters, int from, int to)
{
    std::vector<fz_rect> areas;
    for (int i = from; i < to; ++i) {
        const fz_rect& r = letters[size_t(i)].area;
        if (letters[size_t(i)].page != letters[size_t(from)].page)
            break; // 次のページの分は、別の違いとして数える
        if (!areas.empty() && std::fabs(areas.back().y0 - r.y0) < 3 && r.x0 - areas.back().x1 < 12 && r.x0 > areas.back().x0 - 1)
            areas.back() = fz_union_rect(areas.back(), r);
        else
            areas.push_back(r);
    }
    return areas;
}

std::string textOf(const std::vector<Letter>& letters, int from, int to)
{
    std::string s;
    for (int i = from; i < to; ++i)
        appendUtf8(s, int(letters[size_t(i)].code));
    return s;
}

std::vector<Letter> lettersOf(const Document& document, std::vector<int>& starts)
{
    std::vector<Letter> all;
    for (int i = 0; i < document.pageCount(); ++i) {
        starts.push_back(int(all.size()));
        for (const TextChar& ch : document.textChars(i))
            if (ch.code > 0x20 && ch.code != 0x3000 && ch.code != 0xA0)
                all.push_back({ch.code, i, fz_rect_from_quad(ch.quad)});
    }
    starts.push_back(int(all.size()));
    return all;
}

// 見た目の違う場所を、まとまりごとに返す
std::vector<fz_rect> lookChanges(const Document& a, int pageA, const Document& b, int pageB)
{
    constexpr float kDpi = 72;
    constexpr int kBlock = 8;
    const Image x = a.render(pageA, kDpi), y = b.render(pageB, kDpi);
    if (std::abs(x.width - y.width) > 2 || std::abs(x.height - y.height) > 2)
        return {{0, 0, float(y.width), float(y.height)}};
    const int w = std::min(x.width, y.width), h = std::min(x.height, y.height), columns = (w + kBlock - 1) / kBlock, rows = (h + kBlock - 1) / kBlock;
    std::vector<int> sum(size_t(columns) * size_t(rows));
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) {
            const unsigned char *p = &x.rgb[(size_t(j) * size_t(x.width) + size_t(i)) * 3], *q = &y.rgb[(size_t(j) * size_t(y.width) + size_t(i)) * 3];
            const int d = std::max({std::abs(p[0] - q[0]), std::abs(p[1] - q[1]), std::abs(p[2] - q[2])});
            if (d > 40)
                sum[size_t(j / kBlock) * size_t(columns) + size_t(i / kBlock)] += d;
        }
    std::vector<fz_rect> areas;
    for (int r = 0; r < rows; ++r)
        for (int c = 0; c < columns; ++c) {
            if (sum[size_t(r) * size_t(columns) + size_t(c)] < 300)
                continue;
            fz_rect box{float(c * kBlock), float(r * kBlock), float((c + 1) * kBlock), float((r + 1) * kBlock)};
            // 近くの違いは 1 つにまとめる
            for (bool grown = true; grown;) {
                grown = false;
                for (size_t i = areas.size(); i-- > 0;)
                    if (!fz_is_empty_rect(fz_intersect_rect(fz_expand_rect(areas[i], 10), box))) {
                        box = fz_union_rect(box, areas[i]);
                        areas.erase(areas.begin() + std::ptrdiff_t(i));
                        grown = true;
                    }
            }
            areas.push_back(box);
        }
    return areas;
}

} // namespace

std::vector<Change> compareDocuments(const Document& before, const Document& after, const std::function<bool(int)>& progress)
{
    std::vector<int> startsA, startsB;
    const std::vector<Letter> a = lettersOf(before, startsA), b = lettersOf(after, startsB);
    if (progress && !progress(30))
        return {};
    // はじめにページごとの文字を比べ、同じページを対応させる。その間だけを 1 文字ずつ比べる
    const auto pagesOf = [](const std::vector<Letter>& letters, const std::vector<int>& starts) {
        std::vector<std::u32string> pages;
        for (size_t i = 0; i + 1 < starts.size(); ++i) {
            std::u32string s;
            for (int k = starts[i]; k < starts[i + 1]; ++k)
                s += letters[size_t(k)].code;
            pages.push_back(std::move(s));
        }
        return pages;
    };
    const std::vector<std::u32string> pagesA = pagesOf(a, startsA), pagesB = pagesOf(b, startsB);
    Matches pages;
    match(pagesA, 0, int(pagesA.size()), pagesB, 0, int(pagesB.size()), 4000, pages);
    std::erase_if(pages, [&](const auto& p) { return pagesA[size_t(p.first)].empty() && pages.size() < pagesA.size(); });

    std::vector<char32_t> codesA, codesB;
    for (const Letter& l : a)
        codesA.push_back(l.code);
    for (const Letter& l : b)
        codesB.push_back(l.code);
    std::vector<Change> changes;
    const auto add = [&](int a0, int a1, int b0, int b1) {
        // ページをまたぐ違いは、ページごとに分ける
        while (a0 < a1 || b0 < b1) {
            int ea = a0, eb = b0;
            while (ea < a1 && a[size_t(ea)].page == a[size_t(a0)].page)
                ++ea;
            while (eb < b1 && b[size_t(eb)].page == b[size_t(b0)].page)
                ++eb;
            Change c;
            c.kind = a0 == ea ? ChangeKind::Added : b0 == eb ? ChangeKind::Removed : ChangeKind::Replaced;
            c.oldText = textOf(a, a0, ea);
            c.newText = textOf(b, b0, eb);
            c.oldAreas = areasOf(a, a0, ea);
            c.newAreas = areasOf(b, b0, eb);
            // 片方にしかないときも、もう片方のおよその場所を示す
            c.oldPage = a0 < ea ? a[size_t(a0)].page : !a.empty() ? a[size_t(std::min(a0, int(a.size()) - 1))].page : -1;
            c.newPage = b0 < eb ? b[size_t(b0)].page : !b.empty() ? b[size_t(std::min(b0, int(b.size()) - 1))].page : -1;
            changes.push_back(std::move(c));
            a0 = ea, b0 = eb;
        }
    };
    int pa = 0, pb = 0;
    pages.push_back({int(pagesA.size()), int(pagesB.size())});
    for (const auto& [x, y] : pages) {
        const int a0 = startsA[size_t(pa)], a1 = startsA[size_t(x)], b0 = startsB[size_t(pb)], b1 = startsB[size_t(y)];
        Matches same;
        if (match(codesA, a0, a1, codesB, b0, b1, 6000, same)) {
            // 1〜2 文字だけの偶然の一致は、違いの中に含める（読みやすくするため）
            for (size_t i = 0; i < same.size();) {
                size_t end = i + 1;
                while (end < same.size() && same[end].first == same[end - 1].first + 1 && same[end].second == same[end - 1].second + 1)
                    ++end;
                const bool edge = (same[i].first == a0 && same[i].second == b0) || (same[end - 1].first == a1 - 1 && same[end - 1].second == b1 - 1);
                if (end - i <= 2 && !edge) {
                    const int before_ = i ? same[i - 1].first : a0, gap = same[i].first - before_;
                    if (gap > 2 || (i && same[i].second - same[i - 1].second > 3)) {
                        same.erase(same.begin() + std::ptrdiff_t(i), same.begin() + std::ptrdiff_t(end));
                        continue;
                    }
                }
                i = end;
            }
        }
        int ca = a0, cb = b0;
        for (const auto& [i, k] : same) {
            if (i > ca || k > cb)
                add(ca, i, cb, k);
            ca = i + 1, cb = k + 1;
        }
        if (ca < a1 || cb < b1)
            add(ca, a1, cb, b1);
        pa = x + 1, pb = y + 1;
        if (progress && !progress(30 + int(30.f * float(y) / float(std::max<size_t>(1, pagesB.size())))))
            return {};
    }
    pages.pop_back();
    // 文字が同じページは、見た目も比べる
    for (size_t i = 0; i < pages.size(); ++i) {
        const std::vector<fz_rect> areas = lookChanges(before, pages[i].first, after, pages[i].second);
        for (const fz_rect& r : areas)
            changes.push_back({ChangeKind::Look, pages[i].first, pages[i].second, {}, {}, {r}, {r}});
        if (progress && !progress(60 + int(40 * (i + 1) / pages.size())))
            return {};
    }
    std::stable_sort(changes.begin(), changes.end(), [](const Change& x, const Change& y) { return x.newPage < y.newPage; });
    return changes;
}

} // namespace pagiseal::pdf
