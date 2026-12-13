#pragma once

#include "core/pdf/Document.h"

#include <optional>
#include <vector>

namespace pagiseal::pdf {

// ページに直接置かれた画像。座標はページの左上が原点（pt）
struct PageImage {
    int index = 0;       // ページの中での番号
    fz_matrix matrix{};  // 1×1 の画像を、ページの座標に置く行列
    fz_rect area{};
    int width = 0, height = 0; // 画素
};
std::vector<PageImage> listImages(const Document& document, int page);

struct ImageChange {
    bool remove = false;
    std::optional<fz_matrix> matrix;                      // 新しい置き方
    std::optional<std::vector<unsigned char>> replacement; // PNG か JPEG
};
void changeImage(Document& document, int page, int index, const ImageChange& change);
void addImage(Document& document, int page, const std::vector<unsigned char>& file, const fz_matrix& matrix);

// 画像を取り出す。JPEG はそのまま、ほかは PNG。extension に ".jpg" か ".png" を入れる
std::vector<unsigned char> exportImage(const Document& document, int page, int index, std::string* extension);

} // namespace pagiseal::pdf
