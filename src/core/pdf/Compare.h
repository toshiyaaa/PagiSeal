#pragma once

#include "core/pdf/Document.h"

#include <functional>
#include <string>
#include <vector>

namespace pagiseal::pdf {

enum class ChangeKind { Added, Removed, Replaced, Look };

// 違いの 1 か所。oldAreas は前の文書、newAreas は新しい文書の場所（ページの左上が原点、pt）
struct Change {
    ChangeKind kind = ChangeKind::Replaced;
    int oldPage = -1, newPage = -1;
    std::string oldText, newText;
    std::vector<fz_rect> oldAreas, newAreas;
};

// 文字の違いと、文字が同じページの見た目の違い（画像・図・書き込み）を調べる。
// progress は 0〜100 を受け取り、false を返すと中止して空の結果になる
std::vector<Change> compareDocuments(const Document& before, const Document& after, const std::function<bool(int)>& progress = {});

} // namespace pagiseal::pdf
