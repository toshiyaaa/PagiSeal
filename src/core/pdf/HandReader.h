#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace pagiseal::pdf {

// 8 ビットの白黒画像（借りるだけで、持たない）
struct GrayImage {
    const unsigned char* data = nullptr;
    int width = 0, height = 0;
    std::ptrdiff_t stride = 0;
};

// 文字の並びを囲む、少し傾いた長方形（画素）。angle は横の辺の傾き（-45〜45 度、ラジアン）
struct TextBox {
    float cx = 0, cy = 0, width = 0, height = 0, angle = 0;
};

// 読み取った文字。長い行は、いくつかに区切って読む
struct HandPiece {
    std::string text;
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0; // 画素
    float confidence = 0;                 // 0〜100
    bool spaceAfter = false;
};

// 手書きの文字を読む、小さな AI。この PC の中の CPU だけで動く。読み込みに時間がかかるので、1 度作って使い回す
class HandReader {
public:
    // folder は find.ort・read.ort・chars.txt の場所、runtime は ONNX Runtime のファイル。使えないときは例外を出す
    HandReader(const std::filesystem::path& folder, const std::filesystem::path& runtime);
    ~HandReader();
    std::vector<TextBox> find(const GrayImage& image);
    std::vector<HandPiece> read(const GrayImage& image, const TextBox& box, bool vertical, bool latinOnly);

private:
    struct Impl;
    std::unique_ptr<Impl> m;
};

// 読む順番。段組みは段ごとに、縦書きは右の行から
std::vector<size_t> readingOrder(const std::vector<TextBox>& boxes, bool vertical);

} // namespace pagiseal::pdf
