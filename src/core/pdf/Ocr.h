#pragma once

#include "core/pdf/Document.h"

#include <functional>
#include <map>
#include <vector>

namespace pagiseal::pdf {

// 読み取った文字のまとまり。座標は、傾きを直す前のページの左上が原点（pt）
struct OcrWord {
    std::string text;
    fz_rect area{};      // 傾きを直した画像の上での範囲（ページの座標）
    float confidence = 0; // 0〜100
    bool vertical = false;
    int line = 0;
    bool spaceAfter = false;
};

struct OcrPage {
    std::vector<OcrWord> words;
    float angle = 0; // 元の画像の傾き（時計回り、度）
    float confidence() const;
};

enum class OcrDirection { Automatic, Horizontal, Vertical };

struct OcrOptions {
    std::filesystem::path data; // 学習データ（*.traineddata）のフォルダ
    bool japanese = true; // 英数字も読む。false なら英語だけの文書として読む
    OcrDirection direction = OcrDirection::Automatic;
    bool deskew = true;
    bool clean = true; // 影・薄い文字・小さな汚れを補正してから読む
    int dpi = 0; // 読み取る細かさ。0 なら自動
};

// 1 ページを読み取る。progress は 0〜100 を受け取り、false を返すと中止して空の結果になる
OcrPage recognize(const Document& document, int page, const OcrOptions& options, const std::function<bool(int)>& progress = {});

// 結果を、見えない文字としてページに重ねる
void addRecognizedText(Document& document, const std::map<int, OcrPage>& pages, const std::filesystem::path& font);

} // namespace pagiseal::pdf
