#pragma once

#include <mupdf/fitz.h>

namespace pagiseal::pdf {

// MuPDF が取り出した文字の並びを、日本語の文書に合わせて整える。領域はページごとにまとめて返されるので、つなぎ替えるだけでよい。
// ・字間の広い日本語の間に、推定で入れられた空白を取り除く
// ・横書きの文字を 1 つずつ下に並べて表した縦書き（1 文字ずつ別の行になっている）を、縦書きの 1 行にまとめる
void tidyText(fz_stext_page* text);

} // namespace pagiseal::pdf
