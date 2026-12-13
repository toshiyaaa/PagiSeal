#pragma once

#include "core/pdf/Document.h"

namespace pagiseal::pdf {

// リンクを作る。target.page が 0 以上ならそのページへ、そうでなければ target.uri を開く
void addLink(Document& document, int page, const Link& target);
void deleteLink(Document& document, int page, int index);

} // namespace pagiseal::pdf
