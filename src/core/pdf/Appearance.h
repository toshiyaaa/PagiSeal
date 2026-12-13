// 注釈とフォームの見た目を書く、内部用の部品
#pragma once

#include "core/pdf/Guard.h"
#include "core/pdf/Marks.h"

namespace pagiseal::pdf {

struct Placement {
    fz_matrix form; // 見た目の向き（移動を含まない）
    fz_rect rect;   // PDF の座標での外枠
    fz_matrix toPdf;
};

// 画面で見た位置と向きから、PDF の座標での置き方を決める
Placement place(float width, float height, fz_point center, float angle, fz_matrix pageMatrix);

// guard() の中で呼ぶ。state はチェック欄などの状態の名前（なければ nullptr）
void writeAppearance(fz_context* c, pdf_document* doc, pdf_annot* annot, const char* state, const Appearance& look, fz_matrix form);

void loadPage(const Document& document, int number, PageHandle& page, fz_matrix* matrix);

} // namespace pagiseal::pdf
