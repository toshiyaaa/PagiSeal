#pragma once

#include "app/ToolDialog.h"

namespace pagiseal::app {

// 今の PDF と、ほかの PDF の違いを調べて並べて見せる
void comparePdf(const ToolContext& tools);
// 2 つのファイルを比べて、結果の画面を出す。before が前の文書
void compareFiles(const ToolContext& tools, const QString& before, const QString& after, const QString& beforeName, const QString& afterName,
                  const QString& beforePassword, const QString& afterPassword);

} // namespace pagiseal::app
