#include "core/pdf/TextSearch.h"

#include <mupdf/ucdn.h>

namespace pagiseal::pdf {

namespace {

bool isIgnored(char32_t c)
{
    return c <= 0x20 || c == 0xA0 || c == 0xAD || (c >= 0x2000 && c <= 0x200F) || c == 0x2028 || c == 0x2029
        || c == 0x3000 || c == 0xFEFF || c == 0xFFFD;
}

// 濁点・半濁点を、前の文字にまとめる（ｶﾞ → ガ）
bool composeMark(char32_t& previous, char32_t mark)
{
    if (mark == 0x309B || mark == 0xFF9E)
        mark = 0x3099;
    else if (mark == 0x309C || mark == 0xFF9F)
        mark = 0x309A;
    if (mark != 0x3099 && mark != 0x309A)
        return false;
    uint32_t composed = 0;
    if (!ucdn_compose(&composed, uint32_t(previous), uint32_t(mark)))
        return false;
    previous = composed;
    return true;
}

char32_t unify(char32_t c)
{
    if (c >= 'A' && c <= 'Z')
        return c + 32;
    if (c == 0x2010 || c == 0x2011 || c == 0x2212) // ハイフンとマイナス
        return '-';
    return c;
}

void append(FoldedText& out, char32_t code, int index)
{
    if (isIgnored(code))
        return;
    if (!out.text.empty() && composeMark(out.text.back(), code)) {
        out.source.back().last = index;
        return;
    }
    // 全角英数字、半角カタカナ、部首用の文字（⼀など）、合字、丸数字を、普通の文字に直す。
    // 「が」のように正規の分解を持つ文字は、そのまま残す
    uint32_t parts[18];
    uint32_t a = 0, b = 0;
    const bool canonicalPair = ucdn_decompose(code, &a, &b) && b != 0;
    const int count = canonicalPair ? 0 : ucdn_compat_decompose(code, parts);
    if (count == 0) {
        out.text.push_back(unify(code));
        out.source.push_back({index, index});
        return;
    }
    for (int i = 0; i < count; ++i) {
        if (isIgnored(parts[i]))
            continue;
        if (i > 0 && composeMark(out.text.back(), parts[i]))
            continue;
        out.text.push_back(unify(parts[i]));
        out.source.push_back({index, index});
    }
}

} // namespace

FoldedText foldForSearch(const std::u32string& text)
{
    FoldedText out;
    for (size_t i = 0; i < text.size(); ++i)
        append(out, text[i], int(i));
    return out;
}

FoldedText foldForSearch(const std::vector<TextChar>& chars)
{
    FoldedText out;
    out.text.reserve(chars.size());
    out.source.reserve(chars.size());
    for (size_t i = 0; i < chars.size(); ++i)
        append(out, chars[i].code, int(i));
    return out;
}

std::vector<TextMatch> findText(const FoldedText& page, const FoldedText& needle)
{
    std::vector<TextMatch> matches;
    if (needle.text.empty())
        return matches;
    for (size_t at = page.text.find(needle.text); at != std::u32string::npos;
         at = page.text.find(needle.text, at + needle.text.size()))
        matches.push_back({page.source[at].first, page.source[at + needle.text.size() - 1].last});
    return matches;
}

} // namespace pagiseal::pdf
