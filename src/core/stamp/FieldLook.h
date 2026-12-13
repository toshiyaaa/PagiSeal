#pragma once

#include "core/pdf/Form.h"

namespace pagiseal::stamp {

// 入力欄の見た目。文字は輪郭の図形にするので、どの PC・どのソフトでも日本語が正しく見える
pdf::Appearance paintField(const pdf::Field& field);

} // namespace pagiseal::stamp
