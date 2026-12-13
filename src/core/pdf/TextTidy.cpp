#include "core/pdf/TextTidy.h"

#include <cmath>
#include <vector>

namespace pagiseal::pdf {

namespace {

bool isCjk(const fz_stext_char* ch) { return ch && ch->c >= 0x2E80 && !(ch->c >= 0xAC00 && ch->c <= 0xD7AF); } // ハングルは分かち書きをする

void removeGuessedSpaces(fz_stext_line* line)
{
    for (fz_stext_char* ch = line->first_char; ch && ch->next; ch = ch->next)
        while (isCjk(ch) && ch->next && ch->next->c == ' ' && (ch->next->flags & FZ_STEXT_SYNTHETIC) && isCjk(ch->next->next))
            ch->next = ch->next->next;
}

// MuPDF は、縦書きの文字の位置と枠を 1 文字分ずらして返す。origin を字形を描く位置に、枠を文字のます目に直す
void fixVertical(fz_stext_line* line)
{
    line->bbox = fz_empty_rect;
    for (fz_stext_char* ch = line->first_char; ch; ch = ch->next) {
        const fz_point q = ch->quad.lr, side{ch->quad.ur.x - q.x, ch->quad.ur.y - q.y};
        const float up = 0.88f * ch->size, down = 0.12f * ch->size;
        ch->origin = q;
        ch->quad.ul = {q.x - line->dir.x * up, q.y - line->dir.y * up};
        ch->quad.ll = {q.x + line->dir.x * down, q.y + line->dir.y * down};
        ch->quad.ur = {ch->quad.ul.x + side.x, ch->quad.ul.y + side.y};
        ch->quad.lr = {ch->quad.ll.x + side.x, ch->quad.ll.y + side.y};
        line->bbox = fz_union_rect(line->bbox, fz_rect_from_quad(ch->quad));
    }
}

struct Place {
    fz_stext_block* block;
    fz_stext_line* line;
};

bool isSingle(const fz_stext_line* l) { return l->first_char && !l->first_char->next && isCjk(l->first_char); }

// a の真下に b がある
bool isBelow(const fz_stext_char* a, const fz_stext_char* b)
{
    const fz_rect p = fz_rect_from_quad(a->quad), q = fz_rect_from_quad(b->quad);
    const float step = q.y0 - p.y0;
    return std::fabs(a->size - b->size) < a->size * 0.1f && std::fabs(p.x0 + p.x1 - q.x0 - q.x1) < a->size * 0.6f && step > a->size * 0.5f
        && step < a->size * 1.35f;
}

void unlink(fz_stext_page* text, const Place& p)
{
    fz_stext_line* l = p.line;
    (l->prev ? l->prev->next : p.block->u.t.first_line) = l->next;
    (l->next ? l->next->prev : p.block->u.t.last_line) = l->prev;
    if (p.block->u.t.first_line)
        return;
    (p.block->prev ? p.block->prev->next : text->first_block) = p.block->next;
    (p.block->next ? p.block->next->prev : text->last_block) = p.block->prev;
}

} // namespace

void tidyText(fz_stext_page* text)
{
    std::vector<Place> lines;
    for (fz_stext_block* b = text->first_block; b; b = b->next)
        for (fz_stext_line* l = b->type == FZ_STEXT_BLOCK_TEXT ? b->u.t.first_line : nullptr; l; l = l->next) {
            removeGuessedSpaces(l);
            if (l->wmode)
                fixVertical(l);
            lines.push_back({b, l});
        }
    for (size_t first = 0; first < lines.size();) {
        size_t last = first;
        while (last + 1 < lines.size() && isSingle(lines[last].line) && isSingle(lines[last + 1].line)
               && isBelow(lines[last].line->first_char, lines[last + 1].line->first_char))
            ++last;
        if (last - first >= 2) { // 表の列などと間違えないよう、3 文字以上だけ
            fz_stext_line* line = lines[first].line;
            line->wmode = 1;
            line->dir = {0, 1};
            for (size_t i = first + 1; i <= last; ++i) {
                line->last_char->next = lines[i].line->first_char;
                line->last_char = lines[i].line->last_char;
                line->bbox = fz_union_rect(line->bbox, lines[i].line->bbox);
                unlink(text, lines[i]);
            }
            lines[first].block->bbox = fz_union_rect(lines[first].block->bbox, line->bbox);
        }
        first = last + 1;
    }
}

} // namespace pagiseal::pdf
