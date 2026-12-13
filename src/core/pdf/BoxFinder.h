// クリックした場所を囲む、小さな枠（チェック欄や表のます目）を探す
#pragma once

#include "core/pdf/Document.h"

#include <optional>

namespace pagiseal::pdf {

// at はページの左上が原点（pt）。枠の内側の範囲を返す。
// 描いた結果から探すので、線で描いた枠、文字の「□」、スキャンした紙のどれでも見つかる
std::optional<fz_rect> findBox(const Document& document, int page, fz_point at);

} // namespace pagiseal::pdf
