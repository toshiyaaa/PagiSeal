#pragma once

#include <filesystem>

namespace pagiseal::pdf {

class Context;

// input を、最初のページから順に読み込みながら表示できる並び（リニアライズ）にして output に書く。
// 並びの決まりは ISO 32000 の付録 F。中身は変えない。input はパスワードのない、整理済みのファイルであること
void linearize(Context& context, const std::filesystem::path& input, const std::filesystem::path& output);

} // namespace pagiseal::pdf
