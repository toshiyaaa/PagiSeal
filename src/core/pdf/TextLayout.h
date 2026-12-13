// 文字の並びを調べる、内部用の部品（実体は TextEditor.cpp）
#pragma once

#include "core/pdf/Guard.h"

#include <string>
#include <vector>

namespace pagiseal::pdf {

void appendUtf8(std::string& s, int rune);
bool isSerif(const std::string& fontName, bool flag);
// 行を段落にまとめる。PDF に段落の情報はないので、行間・左右の端・字下げ・文字の大きさから推定する
std::vector<std::vector<const fz_stext_line*>> groupParagraphs(const fz_stext_page* text);

} // namespace pagiseal::pdf
