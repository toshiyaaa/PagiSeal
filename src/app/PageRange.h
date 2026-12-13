#pragma once

#include <QString>

#include <optional>
#include <vector>

class QWidget;

namespace pagiseal::app {

// 「1-3, 5, 8-」のような指定を、0 から始まるページ番号にする（書いた順、重複なし）。
// 全角の数字や記号も受け付ける。読み取れなければ nullopt
std::optional<std::vector<int>> parsePages(const QString& text, int count);

// ページの範囲を聞く。やめたときは空
std::vector<int> askPages(QWidget* parent, const QString& title, const QString& label, const QString& initial, int count);

} // namespace pagiseal::app
