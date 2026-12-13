#pragma once

#include "core/pdf/Document.h"

#include <string>
#include <vector>

namespace pagiseal::pdf {

// 一致した文字の範囲（TextChar の番号。last を含む）
struct TextMatch {
    int first = 0;
    int last = 0;
};

// 検索用にそろえた文字。全角・半角、大文字・小文字、空白、行の折り返しの違いをなくす
struct FoldedText {
    std::u32string text;
    std::vector<TextMatch> source; // text の各文字が、元のどの文字から来たか
};

FoldedText foldForSearch(const std::u32string& text);
FoldedText foldForSearch(const std::vector<TextChar>& chars);

// needle は foldForSearch() の結果。重なる一致は数えない
std::vector<TextMatch> findText(const FoldedText& page, const FoldedText& needle);

} // namespace pagiseal::pdf
