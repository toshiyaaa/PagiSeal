#pragma once

#include "core/pdf/Document.h"

#include <string>
#include <vector>

namespace pagiseal::pdf {

// 同じ書式の文字の並び
struct TextSpan {
    std::string text;
    std::string font;
    float size = 0;
    uint32_t color = 0;
    bool bold = false, italic = false, underline = false, strike = false, serif = false;
    bool sameStyle(const TextSpan& o) const;
};

enum class Align { Left, Center, Right };

struct ContentParagraph {
    std::vector<std::vector<TextSpan>> lines;
    fz_rect area{};
    Align align = Align::Left;
    float firstIndent = 0; // 1 行目の字下げ（pt）
    float pitch = 0;       // 行の間隔（pt）。1 行だけなら 0
    bool vertical = false;
    std::string text() const; // 行をつないだ文字
};

struct ContentCell {
    int row = 0, column = 0, rows = 1, columns = 1;
    fz_rect area{};
    int64_t fill = -1;
    std::vector<ContentParagraph> paragraphs;
    std::string text() const; // 行は改行で区切る
};

struct ContentTable {
    fz_rect area{};
    std::vector<float> xs, ys; // 列と行の境目
    std::vector<ContentCell> cells;
    bool ruled = true; // 罫線から見つけた表
};

struct ContentImage {
    fz_rect area{};
    std::vector<unsigned char> file;
    std::string extension; // ".png" か ".jpg"
};

// ページを、段落・表・画像に分けたもの。PDF にその情報はないので、位置から推定する
struct PageContent {
    PageSize size;
    std::vector<ContentParagraph> paragraphs;
    std::vector<ContentTable> tables;
    std::vector<ContentImage> images;
};

// guessTables なら、罫線のない表も、文字の並びから推定する
PageContent analyzePage(const Document& document, int page, bool images, bool guessTables);

} // namespace pagiseal::pdf
