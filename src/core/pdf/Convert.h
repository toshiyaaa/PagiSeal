#pragma once

#include "core/pdf/PageContent.h"

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace pagiseal::pdf {

enum class ConvertFormat { Text, Csv, Word, Excel, PowerPoint };

// pages を変換して書き出す。progress は終えたページ数を受け取り、false を返すと中止（ファイルは作らない）。
// 戻り値は、書き出せたか（中止したら false）
bool convertDocument(const Document& document, const std::vector<int>& pages, ConvertFormat format,
                     const std::filesystem::path& output, const std::function<bool(int)>& progress = {});

} // namespace pagiseal::pdf
