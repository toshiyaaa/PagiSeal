#pragma once

#include "app/ToolDialog.h"

namespace pagiseal::app {

void showAttachments(const ToolContext& tools);
void copyArea(const ToolContext& tools);     // 紙面を囲んで、画像としてコピー
void resizeSheets(const ToolContext& tools); // 用紙の大きさの変更
void searchFolder(const ToolContext& tools); // フォルダの中の PDF をまとめて検索

} // namespace pagiseal::app
