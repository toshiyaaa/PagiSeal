#include "core/pdf/PageContent.h"

#include "core/pdf/TextTidy.h"
#include "core/pdf/Guard.h"
#include "core/pdf/Images.h"
#include "core/pdf/TextLayout.h"

#include <algorithm>
#include <cmath>
#include <list>
#include <numeric>

namespace pagiseal::pdf {

namespace {

struct Rule { // 縦か横の線
    float at, from, to;
};

struct Fill {
    fz_rect area;
    uint32_t color;
};

struct Glyph {
    const fz_stext_char* ch;
    fz_rect area;
};

struct Line {
    std::vector<Glyph> glyphs;
    fz_rect area = fz_empty_rect;
    int group = 0;
    bool vertical = false;
};

fz_point middle(const fz_rect& r) { return {(r.x0 + r.x1) / 2, (r.y0 + r.y1) / 2}; }

// 途切れた線や重なった線を 1 本にまとめる
std::vector<Rule> joined(std::vector<Rule> rules)
{
    std::sort(rules.begin(), rules.end(), [](const Rule& a, const Rule& b) { return a.at != b.at ? a.at < b.at : a.from < b.from; });
    std::vector<Rule> out;
    for (const Rule& r : rules) {
        bool used = false;
        for (Rule& o : out)
            if (std::fabs(o.at - r.at) < 1.6f && r.from < o.to + 2.5f && r.to > o.from - 2.5f) {
                o.from = std::min(o.from, r.from);
                o.to = std::max(o.to, r.to);
                used = true;
                break;
            }
        if (!used)
            out.push_back(r);
    }
    return out.size() == rules.size() ? out : joined(out);
}

std::vector<float> positions(std::vector<float> values)
{
    std::sort(values.begin(), values.end());
    std::vector<float> out;
    for (const float v : values)
        if (out.empty() || v - out.back() > 3)
            out.push_back(v);
    return out;
}

bool covered(const std::vector<Rule>& rules, float at, float from, float to)
{
    const float m = (from + to) / 2;
    return std::any_of(rules.begin(), rules.end(), [&](const Rule& r) { return std::fabs(r.at - at) < 3.5f && r.from < m && r.to > m; });
}

// 交わる線をまとめ、表にする
std::vector<ContentTable> findTables(const std::vector<Rule>& across, const std::vector<Rule>& down, const std::vector<Fill>& fills, std::vector<fz_rect>& squares)
{
    const size_t n = across.size() + down.size();
    std::vector<size_t> parent(n);
    std::iota(parent.begin(), parent.end(), size_t(0));
    const auto root = [&](size_t i) {
        while (parent[i] != i)
            i = parent[i] = parent[parent[i]];
        return i;
    };
    for (size_t i = 0; i < across.size(); ++i)
        for (size_t k = 0; k < down.size(); ++k) {
            const Rule &a = across[i], &d = down[k];
            if (d.at > a.from - 3 && d.at < a.to + 3 && a.at > d.from - 3 && a.at < d.to + 3)
                parent[root(i)] = root(across.size() + k);
        }
    std::vector<ContentTable> tables;
    for (size_t g = 0; g < n; ++g) {
        if (root(g) != g)
            continue;
        std::vector<Rule> h, v;
        std::vector<float> xs, ys;
        for (size_t i = 0; i < n; ++i) {
            if (root(i) != g)
                continue;
            if (i < across.size()) {
                h.push_back(across[i]);
                ys.push_back(across[i].at);
                xs.insert(xs.end(), {across[i].from, across[i].to});
            } else {
                const Rule& r = down[i - across.size()];
                v.push_back(r);
                xs.push_back(r.at);
                ys.insert(ys.end(), {r.from, r.to});
            }
        }
        if (h.empty() || v.empty())
            continue;
        ContentTable t;
        t.xs = positions(xs);
        t.ys = positions(ys);
        const int columns = int(t.xs.size()) - 1, rows = int(t.ys.size()) - 1;
        if (columns == 1 && rows == 1) { // 1 マスだけなら表ではない。小さければ、チェック欄かもしれない
            const float w = t.xs[1] - t.xs[0], height = t.ys[1] - t.ys[0];
            if (w <= 20 && height <= 20 && std::fabs(w - height) <= 3)
                squares.push_back({t.xs[0], t.ys[0], t.xs[1], t.ys[1]});
        }
        if (columns < 1 || rows < 1 || columns * rows < 2 || columns > 200 || rows > 500)
            continue;
        t.area = {t.xs.front(), t.ys.front(), t.xs.back(), t.ys.back()};
        std::vector<char> taken(size_t(columns) * size_t(rows));
        const auto at = [&](int r, int c) -> char& { return taken[size_t(r) * size_t(columns) + size_t(c)]; };
        for (int r = 0; r < rows; ++r)
            for (int c = 0; c < columns; ++c) {
                if (at(r, c))
                    continue;
                ContentCell cell{r, c, 1, 1, {}, -1, {}};
                const auto x = [&](int i) { return t.xs[size_t(i)]; };
                const auto y = [&](int i) { return t.ys[size_t(i)]; };
                while (c + cell.columns < columns && !at(r, c + cell.columns) && !covered(v, x(c + cell.columns), y(r), y(r + 1)))
                    ++cell.columns;
                for (bool open = true; open && r + cell.rows < rows;) {
                    for (int k = c; k < c + cell.columns && open; ++k)
                        open = !covered(h, y(r + cell.rows), x(k), x(k + 1));
                    for (int k = c + 1; k < c + cell.columns && open; ++k)
                        open = !covered(v, x(k), y(r + cell.rows), y(r + cell.rows + 1));
                    if (open)
                        ++cell.rows;
                }
                for (int i = r; i < r + cell.rows; ++i)
                    for (int k = c; k < c + cell.columns; ++k)
                        at(i, k) = 1;
                cell.area = {x(c), y(r), x(c + cell.columns), y(r + cell.rows)};
                for (const Fill& f : fills)
                    if (fz_is_point_inside_rect(middle(cell.area), f.area) && f.area.x0 < cell.area.x0 + 4 && f.area.x1 > cell.area.x1 - 4
                        && f.area.x1 - f.area.x0 < t.area.x1 - t.area.x0 + 8 && f.area.y1 - f.area.y0 < t.area.y1 - t.area.y0 + 8)
                        cell.fill = f.color == 0xFFFFFF ? -1 : int64_t(f.color);
                t.cells.push_back(std::move(cell));
            }
        if (t.cells.size() >= 2)
            tables.push_back(std::move(t));
    }
    // 外枠だけの線の中に表があるときなど、重なったら細かい方を使う
    std::sort(tables.begin(), tables.end(), [](const auto& a, const auto& b) { return a.cells.size() > b.cells.size(); });
    for (size_t i = 0; i < tables.size(); ++i)
        for (size_t k = tables.size(); k-- > i + 1;)
            if (!fz_is_empty_rect(fz_intersect_rect(tables[i].area, tables[k].area)))
                tables.erase(tables.begin() + std::ptrdiff_t(k));
    return tables;
}

class Analyzer {
public:
    explicit Analyzer(fz_context* c) : m_ctx(c) {}

    std::vector<TextSpan> spansOf(const std::vector<Glyph>& glyphs) const
    {
        std::vector<TextSpan> spans;
        const Glyph* before = nullptr;
        for (const Glyph& g : glyphs) {
            const bool space = g.ch->c == ' ';
            if (before && !space && !spans.empty()) {
                const float gap = g.area.x0 - before->area.x1, em = g.ch->size;
                std::string& t = spans.back().text;
                const bool spaced = !t.empty() && t.back() == ' ';
                if (gap > std::max(12.f, em * 1.8f)) {
                    if (spaced)
                        t.pop_back();
                    t += '\t';
                } else if (gap > em * 0.75f && (g.ch->c > 0x2E80 || before->ch->c > 0x2E80)) {
                    if (spaced)
                        t.pop_back();
                    t += "\u3000"; // 全角の空き
                } else if (gap > em * 0.3f && !spaced) {
                    t += ' ';
                }
            }
            if (!space)
                before = &g;
            TextSpan s;
            s.font = fz_font_name(m_ctx, g.ch->font);
            if (s.font.size() > 7 && s.font[6] == '+')
                s.font.erase(0, 7);
            s.size = std::round(g.ch->size * 2) / 2;
            s.color = g.ch->argb & 0xFFFFFF;
            s.bold = (g.ch->flags & FZ_STEXT_BOLD) || fz_font_is_bold(m_ctx, g.ch->font);
            s.italic = fz_font_is_italic(m_ctx, g.ch->font);
            s.underline = g.ch->flags & FZ_STEXT_UNDERLINE;
            s.strike = g.ch->flags & FZ_STEXT_STRIKEOUT;
            s.serif = isSerif(s.font, fz_font_is_serif(m_ctx, g.ch->font) != 0);
            if (spans.empty() ? !space : !(spans.back().sameStyle(s) || space))
                spans.push_back(s);
            if (!spans.empty())
                appendUtf8(spans.back().text, g.ch->c);
        }
        while (!spans.empty()) {
            std::string& t = spans.back().text;
            while (!t.empty() && (t.back() == ' ' || t.back() == '\t'))
                t.pop_back();
            if (!t.empty())
                break;
            spans.pop_back();
        }
        return spans;
    }

    // 同じまとまりの行を、1 つの段落にする。box は、そろえ方を調べるための左右の端
    std::vector<ContentParagraph> paragraphsOf(const std::vector<Line>& lines, fz_rect box) const
    {
        std::vector<ContentParagraph> out;
        for (size_t i = 0; i < lines.size();) {
            size_t end = i + 1;
            while (end < lines.size() && lines[end].group == lines[i].group)
                ++end;
            ContentParagraph p;
            p.area = fz_empty_rect;
            p.vertical = lines[i].vertical;
            float left = 1e9f;
            for (size_t k = i; k < end; ++k) {
                if (auto spans = spansOf(lines[k].glyphs); !spans.empty())
                    p.lines.push_back(std::move(spans));
                p.area = fz_union_rect(p.area, lines[k].area);
                if (k > i)
                    left = std::min(left, lines[k].area.x0);
            }
            if (end - i > 1) {
                p.firstIndent = lines[i].area.x0 - left;
                p.pitch = (lines[end - 1].area.y1 - lines[i].area.y1) / float(end - i - 1);
            }
            const float before = p.area.x0 - box.x0, after = box.x1 - p.area.x1, width = p.area.x1 - p.area.x0;
            const bool tabs = !p.lines.empty() && std::any_of(p.lines[0].begin(), p.lines[0].end(), [](const TextSpan& s) { return s.text.find('\t') != std::string::npos; });
            if (!p.vertical && end - i == 1 && !tabs && width < (box.x1 - box.x0) * 0.85f) {
                if (before > 12 && std::fabs(before - after) < std::max(4.f, (before + after) * 0.06f))
                    p.align = Align::Center;
                else if (before > 12 && after < 5 && before > after * 4)
                    p.align = Align::Right;
            }
            if (!p.lines.empty())
                out.push_back(std::move(p));
            i = end;
        }
        return out;
    }

private:
    fz_context* m_ctx;
};

// 罫線のない表：3 行以上続けて、大きく離れた 2 つ以上の項目が、同じ位置に並ぶところ
std::vector<ContentTable> guessTables(const std::vector<Line>& lines)
{
    struct Piece {
        fz_rect area;
    };
    std::vector<std::pair<float, std::vector<Piece>>> rows;
    std::vector<const Line*> sorted;
    for (const Line& l : lines)
        if (!l.vertical && !l.glyphs.empty())
            sorted.push_back(&l);
    std::sort(sorted.begin(), sorted.end(), [](const Line* a, const Line* b) { return middle(a->area).y < middle(b->area).y; });
    for (const Line* l : sorted) {
        std::vector<Piece> pieces;
        for (const Glyph& g : l->glyphs) {
            if (g.ch->c == ' ')
                continue;
            if (pieces.empty() || g.area.x0 - pieces.back().area.x1 > std::max(9.f, g.ch->size * 1.2f))
                pieces.push_back({g.area});
            pieces.back().area = fz_union_rect(pieces.back().area, g.area);
        }
        const float y = middle(l->area).y, h = l->area.y1 - l->area.y0;
        if (rows.empty() || y - rows.back().first > h * 0.5f)
            rows.push_back({y, {}});
        rows.back().second.insert(rows.back().second.end(), pieces.begin(), pieces.end());
    }
    std::vector<ContentTable> tables;
    for (size_t i = 0; i < rows.size();) {
        size_t end = i;
        float pitch = 0;
        while (end < rows.size() && rows[end].second.size() >= 2) {
            if (end > i) {
                const float step = rows[end].first - rows[end - 1].first;
                if (pitch > 0 && step > pitch * 1.8f)
                    break;
                pitch = std::max(pitch, step);
            }
            ++end;
        }
        if (end - i < 3) {
            i = std::max(end, i + 1);
            continue;
        }
        // すべての行で空いている縦のすき間を、列の境目にする
        std::vector<std::pair<float, float>> ink;
        fz_rect area = fz_empty_rect;
        for (size_t r = i; r < end; ++r)
            for (const Piece& p : rows[r].second) {
                ink.push_back({p.area.x0, p.area.x1});
                area = fz_union_rect(area, p.area);
            }
        std::sort(ink.begin(), ink.end());
        ContentTable t;
        t.ruled = false;
        t.xs.push_back(area.x0 - 2);
        float reach = ink.front().second;
        for (const auto& [from, to] : ink) {
            if (from - reach > 5)
                t.xs.push_back((from + reach) / 2);
            reach = std::max(reach, to);
        }
        t.xs.push_back(area.x1 + 2);
        t.ys.push_back(area.y0 - 1);
        for (size_t r = i + 1; r < end; ++r)
            t.ys.push_back((rows[r - 1].first + rows[r].first) / 2);
        t.ys.push_back(area.y1 + 1);
        t.area = {t.xs.front(), t.ys.front(), t.xs.back(), t.ys.back()};
        if (t.xs.size() >= 3) {
            for (int r = 0; r + 1 < int(t.ys.size()); ++r)
                for (int c = 0; c + 1 < int(t.xs.size()); ++c)
                    t.cells.push_back({r, c, 1, 1, {t.xs[size_t(c)], t.ys[size_t(r)], t.xs[size_t(c) + 1], t.ys[size_t(r) + 1]}, -1, {}});
            tables.push_back(std::move(t));
        }
        i = end;
    }
    return tables;
}

} // namespace

bool TextSpan::sameStyle(const TextSpan& o) const
{
    return font == o.font && size == o.size && color == o.color && bold == o.bold && italic == o.italic && underline == o.underline && strike == o.strike;
}

std::string ContentParagraph::text() const
{
    std::string all;
    for (const auto& line : lines) {
        std::string s;
        for (const TextSpan& span : line)
            s += span.text;
        // 英語の行は、つなぐときに空白を入れる
        if (!all.empty() && !s.empty() && static_cast<unsigned char>(all.back()) < 0x80 && static_cast<unsigned char>(s[0]) < 0x80)
            all += ' ';
        all += s;
    }
    return all;
}

std::string ContentCell::text() const
{
    std::string all;
    for (const ContentParagraph& p : paragraphs) {
        if (!all.empty())
            all += '\n';
        all += p.text();
    }
    return all;
}

PageContent analyzePage(const Document& document, int number, bool images, bool guess)
{
    fz_context* c = document.ctx();
    PageContent content;
    content.size = document.pageSizes()[size_t(number)];
    StextHandle text(c);
    guard(c, [&] {
        fz_stext_options options{};
        options.flags = FZ_STEXT_PRESERVE_WHITESPACE | FZ_STEXT_COLLECT_VECTORS | FZ_STEXT_COLLECT_STYLES | FZ_STEXT_CLIP;
        text.ref() = fz_new_stext_page_from_page_number(c, &document.pdf()->super, number, &options);
        tidyText(text.get());
    });
    std::vector<Rule> across, down;
    std::vector<Fill> fills;
    std::vector<fz_rect> squares; // 小さな四角の枠
    for (const fz_stext_block* b = text->first_block; b; b = b->next) {
        if (b->type != FZ_STEXT_BLOCK_VECTOR || (b->u.v.argb >> 24) < 16)
            continue;
        const fz_rect r = b->bbox;
        const float w = r.x1 - r.x0, h = r.y1 - r.y0;
        const uint32_t color = b->u.v.argb & 0xFFFFFF;
        if (h <= 3 && w > 6) {
            if (color != 0xFFFFFF)
                across.push_back({(r.y0 + r.y1) / 2, r.x0, r.x1});
        } else if (w <= 3 && h > 6) {
            if (color != 0xFFFFFF)
                down.push_back({(r.x0 + r.x1) / 2, r.y0, r.y1});
        } else if (w > 6 && h > 6 && (b->u.v.flags & FZ_STEXT_VECTOR_IS_RECTANGLE)) {
            if (b->u.v.flags & FZ_STEXT_VECTOR_IS_STROKED) {
                across.insert(across.end(), {{r.y0, r.x0, r.x1}, {r.y1, r.x0, r.x1}});
                down.insert(down.end(), {{r.x0, r.y0, r.y1}, {r.x1, r.y0, r.y1}});
            } else {
                fills.push_back({r, color});
            }
        }
    }
    content.tables = findTables(joined(across), joined(down), fills, squares);

    std::vector<Line> lines;
    int group = 0;
    for (const auto& g : groupParagraphs(text.get())) {
        ++group;
        for (const fz_stext_line* l : g) {
            Line line;
            line.group = group;
            line.vertical = l->wmode != 0;
            for (const fz_stext_char* ch = l->first_char; ch; ch = ch->next) {
                const fz_rect r = fz_rect_from_quad(ch->quad);
                line.glyphs.push_back({ch, r});
                line.area = fz_union_rect(line.area, r);
            }
            if (!line.glyphs.empty())
                lines.push_back(std::move(line));
        }
    }
    // 文の前にある小さな四角（チェック欄）は、□ や ☑ の文字にする
    std::list<fz_stext_char> boxes;
    for (const fz_rect& square : squares) {
        // 郵便番号の枠のように、並んで表のマスになっているものは除く
        if (std::any_of(content.tables.begin(), content.tables.end(), [&](const ContentTable& t) {
                return std::any_of(t.cells.begin(), t.cells.end(), [&](const ContentCell& cell) {
                    return fz_is_point_inside_rect(middle(square), cell.area) && cell.area.x1 - cell.area.x0 < square.x1 - square.x0 + 4
                        && cell.area.y1 - cell.area.y0 < square.y1 - square.y0 + 4;
                });
            }))
            continue;
        bool checked = false;
        for (Line& l : lines)
            checked = std::erase_if(l.glyphs, [&](const Glyph& g) { return fz_is_point_inside_rect(middle(g.area), square); }) > 0 || checked;
        std::erase_if(lines, [](const Line& l) { return l.glyphs.empty(); });
        Line* next = nullptr;
        for (Line& l : lines)
            if (!l.vertical && l.area.y0 < (square.y0 + square.y1) / 2 && l.area.y1 > (square.y0 + square.y1) / 2 && l.area.x0 > square.x1 - 2
                && l.area.x0 - square.x1 < 2 * l.glyphs[0].ch->size && (!next || l.area.x0 < next->area.x0))
                next = &l;
        if (!next)
            continue;
        fz_stext_char& box = boxes.emplace_back(*next->glyphs[0].ch);
        box.c = checked ? 0x2611 : 0x25A1;
        box.next = nullptr;
        box.origin.x = square.x0;
        box.quad = fz_quad_from_rect({square.x0, next->area.y0, square.x1, next->area.y1});
        next->glyphs.insert(next->glyphs.begin(), {&box, fz_rect_from_quad(box.quad)});
        next->area = fz_union_rect(next->area, fz_rect_from_quad(box.quad));
    }
    // 「(1)」と本文のように、同じ高さで近くに続く行は 1 つにする
    for (size_t i = 0; i + 1 < lines.size();) {
        Line &a = lines[i], &b = lines[i + 1];
        const float em = a.glyphs[0].ch->size, gap = b.area.x0 - a.area.x1;
        if (a.group != b.group && !a.vertical && !b.vertical && std::fabs(a.glyphs[0].ch->origin.y - b.glyphs[0].ch->origin.y) < 0.3f * em
            && a.area.x1 - a.area.x0 < 5 * em && gap > 0 && gap < 3 * em && (i == 0 || lines[i - 1].group != a.group)
            && std::none_of(down.begin(), down.end(), [&](const Rule& r) { return r.at > a.area.x1 - 1 && r.at < b.area.x0 + 1 && r.from < a.area.y1 && r.to > a.area.y0; })) {
            b.glyphs.insert(b.glyphs.begin(), a.glyphs.begin(), a.glyphs.end());
            b.area = fz_union_rect(a.area, b.area);
            lines.erase(lines.begin() + std::ptrdiff_t(i));
        } else {
            ++i;
        }
    }
    const Analyzer analyzer(c);
    if (guess) {
        std::vector<Line> outside;
        std::copy_if(lines.begin(), lines.end(), std::back_inserter(outside), [&](const Line& l) {
            return std::none_of(content.tables.begin(), content.tables.end(), [&](const ContentTable& t) { return fz_is_point_inside_rect(middle(l.area), t.area); });
        });
        for (ContentTable& t : guessTables(outside))
            content.tables.push_back(std::move(t));
    }
    // 表の中の文字を、1 文字ずつセルに分ける
    for (ContentTable& t : content.tables) {
        std::vector<std::vector<Line>> inside(t.cells.size());
        for (Line& l : lines) {
            std::vector<Glyph> rest;
            int lastCell = -1;
            for (const Glyph& g : l.glyphs) {
                const fz_point p = middle(g.area);
                int at = -1;
                if (fz_is_point_inside_rect(p, t.area))
                    for (size_t i = 0; i < t.cells.size() && at < 0; ++i)
                        if (fz_is_point_inside_rect(p, t.cells[i].area))
                            at = int(i);
                if (at < 0) {
                    rest.push_back(g);
                    lastCell = -1;
                    continue;
                }
                if (at != lastCell) {
                    if (g.ch->c == ' ')
                        continue;
                    inside[size_t(at)].push_back({{}, fz_empty_rect, l.group, l.vertical});
                }
                lastCell = at;
                Line& target = inside[size_t(at)].back();
                target.glyphs.push_back(g);
                if (g.ch->c != ' ')
                    target.area = fz_union_rect(target.area, g.area);
            }
            if (rest.size() != l.glyphs.size()) {
                l.glyphs = std::move(rest);
                l.area = fz_empty_rect;
                for (const Glyph& g : l.glyphs)
                    l.area = fz_union_rect(l.area, g.area);
            }
        }
        std::erase_if(lines, [](const Line& l) { return l.glyphs.empty(); });
        for (size_t i = 0; i < t.cells.size(); ++i) {
            std::stable_sort(inside[i].begin(), inside[i].end(), [](const Line& a, const Line& b) { return a.area.y0 < b.area.y0 - 3; });
            t.cells[i].paragraphs = analyzer.paragraphsOf(inside[i], fz_expand_rect(t.cells[i].area, -2));
            for (ContentParagraph& p : t.cells[i].paragraphs) // 下の罫線を、文字の下線とみなさない
                for (auto& line : p.lines)
                    for (TextSpan& s : line)
                        s.underline = s.underline && !t.ruled;
        }
    }
    fz_rect body = fz_empty_rect;
    for (const Line& l : lines)
        body = fz_union_rect(body, l.area);
    for (const ContentTable& t : content.tables)
        body = fz_union_rect(body, t.area);
    // 紙面の中央と本文の中央が大きく違わなければ、左右の余白が同じとみなす
    const float margin = std::min(body.x0, content.size.width - body.x1);
    fz_rect box = body;
    if (margin > 0 && margin < content.size.width * 0.3f)
        box.x0 = margin, box.x1 = content.size.width - margin;
    content.paragraphs = analyzer.paragraphsOf(lines, box);
    std::sort(content.tables.begin(), content.tables.end(), [](const auto& a, const auto& b) { return a.area.y0 < b.area.y0; });

    if (images)
        for (const PageImage& i : listImages(document, number)) {
            if (i.width < 2 || i.height < 2)
                continue;
            ContentImage image;
            image.area = i.area;
            image.file = exportImage(document, number, i.index, &image.extension);
            content.images.push_back(std::move(image));
        }
    return content;
}

} // namespace pagiseal::pdf
