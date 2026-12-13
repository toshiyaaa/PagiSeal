#pragma once

#include "app/ToolDialog.h"

namespace pagiseal::app {

void redactAreas(const ToolContext& tools);    // 紙面を囲んで印を付ける
void redactSelection(const ToolContext& tools); // 選んでいる文字に印を付ける
void redactPages(const ToolContext& tools);     // ページ全体に印を付ける
void applyRedaction(const ToolContext& tools);  // 印を付けた場所を消す
void cleanHidden(const ToolContext& tools);

} // namespace pagiseal::app
