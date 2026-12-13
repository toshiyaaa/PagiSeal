#include "core/pdf/Convert.h"

#include "core/pdf/Guard.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <random>

namespace fs = std::filesystem;

namespace pagiseal::pdf {

namespace {

using Files = std::vector<std::pair<std::string, std::string>>; // zip の中の名前と中身

std::string esc(const std::string& s)
{
    std::string out;
    for (const char ch : s)
        switch (ch) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        default:
            if (static_cast<unsigned char>(ch) >= 0x20 || ch == '\t' || ch == '\n')
                out += ch;
        }
    return out;
}

std::string num(double v) { return std::to_string(std::lround(v)); }
std::string twips(double pt) { return num(pt * 20); }
std::string emu(double pt) { return num(pt * 12700); }
std::string hex(uint32_t color)
{
    char s[8];
    std::snprintf(s, sizeof s, "%06X", color & 0xFFFFFF);
    return s;
}

// Office にある日本語フォントのうち、元の書体に近いもの
std::string officeFont(const TextSpan& s) { return s.serif ? "MS Mincho" : "Yu Gothic"; }
std::string latinFont(const TextSpan& s) { return s.serif ? "Times New Roman" : "Yu Gothic"; }

const char* kXml = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n";

std::string relations(const std::vector<std::pair<std::string, std::string>>& items)
{
    std::string s = std::string(kXml) + "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">";
    for (size_t i = 0; i < items.size(); ++i)
        s += "<Relationship Id=\"rId" + std::to_string(i + 1) + "\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/" + items[i].first
           + "\" Target=\"" + items[i].second + "\"/>";
    return s + "</Relationships>";
}

std::string contentTypes(const std::vector<std::pair<std::string, std::string>>& parts)
{
    std::string s = std::string(kXml) + "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
        "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/>"
        "<Default Extension=\"png\" ContentType=\"image/png\"/><Default Extension=\"jpg\" ContentType=\"image/jpeg\"/>";
    for (const auto& [name, type] : parts)
        s += "<Override PartName=\"/" + name + "\" ContentType=\"application/vnd.openxmlformats-officedocument." + type + "+xml\"/>";
    return s + "</Types>";
}

std::string imageBytes(const ContentImage& i) { return {i.file.begin(), i.file.end()}; }

// ---- Word ----

class WordWriter {
public:
    void add(const PageContent& page, bool last)
    {
        struct Item {
            float y0, y1;
            const ContentParagraph* paragraph;
            const ContentTable* table;
        };
        std::vector<Item> items;
        for (const ContentParagraph& p : page.paragraphs)
            items.push_back({p.area.y0, p.area.y1, &p, nullptr});
        // 段組みのページは、読む順のまま並べる
        bool columns = false;
        for (const ContentParagraph& a : page.paragraphs)
            for (const ContentParagraph& b : page.paragraphs)
                columns = columns || (&a != &b && a.lines.size() > 2 && b.lines.size() > 2 && a.area.x1 < b.area.x0 && std::min(a.area.y1, b.area.y1) - std::max(a.area.y0, b.area.y0) > 20);
        for (const ContentTable& t : page.tables) {
            auto at = items.end();
            if (columns)
                at = std::find_if(items.begin(), items.end(), [&](const Item& i) { return i.y0 > t.area.y0; });
            items.insert(at, {t.area.y0, t.area.y1, nullptr, &t});
        }
        if (!columns)
            std::stable_sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.y0 + a.y1 < b.y0 + b.y1 && !(std::fabs(a.y0 - b.y0) < 3 && std::fabs(a.y1 - b.y1) < 3); });

        fz_rect body{page.size.width * 0.1f, 36, page.size.width * 0.9f, page.size.height - 36};
        if (!items.empty()) {
            body = fz_empty_rect;
            for (const Item& i : items)
                body = fz_union_rect(body, i.paragraph ? i.paragraph->area : i.table->area);
        }
        m_left = std::clamp(body.x0, 0.f, page.size.width * 0.4f);
        m_right = std::max(std::min(m_left, page.size.width - body.x1), 0.f);
        m_width = page.size.width;
        const float top = std::clamp(body.y0 - 2, 0.f, page.size.height * 0.6f);

        std::string anchors;
        for (const ContentImage& i : page.images)
            anchors += picture(i, page.size);
        if (!anchors.empty())
            m_body += "<w:p><w:pPr><w:spacing w:before=\"0\" w:after=\"0\" w:line=\"20\" w:lineRule=\"exact\"/></w:pPr>" + anchors + "</w:p>";
        float y = top;
        bool afterTable = false;
        for (size_t i = 0; i < items.size(); ++i) {
            const Item& item = items[i];
            const float gap = std::clamp(item.y0 - y, 0.f, page.size.height);
            if (item.table) {
                if (gap > 1 || afterTable)
                    m_body += "<w:p><w:pPr><w:spacing w:before=\"0\" w:after=\"0\" w:line=\"" + twips(std::max(1.f, gap)) + "\" w:lineRule=\"exact\"/></w:pPr></w:p>";
                table(*item.table);
                afterTable = true;
            } else {
                // 同じ高さに並ぶ段落は、タブで区切って 1 つにする
                std::vector<const ContentParagraph*> row{item.paragraph};
                while (!columns && i + 1 < items.size() && items[i + 1].paragraph && item.paragraph->lines.size() == 1 && items[i + 1].paragraph->lines.size() == 1
                       && std::fabs(items[i + 1].y0 + items[i + 1].y1 - item.y0 - item.y1) < (item.y1 - item.y0))
                    row.push_back(items[++i].paragraph);
                std::sort(row.begin(), row.end(), [](const auto* a, const auto* b) { return a->area.x0 < b->area.x0; });
                // 代わりのフォントで行が増えても次のページへ押し出されないよう、ページの最後の段落は少し上げておく
                if (i + 1 == items.size() && item.y0 - y > 20)
                    y += std::min(24.f, (item.y0 - y) / 2);
                y += paragraph(row, y, {m_left, 0, m_width - m_right, 0}, true);
                afterTable = false;
                continue;
            }
            y = columns && item.y1 < y ? y : item.y1;
        }
        std::string section = "<w:sectPr><w:type w:val=\"nextPage\"/><w:pgSz w:w=\"" + twips(page.size.width) + "\" w:h=\"" + twips(page.size.height) + "\""
            + (page.size.width > page.size.height ? " w:orient=\"landscape\"" : "") + "/><w:pgMar w:top=\"" + twips(top) + "\" w:right=\"" + twips(std::max(0.f, m_right - 6))
            + "\" w:bottom=\"" + twips(std::min(12.f, std::max(0.f, (page.size.height - body.y1) / 3))) + "\" w:left=\"" + twips(m_left) + "\" w:header=\"0\" w:footer=\"0\" w:gutter=\"0\"/></w:sectPr>";
        m_body += last ? (afterTable || items.empty() ? "<w:p><w:pPr><w:spacing w:line=\"20\" w:lineRule=\"exact\"/></w:pPr></w:p>" : "") + section
                       : "<w:p><w:pPr><w:spacing w:before=\"0\" w:after=\"0\" w:line=\"20\" w:lineRule=\"exact\"/>" + section + "</w:pPr></w:p>";
    }

    Files finish()
    {
        Files files;
        files.push_back({"[Content_Types].xml", contentTypes({{"word/document.xml", "wordprocessingml.document.main"}, {"word/styles.xml", "wordprocessingml.styles"}})});
        files.push_back({"_rels/.rels", relations({{"officeDocument", "word/document.xml"}})});
        files.push_back({"word/_rels/document.xml.rels", relations(m_relations)});
        files.push_back({"word/styles.xml", std::string(kXml) + "<w:styles xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\"><w:docDefaults><w:rPrDefault><w:rPr>"
            "<w:rFonts w:ascii=\"Yu Gothic\" w:hAnsi=\"Yu Gothic\" w:eastAsia=\"Yu Gothic\"/><w:sz w:val=\"21\"/><w:lang w:val=\"en-US\" w:eastAsia=\"ja-JP\"/></w:rPr></w:rPrDefault></w:docDefaults>"
            "<w:style w:type=\"paragraph\" w:default=\"1\" w:styleId=\"Normal\"><w:name w:val=\"Normal\"/></w:style></w:styles>"});
        files.push_back({"word/document.xml", std::string(kXml) + "<w:document xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\" "
            "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\" xmlns:wp=\"http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing\" "
            "xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" xmlns:pic=\"http://schemas.openxmlformats.org/drawingml/2006/picture\"><w:body>" + m_body + "</w:body></w:document>"});
        files.insert(files.end(), m_media.begin(), m_media.end());
        return files;
    }
    WordWriter() { m_relations.push_back({"styles", "styles.xml"}); }

private:
    static std::string runs(const std::vector<TextSpan>& spans)
    {
        std::string s;
        for (const TextSpan& span : spans) {
            s += "<w:r><w:rPr><w:rFonts w:ascii=\"" + latinFont(span) + "\" w:hAnsi=\"" + latinFont(span) + "\" w:eastAsia=\"" + officeFont(span) + "\"/>";
            if (span.bold)
                s += "<w:b/>";
            if (span.italic)
                s += "<w:i/>";
            if (span.strike)
                s += "<w:strike/>";
            s += "<w:color w:val=\"" + hex(span.color) + "\"/><w:sz w:val=\"" + num(span.size * 2) + "\"/>";
            if (span.underline)
                s += "<w:u w:val=\"single\"/>";
            s += "</w:rPr>";
            std::string text;
            const auto flush = [&] {
                if (!text.empty())
                    s += "<w:t xml:space=\"preserve\">" + esc(text) + "</w:t>";
                text.clear();
            };
            for (const char ch : span.text)
                if (ch == '\t') {
                    flush();
                    s += "<w:tab/>";
                } else {
                    text += ch;
                }
            flush();
            s += "</w:r>";
        }
        return s;
    }

    // 使った高さを返す。誤差がたまらないよう、今の高さ y から、最後の行の下端が元と合うように余白を決める
    float paragraph(const std::vector<const ContentParagraph*>& row, float y, fz_rect box, bool keepHeight)
    {
        const ContentParagraph& p = *row[0];
        const float height = (p.area.y1 - p.area.y0 - p.pitch * float(p.lines.size() - 1));
        const float line = p.pitch > 0 ? p.pitch : keepHeight ? std::max(height, p.lines[0][0].size * 1.3f) : height;
        const float used = line * float(p.lines.size()), before = keepHeight ? std::clamp(p.area.y1 - used - y, 0.f, 1500.f) : 0;
        m_body += "<w:p><w:pPr>";
        if (row.size() > 1) {
            m_body += "<w:tabs>";
            for (size_t i = 1; i < row.size(); ++i)
                m_body += row[i]->align == Align::Right ? "<w:tab w:val=\"right\" w:pos=\"" + twips(row[i]->area.x1 - box.x0) + "\"/>"
                                                        : "<w:tab w:val=\"left\" w:pos=\"" + twips(row[i]->area.x0 - box.x0) + "\"/>";
            m_body += "</w:tabs>";
        }
        m_body += "<w:spacing w:before=\"" + twips(before) + "\" w:after=\"0\" w:line=\"" + twips(line) + "\" w:lineRule=\""
                + (keepHeight ? "exact" : "atLeast") + "\"/>";
        const float left = p.area.x0 + (p.firstIndent < 0 ? -p.firstIndent : 0) - box.x0;
        const bool single = row.size() == 1;
        if (!single || p.align == Align::Left)
            m_body += "<w:ind w:left=\"" + twips(std::max(0.f, p.lines.size() > 1 ? p.area.x0 - box.x0 + std::max(0.f, -p.firstIndent) : left)) + "\""
                    + (p.lines.size() > 1 && box.x1 - p.area.x1 > 24 ? " w:right=\"" + twips(std::max(0.f, box.x1 - p.area.x1 - 14)) + "\"" : "")
                    + (p.firstIndent > 0.5f ? " w:firstLine=\"" + twips(p.firstIndent) + "\"" : p.firstIndent < -0.5f ? " w:hanging=\"" + twips(-p.firstIndent) + "\"" : "") + "/>";
        else
            m_body += std::string("<w:jc w:val=\"") + (p.align == Align::Center ? "center" : "right") + "\"/>";
        m_body += "</w:pPr>";
        for (size_t i = 0; i < row.size(); ++i) {
            if (i > 0)
                m_body += "<w:r><w:tab/></w:r>";
            const auto& lines = row[i]->lines;
            for (size_t k = 0; k < lines.size(); ++k) {
                const auto latin = [](unsigned char ch) { return ch < 0x80 && ch != ' '; };
                if (k > 0 && latin(static_cast<unsigned char>(lines[k - 1].back().text.back())) && latin(static_cast<unsigned char>(lines[k].front().text.front())))
                    m_body += "<w:r><w:t xml:space=\"preserve\"> </w:t></w:r>";
                m_body += runs(lines[k]);
            }
        }
        m_body += "</w:p>";
        return before + used;
    }

    void table(const ContentTable& t)
    {
        const std::string border = t.ruled ? "w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"444444\"" : "w:val=\"nil\"";
        m_body += "<w:tbl><w:tblPr><w:tblW w:w=\"" + twips(t.area.x1 - t.area.x0) + "\" w:type=\"dxa\"/><w:tblInd w:w=\"" + twips(t.area.x0 - m_left) + "\" w:type=\"dxa\"/><w:tblBorders>";
        for (const char* side : {"top", "left", "bottom", "right", "insideH", "insideV"})
            m_body += std::string("<w:") + side + " " + border + "/>";
        m_body += "</w:tblBorders><w:tblLayout w:type=\"fixed\"/><w:tblCellMar><w:left w:w=\"0\" w:type=\"dxa\"/><w:right w:w=\"0\" w:type=\"dxa\"/></w:tblCellMar></w:tblPr><w:tblGrid>";
        for (size_t i = 0; i + 1 < t.xs.size(); ++i)
            m_body += "<w:gridCol w:w=\"" + twips(t.xs[i + 1] - t.xs[i]) + "\"/>";
        m_body += "</w:tblGrid>";
        for (int r = 0; r + 1 < int(t.ys.size()); ++r) {
            m_body += "<w:tr><w:trPr><w:cantSplit/><w:trHeight w:val=\"" + twips(t.ys[size_t(r) + 1] - t.ys[size_t(r)]) + "\" w:hRule=\"atLeast\"/></w:trPr>";
            for (int c = 0; c + 1 < int(t.xs.size());) {
                const auto cell = std::find_if(t.cells.begin(), t.cells.end(), [&](const ContentCell& x) { return x.column == c && x.row <= r && r < x.row + x.rows; });
                if (cell == t.cells.end()) {
                    ++c;
                    continue;
                }
                m_body += "<w:tc><w:tcPr><w:tcW w:w=\"" + twips(cell->area.x1 - cell->area.x0) + "\" w:type=\"dxa\"/>";
                if (cell->columns > 1)
                    m_body += "<w:gridSpan w:val=\"" + std::to_string(cell->columns) + "\"/>";
                if (cell->rows > 1)
                    m_body += cell->row == r ? "<w:vMerge w:val=\"restart\"/>" : "<w:vMerge/>";
                if (cell->fill >= 0)
                    m_body += "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"" + hex(uint32_t(cell->fill)) + "\"/>";
                const fz_rect content = cell->paragraphs.empty() ? cell->area : fz_union_rect(cell->paragraphs.front().area, cell->paragraphs.back().area);
                m_body += content.y0 - cell->area.y0 > 3 + 2 * (cell->area.y1 - content.y1) || std::fabs((content.y0 - cell->area.y0) - (cell->area.y1 - content.y1)) < 6 ? "<w:vAlign w:val=\"center\"/>" : "";
                m_body += "</w:tcPr>";
                if (cell->row == r)
                    for (const ContentParagraph& p : cell->paragraphs)
                        paragraph({&p}, 0, cell->area, false);
                if (cell->row != r || cell->paragraphs.empty())
                    m_body += "<w:p><w:pPr><w:spacing w:before=\"0\" w:after=\"0\" w:line=\"120\" w:lineRule=\"atLeast\"/></w:pPr></w:p>";
                m_body += "</w:tc>";
                c += cell->columns;
            }
            m_body += "</w:tr>";
        }
        m_body += "</w:tbl>";
    }

    std::string picture(const ContentImage& i, PageSize page)
    {
        ++m_images;
        const std::string n = std::to_string(m_images), name = "media/image" + n + i.extension;
        m_relations.push_back({"image", name});
        m_media.push_back({"word/" + name, imageBytes(i)});
        const std::string rid = "rId" + std::to_string(m_relations.size()), cx = emu(i.area.x1 - i.area.x0), cy = emu(i.area.y1 - i.area.y0);
        const bool behind = (i.area.x1 - i.area.x0) * (i.area.y1 - i.area.y0) > page.width * page.height * 0.5f;
        return "<w:r><w:drawing><wp:anchor distT=\"0\" distB=\"0\" distL=\"0\" distR=\"0\" simplePos=\"0\" relativeHeight=\"" + n + "\" behindDoc=\"" + (behind ? "1" : "0")
             + "\" locked=\"0\" layoutInCell=\"1\" allowOverlap=\"1\"><wp:simplePos x=\"0\" y=\"0\"/><wp:positionH relativeFrom=\"page\"><wp:posOffset>" + emu(i.area.x0)
             + "</wp:posOffset></wp:positionH><wp:positionV relativeFrom=\"page\"><wp:posOffset>" + emu(i.area.y0) + "</wp:posOffset></wp:positionV><wp:extent cx=\"" + cx + "\" cy=\"" + cy
             + "\"/><wp:effectExtent l=\"0\" t=\"0\" r=\"0\" b=\"0\"/><wp:wrapNone/><wp:docPr id=\"" + n + "\" name=\"Image " + n + "\"/><wp:cNvGraphicFramePr/><a:graphic><a:graphicData "
             "uri=\"http://schemas.openxmlformats.org/drawingml/2006/picture\"><pic:pic><pic:nvPicPr><pic:cNvPr id=\"" + n + "\" name=\"Image " + n + "\"/><pic:cNvPicPr/></pic:nvPicPr>"
             "<pic:blipFill><a:blip r:embed=\"" + rid + "\"/><a:stretch><a:fillRect/></a:stretch></pic:blipFill><pic:spPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"" + cx + "\" cy=\"" + cy
             + "\"/></a:xfrm><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></pic:spPr></pic:pic></a:graphicData></a:graphic></wp:anchor></w:drawing></w:r>";
    }

    std::string m_body;
    float m_left = 0, m_right = 0, m_width = 0;
    int m_images = 0;
    std::vector<std::pair<std::string, std::string>> m_relations;
    Files m_media;
};

// ---- 表の形にそろえた行（Excel・CSV） ----

struct GridCell {
    int row, column, rows, columns;
    std::string text;
    bool border = false, bold = false, header = false;
    Align align = Align::Left;
    int64_t fill = -1;
};
struct Grid {
    int rows = 0;
    std::vector<GridCell> cells;
    std::map<int, float> widths; // 列の幅（pt）
};

Grid gridOf(const PageContent& page)
{
    Grid grid;
    struct Item {
        float y;
        const ContentParagraph* paragraph;
        const ContentTable* table;
    };
    std::vector<Item> items;
    for (const ContentParagraph& p : page.paragraphs)
        items.push_back({(p.area.y0 + p.area.y1) / 2, &p, nullptr});
    for (const ContentTable& t : page.tables)
        items.push_back({t.area.y0, nullptr, &t});
    std::stable_sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.y < b.y - 2; });
    for (size_t i = 0; i < items.size(); ++i) {
        if (const ContentTable* t = items[i].table) {
            for (const ContentCell& c : t->cells) {
                const bool bold = !c.paragraphs.empty() && c.paragraphs[0].lines[0][0].bold;
                grid.cells.push_back({grid.rows + c.row, c.column, c.rows, c.columns, c.text(), t->ruled, bold, false,
                                      c.paragraphs.empty() ? Align::Left : c.paragraphs[0].align, c.fill});
            }
            for (size_t k = 0; k + 1 < t->xs.size(); ++k)
                grid.widths[int(k)] = std::max(grid.widths[int(k)], t->xs[k + 1] - t->xs[k]);
            grid.rows += int(t->ys.size()) - 1;
            continue;
        }
        // 同じ高さに並ぶ文字は、左から順に隣の列へ入れる
        std::vector<const ContentParagraph*> row{items[i].paragraph};
        while (i + 1 < items.size() && items[i + 1].paragraph && row[0]->lines.size() == 1 && items[i + 1].paragraph->lines.size() == 1 && items[i + 1].y - items[i].y < 4)
            row.push_back(items[++i].paragraph);
        std::sort(row.begin(), row.end(), [](const auto* a, const auto* b) { return a->area.x0 < b->area.x0; });
        int column = 0;
        for (const ContentParagraph* p : row) {
            std::string text = p->text();
            for (size_t at = 0; at != std::string::npos;) {
                const size_t tab = text.find('\t', at);
                grid.cells.push_back({grid.rows, column++, 1, 1, text.substr(at, tab == std::string::npos ? tab : tab - at), false, p->lines[0][0].bold, false, Align::Left, -1});
                at = tab == std::string::npos ? tab : tab + 1;
            }
        }
        ++grid.rows;
    }
    return grid;
}

// 数として扱える文字なら、数と書式の番号を返す。先頭が 0 の番号（電話番号など）は文字のまま
bool asNumber(std::string s, std::string* value, int* format)
{
    while (!s.empty() && s.back() == ' ')
        s.pop_back();
    *format = 0;
    if (s.empty() || s.size() > 18)
        return false;
    bool negative = false;
    if (s.rfind("△", 0) == 0 || s.rfind("▲", 0) == 0) {
        negative = true;
        s.erase(0, 3);
    } else if (s[0] == '-') {
        negative = true;
        s.erase(0, 1);
    }
    bool yen = false;
    for (const char* mark : {"¥", "￥"})
        if (s.rfind(mark, 0) == 0) {
            yen = true;
            s.erase(0, std::string(mark).size());
        }
    const bool percent = !s.empty() && s.back() == '%';
    if (percent)
        s.pop_back();
    const bool comma = s.find(',') != std::string::npos;
    if (comma) { // 3 けたごとの区切りだけを許す
        const size_t whole = std::min(s.find('.'), s.size()), first = s.find(',');
        if (first == 0 || first > 3)
            return false;
        for (size_t i = first; i < whole; i += 4)
            if (s[i] != ',' || i + 4 > whole || s.find(',', i + 1) < i + 4)
                return false;
        std::erase(s, ',');
    }
    const size_t point = s.find('.');
    if (s.empty() || s.find_first_not_of("0123456789.") != std::string::npos || s.rfind('.') != point || point == 0 || point == s.size() - 1 || s.size() > 15)
        return false;
    if (s.size() > 1 && s[0] == '0' && s[1] != '.')
        return false;
    const int decimals = point == std::string::npos ? 0 : int(s.size() - point - 1);
    if (percent)
        s = std::to_string(std::stod(s) / 100);
    *value = (negative ? "-" : "") + s;
    *format = percent ? (decimals ? 3 : 2) : yen ? 4 : comma ? (decimals ? 5 : 1) : 0;
    return true;
}

std::string columnName(int c)
{
    std::string s;
    for (++c; c > 0; c = (c - 1) / 26)
        s.insert(s.begin(), char('A' + (c - 1) % 26));
    return s;
}

class ExcelWriter {
public:
    void add(const PageContent& page, int number)
    {
        const Grid grid = gridOf(page);
        std::map<std::pair<int, int>, std::string> cells;
        std::string merges;
        int mergeCount = 0;
        for (const GridCell& c : grid.cells) {
            std::string value;
            int format = 0;
            const bool number2 = asNumber(c.text, &value, &format);
            const int style = styleOf({format, c.border, c.bold, int(number2 && c.align == Align::Left ? Align::Right : c.align), c.fill});
            for (int r = 0; r < c.rows; ++r)
                for (int k = 0; k < c.columns; ++k) {
                    const std::string ref = columnName(c.column + k) + std::to_string(c.row + r + 1);
                    std::string& cell = cells[{c.row + r, c.column + k}];
                    cell = "<c r=\"" + ref + "\" s=\"" + std::to_string(style) + "\"";
                    if (r || k || c.text.empty())
                        cell += "/>";
                    else if (number2)
                        cell += "><v>" + value + "</v></c>";
                    else
                        cell += " t=\"inlineStr\"><is><t xml:space=\"preserve\">" + esc(c.text) + "</t></is></c>";
                }
            if (c.rows * c.columns > 1) {
                merges += "<mergeCell ref=\"" + columnName(c.column) + std::to_string(c.row + 1) + ":" + columnName(c.column + c.columns - 1) + std::to_string(c.row + c.rows) + "\"/>";
                ++mergeCount;
            }
        }
        std::string s = std::string(kXml) + "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">";
        if (!grid.widths.empty()) {
            s += "<cols>";
            for (const auto& [c, w] : grid.widths)
                s += "<col min=\"" + std::to_string(c + 1) + "\" max=\"" + std::to_string(c + 1) + "\" width=\"" + num(std::clamp(w / 5.3f, 3.f, 120.f)) + "\" customWidth=\"1\"/>";
            s += "</cols>";
        }
        s += "<sheetData>";
        int row = -1;
        for (const auto& [at, xml] : cells) {
            if (at.first != row)
                s += (row >= 0 ? "</row>" : "") + std::string("<row r=\"") + std::to_string(at.first + 1) + "\">";
            row = at.first;
            s += xml;
        }
        s += row >= 0 ? "</row></sheetData>" : "</sheetData>";
        if (mergeCount)
            s += "<mergeCells count=\"" + std::to_string(mergeCount) + "\">" + merges + "</mergeCells>";
        m_sheets.push_back({std::to_string(number), s + "</worksheet>"});
    }

    Files finish()
    {
        Files files;
        std::vector<std::pair<std::string, std::string>> parts{{"xl/workbook.xml", "spreadsheetml.sheet.main"}, {"xl/styles.xml", "spreadsheetml.styles"}}, rels;
        std::string book = std::string(kXml) + "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\"><sheets>";
        for (size_t i = 0; i < m_sheets.size(); ++i) {
            const std::string n = std::to_string(i + 1);
            parts.push_back({"xl/worksheets/sheet" + n + ".xml", "spreadsheetml.worksheet"});
            rels.push_back({"worksheet", "worksheets/sheet" + n + ".xml"});
            book += "<sheet name=\"p" + m_sheets[i].first + "\" sheetId=\"" + n + "\" r:id=\"rId" + n + "\"/>";
            files.push_back({"xl/worksheets/sheet" + n + ".xml", m_sheets[i].second});
        }
        rels.push_back({"styles", "styles.xml"});
        files.insert(files.begin(), {{"[Content_Types].xml", contentTypes(parts)}, {"_rels/.rels", relations({{"officeDocument", "xl/workbook.xml"}})},
                                     {"xl/workbook.xml", book + "</sheets></workbook>"}, {"xl/_rels/workbook.xml.rels", relations(rels)}, {"xl/styles.xml", styles()}});
        return files;
    }

private:
    struct Style {
        int format;
        bool border, bold;
        int align;
        int64_t fill;
        auto operator<=>(const Style&) const = default;
    };
    int styleOf(const Style& s)
    {
        for (size_t i = 0; i < m_styles.size(); ++i)
            if (m_styles[i] == s)
                return int(i);
        m_styles.push_back(s);
        return int(m_styles.size()) - 1;
    }
    std::string styles() const
    {
        std::string fills = "<fill><patternFill patternType=\"none\"/></fill><fill><patternFill patternType=\"gray125\"/></fill>", xfs;
        int count = 2;
        for (const Style& s : m_styles) {
            static const int formats[] = {0, 3, 9, 10, 164, 4};
            int fill = 0;
            if (s.fill >= 0) {
                fills += "<fill><patternFill patternType=\"solid\"><fgColor rgb=\"FF" + hex(uint32_t(s.fill)) + "\"/></patternFill></fill>";
                fill = count++;
            }
            xfs += "<xf numFmtId=\"" + std::to_string(formats[s.format]) + "\" fontId=\"" + (s.bold ? "1" : "0") + "\" fillId=\"" + std::to_string(fill) + "\" borderId=\""
                 + (s.border ? "1" : "0") + "\" xfId=\"0\" applyNumberFormat=\"1\" applyFont=\"1\" applyFill=\"1\" applyBorder=\"1\" applyAlignment=\"1\"><alignment vertical=\"center\""
                 + (s.border ? " wrapText=\"1\"" : "") + (s.align == 1 ? " horizontal=\"center\"" : s.align == 2 ? " horizontal=\"right\"" : "") + "/></xf>";
        }
        const std::string side = " style=\"thin\"><color rgb=\"FF444444\"/></";
        return std::string(kXml) + "<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"><numFmts count=\"1\"><numFmt numFmtId=\"164\" formatCode=\"&quot;¥&quot;#,##0\"/></numFmts>"
            "<fonts count=\"2\"><font><sz val=\"11\"/><name val=\"Yu Gothic\"/></font><font><b/><sz val=\"11\"/><name val=\"Yu Gothic\"/></font></fonts><fills count=\"" + std::to_string(count) + "\">" + fills
            + "</fills><borders count=\"2\"><border><left/><right/><top/><bottom/><diagonal/></border><border><left" + side + "left><right" + side + "right><top" + side + "top><bottom" + side + "bottom><diagonal/></border></borders>"
            "<cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs><cellXfs count=\"" + std::to_string(m_styles.size()) + "\">" + xfs + "</cellXfs></styleSheet>";
    }
    std::vector<std::pair<std::string, std::string>> m_sheets;
    std::vector<Style> m_styles{{0, false, false, 0, -1}};
};

// ---- PowerPoint ----

class PowerPointWriter {
public:
    void add(const PageContent& page)
    {
        if (m_slides.empty())
            m_size = page.size;
        // スライドの大きさは 1 つだけ。大きさの違うページは、収まるように縮める
        const float k = std::min(m_size.width / page.size.width, m_size.height / page.size.height);
        int id = 2;
        std::string s;
        std::vector<std::pair<std::string, std::string>> rels{{"slideLayout", "../slideLayouts/slideLayout1.xml"}};
        const auto frame = [&](const fz_rect& r, const char* tag) {
            return std::string("<") + tag + "><a:off x=\"" + emu(r.x0 * k) + "\" y=\"" + emu(r.y0 * k) + "\"/><a:ext cx=\"" + emu((r.x1 - r.x0) * k) + "\" cy=\"" + emu((r.y1 - r.y0) * k) + "\"/></" + tag + ">";
        };
        for (const ContentImage& i : page.images) {
            const std::string name = "media/image" + std::to_string(m_media.size() + 1) + i.extension;
            m_media.push_back({"ppt/" + name, imageBytes(i)});
            rels.push_back({"image", "../" + name});
            s += "<p:pic><p:nvPicPr><p:cNvPr id=\"" + std::to_string(id) + "\" name=\"Image\"/><p:cNvPicPr/><p:nvPr/></p:nvPicPr><p:blipFill><a:blip r:embed=\"rId" + std::to_string(rels.size())
               + "\"/><a:stretch><a:fillRect/></a:stretch></p:blipFill><p:spPr>" + frame(i.area, "a:xfrm") + "<a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></p:spPr></p:pic>";
            ++id;
        }
        for (const ContentParagraph& p : page.paragraphs) {
            fz_rect r = p.area;
            const float slack = (r.x1 - r.x0) * 0.04f + 4; // 代わりのフォントは幅が違うので、少し余裕を持たせる
            r.x1 += p.align == Align::Right ? 0 : slack;
            r.x0 -= p.align == Align::Right ? slack : p.align == Align::Center ? slack : 0;
            s += "<p:sp><p:nvSpPr><p:cNvPr id=\"" + std::to_string(id) + "\" name=\"Text\"/><p:cNvSpPr txBox=\"1\"/><p:nvPr/></p:nvSpPr><p:spPr>" + frame(r, "a:xfrm")
               + "<a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom><a:noFill/></p:spPr><p:txBody><a:bodyPr wrap=\"" + (p.lines.size() > 1 ? "square" : "none") + "\" lIns=\"0\" tIns=\"0\" rIns=\"0\" bIns=\"0\""
               + (p.vertical ? " vert=\"eaVert\"" : "") + "><a:noAutofit/></a:bodyPr><a:lstStyle/>" + paragraph(p, k) + "</p:txBody></p:sp>";
            ++id;
        }
        for (const ContentTable& t : page.tables) {
            s += "<p:graphicFrame><p:nvGraphicFramePr><p:cNvPr id=\"" + std::to_string(id) + "\" name=\"Table\"/><p:cNvGraphicFramePr/><p:nvPr/></p:nvGraphicFramePr>" + frame(t.area, "p:xfrm")
               + "<a:graphic><a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/table\"><a:tbl><a:tblPr/><a:tblGrid>";
            ++id;
            for (size_t i = 0; i + 1 < t.xs.size(); ++i)
                s += "<a:gridCol w=\"" + emu((t.xs[i + 1] - t.xs[i]) * k) + "\"/>";
            s += "</a:tblGrid>";
            for (int r = 0; r + 1 < int(t.ys.size()); ++r) {
                s += "<a:tr h=\"" + emu((t.ys[size_t(r) + 1] - t.ys[size_t(r)]) * k) + "\">";
                for (int c = 0; c + 1 < int(t.xs.size()); ++c) {
                    const auto cell = std::find_if(t.cells.begin(), t.cells.end(), [&](const ContentCell& x) { return x.row <= r && r < x.row + x.rows && x.column <= c && c < x.column + x.columns; });
                    const bool start = cell != t.cells.end() && cell->row == r && cell->column == c;
                    s += "<a:tc";
                    if (start && cell->columns > 1)
                        s += " gridSpan=\"" + std::to_string(cell->columns) + "\"";
                    if (start && cell->rows > 1)
                        s += " rowSpan=\"" + std::to_string(cell->rows) + "\"";
                    if (!start && cell != t.cells.end())
                        s += std::string(cell->column != c ? " hMerge=\"1\"" : "") + (cell->row != r ? " vMerge=\"1\"" : "");
                    s += "><a:txBody><a:bodyPr/><a:lstStyle/>";
                    if (start)
                        for (const ContentParagraph& p : cell->paragraphs)
                            s += paragraph(p, k);
                    if (!start || cell->paragraphs.empty())
                        s += "<a:p><a:endParaRPr sz=\"600\"/></a:p>";
                    s += "</a:txBody><a:tcPr marL=\"25400\" marR=\"25400\" marT=\"0\" marB=\"0\" anchor=\"ctr\">";
                    for (const char* side : {"lnL", "lnR", "lnT", "lnB"})
                        s += std::string("<a:") + side + " w=\"6350\">" + (t.ruled ? "<a:solidFill><a:srgbClr val=\"444444\"/></a:solidFill>" : "<a:noFill/>") + "</a:" + side + ">";
                    s += cell != t.cells.end() && cell->fill >= 0 ? "<a:solidFill><a:srgbClr val=\"" + hex(uint32_t(cell->fill)) + "\"/></a:solidFill>" : "<a:noFill/>";
                    s += "</a:tcPr></a:tc>";
                }
                s += "</a:tr>";
            }
            s += "</a:tbl></a:graphicData></a:graphic></p:graphicFrame>";
        }
        m_slides.push_back({std::string(kXml) + "<p:sld " + kSpaces + "><p:cSld><p:spTree>" + kGroup + s + "</p:spTree></p:cSld></p:sld>", relations(rels)});
    }

    Files finish()
    {
        Files files;
        std::vector<std::pair<std::string, std::string>> parts{{"ppt/presentation.xml", "presentationml.presentation.main"}, {"ppt/slideMasters/slideMaster1.xml", "presentationml.slideMaster"},
                                                               {"ppt/slideLayouts/slideLayout1.xml", "presentationml.slideLayout"}, {"ppt/theme/theme1.xml", "theme"}};
        std::vector<std::pair<std::string, std::string>> rels{{"slideMaster", "slideMasters/slideMaster1.xml"}};
        std::string ids;
        for (size_t i = 0; i < m_slides.size(); ++i) {
            const std::string name = "slide" + std::to_string(i + 1) + ".xml";
            parts.push_back({"ppt/slides/" + name, "presentationml.slide"});
            rels.push_back({"slide", "slides/" + name});
            ids += "<p:sldId id=\"" + std::to_string(256 + i) + "\" r:id=\"rId" + std::to_string(i + 2) + "\"/>";
            files.push_back({"ppt/slides/" + name, m_slides[i].first});
            files.push_back({"ppt/slides/_rels/" + name + ".rels", m_slides[i].second});
        }
        const std::string cx = emu(std::clamp(m_size.width, 72.f, 4032.f)), cy = emu(std::clamp(m_size.height, 72.f, 4032.f));
        std::string lines, fillsXml, colors;
        for (int i = 0; i < 3; ++i) {
            lines += "<a:ln w=\"6350\"><a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill></a:ln>";
            fillsXml += "<a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill>";
        }
        const std::pair<const char*, const char*> scheme[] = {{"dk1", "000000"}, {"lt1", "FFFFFF"}, {"dk2", "1F3A4D"}, {"lt2", "EEF2F5"}, {"accent1", "0F766E"}, {"accent2", "C2410C"},
                                                              {"accent3", "4D7C0F"}, {"accent4", "B45309"}, {"accent5", "1D4ED8"}, {"accent6", "9F1239"}, {"hlink", "1D4ED8"}, {"folHlink", "6B21A8"}};
        for (const auto& [name, value] : scheme)
            colors += std::string("<a:") + name + "><a:srgbClr val=\"" + value + "\"/></a:" + name + ">";
        const std::string font = "<a:latin typeface=\"Yu Gothic\"/><a:ea typeface=\"Yu Gothic\"/><a:cs typeface=\"\"/>";
        files.insert(files.begin(), {
            {"[Content_Types].xml", contentTypes(parts)},
            {"_rels/.rels", relations({{"officeDocument", "ppt/presentation.xml"}})},
            {"ppt/presentation.xml", std::string(kXml) + "<p:presentation " + kSpaces + "><p:sldMasterIdLst><p:sldMasterId id=\"2147483648\" r:id=\"rId1\"/></p:sldMasterIdLst><p:sldIdLst>" + ids
                + "</p:sldIdLst><p:sldSz cx=\"" + cx + "\" cy=\"" + cy + "\"/><p:notesSz cx=\"6858000\" cy=\"9144000\"/></p:presentation>"},
            {"ppt/_rels/presentation.xml.rels", relations(rels)},
            {"ppt/slideMasters/slideMaster1.xml", std::string(kXml) + "<p:sldMaster " + kSpaces + "><p:cSld><p:bg><p:bgRef idx=\"1001\"><a:schemeClr val=\"bg1\"/></p:bgRef></p:bg><p:spTree>" + kGroup
                + "</p:spTree></p:cSld><p:clrMap bg1=\"lt1\" tx1=\"dk1\" bg2=\"lt2\" tx2=\"dk2\" accent1=\"accent1\" accent2=\"accent2\" accent3=\"accent3\" accent4=\"accent4\" accent5=\"accent5\" accent6=\"accent6\" "
                "hlink=\"hlink\" folHlink=\"folHlink\"/><p:sldLayoutIdLst><p:sldLayoutId id=\"2147483649\" r:id=\"rId1\"/></p:sldLayoutIdLst></p:sldMaster>"},
            {"ppt/slideMasters/_rels/slideMaster1.xml.rels", relations({{"slideLayout", "../slideLayouts/slideLayout1.xml"}, {"theme", "../theme/theme1.xml"}})},
            {"ppt/slideLayouts/slideLayout1.xml", std::string(kXml) + "<p:sldLayout " + kSpaces + " type=\"blank\"><p:cSld name=\"Blank\"><p:spTree>" + kGroup + "</p:spTree></p:cSld></p:sldLayout>"},
            {"ppt/slideLayouts/_rels/slideLayout1.xml.rels", relations({{"slideMaster", "../slideMasters/slideMaster1.xml"}})},
            {"ppt/theme/theme1.xml", std::string(kXml) + "<a:theme xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" name=\"PagiSeal\"><a:themeElements><a:clrScheme name=\"PagiSeal\">" + colors
                + "</a:clrScheme><a:fontScheme name=\"PagiSeal\"><a:majorFont>" + font + "</a:majorFont><a:minorFont>" + font + "</a:minorFont></a:fontScheme><a:fmtScheme name=\"PagiSeal\"><a:fillStyleLst>" + fillsXml
                + "</a:fillStyleLst><a:lnStyleLst>" + lines + "</a:lnStyleLst><a:effectStyleLst><a:effectStyle><a:effectLst/></a:effectStyle><a:effectStyle><a:effectLst/></a:effectStyle><a:effectStyle><a:effectLst/></a:effectStyle>"
                "</a:effectStyleLst><a:bgFillStyleLst>" + fillsXml + "</a:bgFillStyleLst></a:fmtScheme></a:themeElements></a:theme>"}});
        files.insert(files.end(), m_media.begin(), m_media.end());
        return files;
    }

private:
    static constexpr const char* kSpaces = "xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\" "
                                           "xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\"";
    static constexpr const char* kGroup = "<p:nvGrpSpPr><p:cNvPr id=\"1\" name=\"\"/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr><p:grpSpPr/>";

    static std::string paragraph(const ContentParagraph& p, float k)
    {
        std::string s = std::string("<a:p><a:pPr algn=\"") + (p.align == Align::Center ? "ctr" : p.align == Align::Right ? "r" : "l") + "\""
                      + (p.firstIndent > 0.5f ? " indent=\"" + emu(p.firstIndent * k) + "\"" : "") + ">";
        if (p.pitch > 0)
            s += "<a:lnSpc><a:spcPts val=\"" + num(p.pitch * k * 100) + "\"/></a:lnSpc>";
        s += "</a:pPr>";
        for (const auto& line : p.lines)
            for (const TextSpan& span : line)
                s += "<a:r><a:rPr lang=\"ja-JP\" sz=\"" + num(std::max(1.f, span.size * k) * 100) + "\"" + (span.bold ? " b=\"1\"" : "") + (span.italic ? " i=\"1\"" : "") + (span.underline ? " u=\"sng\"" : "")
                   + (span.strike ? " strike=\"sngStrike\"" : "") + "><a:solidFill><a:srgbClr val=\"" + hex(span.color) + "\"/></a:solidFill><a:latin typeface=\"" + latinFont(span) + "\"/><a:ea typeface=\""
                   + officeFont(span) + "\"/></a:rPr><a:t>" + esc(span.text) + "</a:t></a:r>";
        return s + "</a:p>";
    }

    PageSize m_size{595, 842};
    std::vector<std::pair<std::string, std::string>> m_slides;
    Files m_media;
};

std::string csvOf(const Grid& grid)
{
    std::vector<std::vector<std::string>> rows(size_t(grid.rows));
    for (const GridCell& c : grid.cells) {
        auto& row = rows[size_t(c.row)];
        if (row.size() <= size_t(c.column))
            row.resize(size_t(c.column) + 1);
        row[size_t(c.column)] = c.text;
    }
    std::string out;
    for (const auto& row : rows) {
        for (size_t i = 0; i < row.size(); ++i) {
            if (i)
                out += ',';
            if (row[i].find_first_of(",\"\n\r") == std::string::npos) {
                out += row[i];
                continue;
            }
            out += '"';
            for (const char ch : row[i])
                out += ch == '"' ? std::string("\"\"") : std::string(1, ch);
            out += '"';
        }
        out += "\r\n";
    }
    return out;
}

void zipFiles(fz_context* c, const Files& files, const std::string& path)
{
    Handle<fz_zip_writer, fz_drop_zip_writer> zip(c);
    guard(c, [&] { zip.ref() = fz_new_zip_writer(c, path.c_str()); });
    for (const auto& [name, data] : files) {
        BufferHandle buffer(c);
        guard(c, [&] {
            buffer.ref() = fz_new_buffer_from_copied_data(c, reinterpret_cast<const unsigned char*>(data.data()), data.size());
            fz_write_zip_entry(c, zip.get(), name.c_str(), buffer.get(), 1);
        });
    }
    guard(c, [&] { fz_close_zip_writer(c, zip.get()); });
}

} // namespace

bool convertDocument(const Document& document, const std::vector<int>& pages, ConvertFormat format, const fs::path& output, const std::function<bool(int)>& progress)
{
    WordWriter word;
    ExcelWriter excel;
    PowerPointWriter slides;
    std::string text;
    for (size_t i = 0; i < pages.size(); ++i) {
        if (format == ConvertFormat::Text) {
            text += (i ? "\n\f" : "") + document.pageText(pages[i]);
        } else {
            const bool table = format == ConvertFormat::Csv || format == ConvertFormat::Excel;
            const PageContent page = analyzePage(document, pages[i], !table, table);
            if (format == ConvertFormat::Word)
                word.add(page, i + 1 == pages.size());
            else if (format == ConvertFormat::Excel)
                excel.add(page, pages[i] + 1);
            else if (format == ConvertFormat::PowerPoint)
                slides.add(page);
            else
                text += (i ? "\r\n" : "") + csvOf(gridOf(page));
        }
        if (progress && !progress(int(i) + 1))
            return false;
    }
    const fs::path temp = output.parent_path() / (".pagiseal-" + std::to_string(std::random_device{}()) + ".tmp");
    std::error_code ec;
    try {
        if (format == ConvertFormat::Text || format == ConvertFormat::Csv) {
            std::ofstream file(temp, std::ios::binary);
            file << "\xEF\xBB\xBF" << text; // Excel やメモ帳が文字化けしないための印
            file.close();
            if (!file)
                throw std::runtime_error("ファイルに書き込めません: " + toUtf8(output));
        } else {
            zipFiles(document.ctx(), format == ConvertFormat::Word ? word.finish() : format == ConvertFormat::Excel ? excel.finish() : slides.finish(), toUtf8(temp));
        }
        fs::rename(temp, output);
    } catch (...) {
        fs::remove(temp, ec);
        throw;
    }
    return true;
}

} // namespace pagiseal::pdf
