#pragma once

#include "app/ToolDialog.h"
#include "core/pdf/Ocr.h"

namespace pagiseal::app {

void recognizeText(const ToolContext& tools);
std::filesystem::path ocrDataFolder(); // 学習データの場所
std::shared_ptr<pdf::HandReader> handReader(); // 手書きを読む部品。使えないときは空

// 読み取った文字の確認と修正。やめたら false
bool reviewText(const ToolContext& tools, std::map<int, pdf::OcrPage>& pages,
                const std::map<int, int>& turns = {}); // turns は、向きを直して読んだページと角度

} // namespace pagiseal::app
