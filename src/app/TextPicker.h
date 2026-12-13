// 文書の文字を探し、見つかったものを選んで、まとめて置き換える・墨消しの印を付ける
#pragma once

#include "app/ToolDialog.h"

namespace pagiseal::app {

void replaceAllText(const ToolContext& tools);
void markTextForRedaction(const ToolContext& tools);

// 墨消しで使う、個人情報などの形
struct TextPattern {
    QString id, name, expression;
};
std::vector<TextPattern> textPatterns();

// 探した 1 か所
struct PickedText {
    int page = 0;
    QString before, match, after;
    std::vector<fz_rect> areas;   // 墨消しの範囲
    int line = -1, occurrence = 0; // 置き換える行と、その中の何番目か
    QString replacement;
};
// text を、同じ長さのまま、全角の英数字と記号を半角にそろえる
QString halfWidth(const QString& text);
std::vector<PickedText> findPatterns(const pdf::Document& document, int page, const QStringList& expressions);
std::vector<PickedText> findInLines(const pdf::Document& document, int page, const QString& find, const QString& replacement, bool matchCase);
// 置き換える。できなかった場所の理由を返す
QStringList replaceInLines(pdf::Document& document, std::vector<PickedText> chosen);

} // namespace pagiseal::app
