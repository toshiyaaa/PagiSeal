#pragma once

#include "core/pdf/Document.h"

#include <vector>

namespace pagiseal::pdf {

// 墨消しの範囲に印を付ける。まだ何も消えない。座標はページの左上が原点（pt）
void markForRedaction(Document& document, int page, const std::vector<fz_rect>& areas);
int countRedactions(const Document& document);

struct RedactionOptions {
    bool removeTouchedArt = false; // 少しでも触れた線や図形を、丸ごと消す
};
// 印を付けた範囲の文字・画像・線を、データごと消して黒く塗る。
// 重なる注釈とフォームの欄、文書の構造の情報（読み上げ用の文字など）も消す
void applyRedactions(Document& document, const RedactionOptions& options);

// 画面に出ない情報
struct HiddenInfo {
    bool properties = false;  // 題名・作成者など
    int marks = 0;            // 注釈
    int attachments = 0;
    bool scripts = false;
    int hiddenTextPages = 0;  // 透明な文字のあるページ（文字認識の結果も含む）
    bool hiddenLayers = false;
    bool outline = false;
};
HiddenInfo findHidden(const Document& document);

struct CleanOptions {
    bool properties = false, marks = false, attachments = false, scripts = false, hiddenText = false, outline = false;
};
void removeHidden(Document& document, const CleanOptions& options);

} // namespace pagiseal::pdf
