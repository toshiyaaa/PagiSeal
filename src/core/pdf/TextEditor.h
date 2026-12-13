#pragma once

#include "core/pdf/Document.h"
#include "core/pdf/FontEmbed.h"

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace pagiseal::pdf {

struct TextEditOptions {
    int occurrence = 0;                    // ページ内（line を指定したときは、その行の中）の何番目の一致か（0 から）
    FontFile fallbackFont;                 // 元のフォント（または font）に文字がないときに使うフォント
    int line = -1;                         // listLines の番号。-1 ならページ全体から探す
    bool paragraph = false;                // line を含む段落をすべて書き換え、幅に合わせて折り返す（find は使わない）
    FontFile font;                         // 指定すると、書体を変える
    float size = 0;                        // 0 なら元の大きさ
    std::optional<uint32_t> color;
    std::optional<float> spacing;          // 字間に足す長さ（pt）。なければ元のまま
    float pitch = 0;                       // 段落の行の間隔（文字の大きさの何倍か）。0 なら元のまま
    enum class Align { Keep, Left, Center, Right } align = Align::Keep; // 段落のそろえ方
};

// ページの本文の 1 行
struct TextLine {
    std::string text;
    fz_rect area{};
    float size = 0; // pt
    uint32_t color = 0;
    std::string font;
    float spacing = 0; // 字間に足されている長さ（pt）
    bool serif = false, bold = false, vertical = false;
    int block = 0; // 同じ段落の行は同じ番号
};
std::vector<TextLine> listLines(const Document& document, int page);

struct TextEditResult {
    std::string lineBefore;
    std::string substituted;   // 代わりのフォントで書いた文字
    fz_rect changedArea{};     // 変わった範囲（ページの左上が原点、pt）
    float shift = 0;           // 後ろの文字が動いた量（pt）
    bool overlapsNext = false; // 伸びた行が、右にある別の文字に重なった
    bool outsidePage = false;  // 行の終わりが用紙からはみ出した
};

// ページの本文にある 1 行の中の文字を書き換える。ほかの部分には触れない。
// 見つからない・対応していない場合は例外を投げ、文書は変えない。
TextEditResult replaceText(Document& document, int page, const std::string& find,
                           const std::string& replacement, const TextEditOptions& options = {});

// 本文の一部として書く文字。座標はページの左上が原点で、origin は文字の並びの基準線の始まり
struct TextPiece {
    std::string text;
    fz_point origin{};
    float size = 12;
    float width = 0; // 0 でなければ、この長さになるよう文字の幅を調整する
    float angle = 0; // 時計回り（度）
    uint32_t color = 0;
    bool vertical = false;
};
// 検索・コピーできる文字として書く。invisible なら見えない文字にする（文字認識の結果）
void addText(Document& document, const std::map<int, std::vector<TextPiece>>& pages, const FontFile& font, bool invisible);

} // namespace pagiseal::pdf
