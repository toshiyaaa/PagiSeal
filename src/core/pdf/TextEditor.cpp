#include "core/pdf/TextEditor.h"

#include "core/pdf/TextLayout.h"
#include "core/pdf/TextTidy.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <set>

namespace pagiseal::pdf {
void appendUtf8(std::string& s, int rune)
{
    char buf[8];
    s.append(buf, fz_runetochar(buf, rune));
}

// フォントの中の印は正しくないことがあるため、名前を優先する
bool isSerif(const std::string& name, bool flag)
{
    for (const char* sans : {"Gothic", "gothic", "Sans", "Arial", "Helvetica", "Meiryo", "Calibri", "Verdana", "Goth"})
        if (name.find(sans) != std::string::npos)
            return false;
    for (const char* serif : {"Mincho", "mincho", "Serif", "Times", "Roman", "Ming", "Song", "Century", "Garamond"})
        if (name.find(serif) != std::string::npos)
            return true;
    return flag;
}

// 行を段落にまとめる。PDF に段落の情報はないので、行間・左右の端・字下げ・文字の大きさから推定する
std::vector<std::vector<const fz_stext_line*>> groupParagraphs(const fz_stext_page* text)
{
    struct Shape {
        float start, end, across, size;
        fz_point dir;
        bool usable;
    };
    const auto shapeOf = [](const fz_stext_line* l) {
        Shape s{1e9f, -1e9f, 0, 0, l->dir, l->first_char != nullptr};
        if (!s.usable)
            return s;
        const auto along = [&](fz_point p) { return p.x * l->dir.x + p.y * l->dir.y; };
        for (const fz_stext_char* ch = l->first_char; ch; ch = ch->next) {
            s.start = std::min(s.start, along(l->wmode ? ch->quad.ul : ch->quad.ll));
            s.end = std::max(s.end, along(l->wmode ? ch->quad.ll : ch->quad.lr));
        }
        const fz_quad& q = l->first_char->quad;
        const fz_point o = l->wmode ? fz_make_point((q.ul.x + q.lr.x) / 2, (q.ul.y + q.lr.y) / 2) : l->first_char->origin;
        s.across = o.y * l->dir.x - o.x * l->dir.y;
        s.size = l->first_char->size;
        return s;
    };
    std::vector<std::vector<const fz_stext_line*>> groups;
    Shape previous{};
    float pitch = 0, reach = 0; // reach は、段落の中で最も右の端
    // 文が終わったあとの、番号・記号・かっこ書きの見出しは、新しい段落
    const auto startsItem = [](const fz_stext_line* l, const fz_stext_line* before) {
        const auto last = [](const fz_stext_line* line) {
            int c = 0;
            for (const fz_stext_char* ch = line->first_char; ch; ch = ch->next)
                if (ch->c != ' ' && ch->c != 0x3000)
                    c = ch->c;
            return c;
        };
        const std::u32string ends = U"。．.：:）)", marks = U"・●○■□◆◇※★①②③④⑤⑥⑦⑧⑨⑩⑪⑫⑬⑭⑮⑯⑰⑱⑲⑳第";
        if (ends.find(char32_t(last(before))) == std::u32string::npos)
            return false;
        const int c = l->first_char->c;
        if ((c >= '0' && c <= '9') || (c >= 0xFF10 && c <= 0xFF19) || marks.find(char32_t(c)) != std::u32string::npos)
            return true;
        return c == '(' || c == 0xFF08; // （1）や（見出し）
    };
    const auto nextLine = [](const fz_stext_block* b, const fz_stext_line* l) -> const fz_stext_line* {
        if (l->next)
            return l->next;
        for (b = b->next; b; b = b->next)
            if (b->type == FZ_STEXT_BLOCK_TEXT && b->u.t.first_line)
                return b->u.t.first_line;
        return nullptr;
    };
    for (const fz_stext_block* b = text->first_block; b; b = b->next)
        for (const fz_stext_line* l = b->type == FZ_STEXT_BLOCK_TEXT ? b->u.t.first_line : nullptr; l; l = l->next) {
            const Shape s = shapeOf(l);
            const float step = s.across - previous.across, em = s.size;
            const float indent = previous.start - s.start;
            bool joins = !groups.empty() && s.usable && previous.usable && std::fabs(s.dir.x - previous.dir.x) < 0.01f
                      && std::fabs(s.dir.y - previous.dir.y) < 0.01f && std::fabs(s.size - previous.size) < 0.1f * em
                      && step > 0.9f * em && step < 2.3f * em && previous.end - previous.start > 12 * em && previous.end > s.end - 1.5f * em;
            joins = joins && (pitch == 0 ? indent > -0.6f * em && indent < 2.5f * em : std::fabs(indent) < 0.6f * em && std::fabs(step - pitch) < 0.25f * em);
            // 前の行が短ければ、そこで段落は終わっている
            joins = joins && previous.end > reach - 1.5f * em && !startsItem(l, groups.back().back());
            // 「(1)」のように、同じ高さに続きがある短い文字は、新しい段落の始まり
            if (joins && s.end - s.start < 5 * em)
                if (const fz_stext_line* n = nextLine(b, l)) {
                    const Shape other = shapeOf(n);
                    joins = !(other.usable && std::fabs(other.across - s.across) < 0.3f * em && other.start > s.end);
                }
            reach = joins ? std::max(reach, s.end) : s.end;
            if (joins) {
                pitch = step;
                groups.back().push_back(l);
            } else {
                pitch = 0;
                groups.push_back({l});
            }
            previous = s;
        }
    return groups;
}

namespace {

[[noreturn]] void fail(const std::string& message) { throw PdfError(FZ_ERROR_ARGUMENT, message); }

std::vector<int> decodeUtf8(const std::string& s)
{
    std::vector<int> out;
    const char* p = s.c_str();
    const char* end = p + s.size();
    while (p < end) {
        int rune = 0;
        p += fz_chartorune(&rune, p);
        out.push_back(rune);
    }
    return out;
}

struct Glyph {
    int unicode;
    fz_point origin;   // PDF の座標。縦書きでは、列の中央の上端
    float size;
    uint32_t argb;
    fz_font* font;
    bool synthetic;    // MuPDF が補った空白で、実際の文字はない
    fz_point drawn{};  // 字形を描く位置（横書きでは origin と同じ）
};

// PDF に書く 1 文字分の番号
struct Code {
    unsigned value = 0;
    int bytes = 1;
    float width = 0;   // 大きさ 1 のときの送り幅（縦書きでは、下へ進む長さ）
    fz_point shift{};  // 縦書きで、origin から見た字形の位置（字形の座標で引く）
};

// ページで使われているフォント。Unicode から文字の番号を逆引きする。
class PageFont {
public:
    PageFont(fz_context* ctx, pdf_document* doc, pdf_obj* obj) : m_ctx(ctx), m_obj(ctx), m_desc(ctx)
    {
        guard(ctx, [&] {
            m_obj.ref() = pdf_keep_obj(ctx, obj);
            pdf_obj* subtype = pdf_dict_get(ctx, obj, PDF_NAME(Subtype));
            m_type3 = pdf_name_eq(ctx, subtype, PDF_NAME(Type3));
            m_composite = pdf_name_eq(ctx, subtype, PDF_NAME(Type0));
            if (!m_type3)
                m_desc.ref() = pdf_load_font(ctx, doc, nullptr, obj);
        });
    }

    pdf_obj* object() const { return m_obj.get(); }
    bool vertical() const { return m_desc && m_desc->wmode == 1; }
    // 横書きのフォントの文字を、1 字ずつ下へ置いた縦書きとして扱う
    void setStacked() { m_stacked = !vertical(); }
    bool matches(const fz_font* font) const
    {
        if (!m_desc)
            return false;
        return m_desc->font == font;
    }
    bool sameName(fz_font* font) const
    {
        return m_desc && std::strcmp(fz_font_name(m_ctx, m_desc->font), fz_font_name(m_ctx, font)) == 0;
    }

    std::optional<Code> encode(int unicode)
    {
        if (!m_desc)
            return {};
        if (!m_built)
            build();
        const auto [first, last] = m_codes.equal_range(unicode);
        for (auto it = first; it != last; ++it)
            if (hasShape(unicode, it->second.cid))
                return placed(it->second.code);
        return {};
    }
    // 字形がなくても、番号だけ分かればよいとき（元の文字の位置を調べるとき）に使う
    std::optional<Code> find(int unicode)
    {
        if (const auto code = encode(unicode))
            return code;
        const auto it = m_codes.find(unicode);
        return it == m_codes.end() ? std::nullopt : std::optional(placed(it->second.code));
    }

private:
    struct Entry {
        Code code;
        int cid;
    };

    Code placed(Code code) const { return m_stacked ? Code{code.value, code.bytes, 1, {code.width / 2, 0.88f}} : code; }

    int unicodeOf(int cid) const
    {
        if (m_desc->to_unicode) {
            int buf[PDF_MRANGE_CAP];
            const int n = pdf_lookup_cmap_full(m_desc->to_unicode, cid, buf);
            if (n == 1)
                return buf[0];
            if (n > 1)
                return 0;
        }
        return size_t(cid) < m_desc->cid_to_ucs_len ? m_desc->cid_to_ucs[cid] : 0;
    }

    void addRange(unsigned low, unsigned high, int bytes)
    {
        high = std::min(high, 0xFFFFu);
        for (unsigned value = low; value <= high; ++value) {
            const int cid = pdf_lookup_cmap(m_desc->encoding, value);
            if (cid < 0)
                continue;
            const int unicode = unicodeOf(cid);
            if (unicode <= 0)
                continue;
            Code code{value, bytes, float(pdf_lookup_hmtx(m_ctx, m_desc.get(), cid).w) / 1000.0f, {}};
            if (vertical()) {
                const pdf_vmtx v = pdf_lookup_vmtx(m_ctx, m_desc.get(), cid);
                code.width = -v.w / 1000.0f;
                code.shift = {v.x / 1000.0f, v.y / 1000.0f};
            }
            m_codes.emplace(unicode, Entry{code, cid});
        }
    }

    void build()
    {
        m_built = true;
        if (!m_composite) {
            addRange(0, 255, 1);
            return;
        }
        // 基になる CMap の範囲も含めて調べる
        for (const pdf_cmap* map = m_desc->encoding; map; map = map->usecmap) {
            for (int i = 0; i < map->codespace_len; ++i)
                if (map->codespace[i].n <= 2)
                    addRange(map->codespace[i].low, map->codespace[i].high, map->codespace[i].n);
            if (map->codespace_len > 0)
                break;
        }
    }

    // サブセットのフォントでは、番号があっても字形が抜かれていることがある
    bool hasShape(int unicode, int cid)
    {
        if (unicode == ' ' || unicode == 0x3000 || unicode == 0xA0)
            return true;
        bool found = false;
        guard(m_ctx, [&] {
            const int gid = pdf_font_cid_to_gid(m_ctx, m_desc.get(), cid);
            if (gid <= 0)
                return;
            fz_path* path = fz_outline_glyph(m_ctx, m_desc->font, gid, fz_identity);
            if (path) {
                const fz_rect box = fz_bound_path(m_ctx, path, nullptr, fz_identity);
                found = !fz_is_empty_rect(box) && (!(vertical() || m_stacked) || fitsVertical(unicode, box));
                fz_drop_path(m_ctx, path);
            }
        });
        return found;
    }

    // 縦書きのフォントには、同じ文字の横書き用と縦書き用の字形が入っていることがある。縦書き用かどうかを形で見分ける
    static bool fitsVertical(int unicode, const fz_rect& box)
    {
        const std::u32string corner = U"、。，．", along = U"ー―—…‥〜～－", across = U"「」『』（）［］【】〔〕〈〉《》｛｝";
        const char32_t c = char32_t(unicode);
        if (corner.find(c) != std::u32string::npos)
            return (box.x0 + box.x1) / 2 > 0.5f && (box.y0 + box.y1) / 2 > 0.4f;
        if (along.find(c) != std::u32string::npos)
            return box.y1 - box.y0 > box.x1 - box.x0;
        if (across.find(c) != std::u32string::npos)
            return box.x1 - box.x0 > box.y1 - box.y0;
        return true;
    }

    fz_context* m_ctx;
    ObjHandle m_obj;
    FontDescHandle m_desc;
    bool m_type3 = false;
    bool m_composite = false;
    bool m_built = false;
    bool m_stacked = false;
    std::multimap<int, Entry> m_codes;
};

// 書き込む文字の並び。同じフォント・大きさ・色が続く間は 1 つの命令にまとめる。
struct Run {
    struct Piece {
        float adjust; // この文字列の前の字間調整（TJ の数値）
        std::string bytes;
    };
    std::string font;
    float size;
    uint32_t argb;
    fz_point origin;
    std::vector<Piece> pieces;
};

class RunBuilder {
public:
    RunBuilder(fz_point direction, bool vertical, bool stacked) : m_dir(direction), m_vertical(vertical), m_stacked(stacked) {}

    void add(const std::string& font, const Code& code, float size, uint32_t argb, fz_point origin)
    {
        const float offset = (origin.x - m_next.x) * m_dir.x + (origin.y - m_next.y) * m_dir.y;
        const float drift = (origin.y - m_next.y) * m_dir.x - (origin.x - m_next.x) * m_dir.y;
        const bool sameRun = !m_stacked && !m_runs.empty() && font == m_runs.back().font && size == m_runs.back().size &&
                             argb == m_runs.back().argb && std::fabs(drift) < 0.01f * size &&
                             std::fabs(offset) < 3 * size;
        if (!sameRun)
            m_runs.push_back({font, size, argb, origin, {{0, {}}}});
        else if (std::fabs(offset) > 0.0005f * size)
            m_runs.back().pieces.push_back({(m_vertical ? offset : -offset) / size * 1000, {}});
        std::string& bytes = m_runs.back().pieces.back().bytes;
        if (code.bytes == 2)
            bytes += char(code.value >> 8);
        bytes += char(code.value & 255);
        m_next = {origin.x + m_dir.x * code.width * size, origin.y + m_dir.y * code.width * size};
    }

    std::vector<Run> take() { return std::move(m_runs); }

private:
    fz_point m_dir;
    bool m_vertical;
    bool m_stacked; // 1 字ずつ位置を指定する
    std::vector<Run> m_runs;
    fz_point m_next{};
};

// 元の文字を抜き、同じ場所に新しい文字を入れる。
// ・文字の順番が変わると、コピー・検索・読み上げの順番が崩れるため、ページの最後には足さない
// ・文字のまとまり（BT〜ET）ごとに切り抜きの枠が違うことがあるため、元と同じまとまりの直後に書き戻す
// 1 回目は runs を空にして各文字がどのまとまりにあるかを調べ、2 回目で書き込む。
struct Rewrite {
    const std::vector<Glyph>& targets;
    fz_point direction;
    std::vector<int> objectOf; // 各文字が入っていたまとまりの番号（-1：見つからない）
    std::vector<std::vector<Run>> runs;
    fz_point textAxis; // 文字の横の向き
    int object = 0;
};

int textFilter(fz_context*, void* opaque, int*, int, fz_matrix trm, fz_matrix ctm, fz_rect, int, float, float)
{
    auto* rewrite = static_cast<Rewrite*>(opaque);
    const fz_matrix m = fz_concat(trm, ctm);
    for (size_t i = 0; i < rewrite->targets.size(); ++i) {
        const Glyph& g = rewrite->targets[i];
        const float tolerance = std::max(0.05f, g.size * 0.02f);
        if (std::fabs(m.e - g.drawn.x) < tolerance && std::fabs(m.f - g.drawn.y) < tolerance) {
            if (rewrite->objectOf[i] < 0)
                rewrite->objectOf[i] = rewrite->object;
            return 1;
        }
    }
    return 0;
}

void showRun(fz_context* ctx, pdf_document* doc, pdf_processor* out, const Run& run, fz_point dir)
{
    pdf_obj* array = nullptr;
    fz_var(array);
    fz_try(ctx)
    {
        array = pdf_new_array(ctx, doc, int(run.pieces.size()) * 2);
        for (const Run::Piece& piece : run.pieces) {
            if (piece.adjust != 0)
                pdf_array_push_real(ctx, array, piece.adjust);
            pdf_array_push_string(ctx, array, piece.bytes.data(), piece.bytes.size());
        }
        out->op_rg(ctx, out, (run.argb >> 16 & 255) / 255.0f, (run.argb >> 8 & 255) / 255.0f,
                   (run.argb & 255) / 255.0f);
        out->op_Tf(ctx, out, run.font.c_str(), nullptr, run.size);
        out->op_Tm(ctx, out, dir.x, dir.y, -dir.y, dir.x, run.origin.x, run.origin.y);
        out->op_TJ(ctx, out, array);
    }
    fz_always(ctx) pdf_drop_obj(ctx, array);
    fz_catch(ctx) fz_rethrow(ctx);
}

// 文字のまとまり（BT〜ET）の直後に呼ばれる。前後の q と Q は MuPDF が付ける
void insertText(fz_context* ctx, void* opaque, pdf_document* doc, pdf_processor* out, fz_matrix ctm)
{
    auto* rewrite = static_cast<Rewrite*>(opaque);
    const size_t object = size_t(rewrite->object++);
    if (object >= rewrite->runs.size() || rewrite->runs[object].empty())
        return;
    fz_matrix inverse;
    if (fz_try_invert_matrix(&inverse, ctm))
        return; // 大きさが 0 の場所。後の検査で見つかり、編集を取り消す
    out->op_cm(ctx, out, inverse.a, inverse.b, inverse.c, inverse.d, inverse.e, inverse.f);
    out->op_BT(ctx, out);
    out->op_Tc(ctx, out, 0);
    out->op_Tw(ctx, out, 0);
    out->op_Tz(ctx, out, 100);
    out->op_Ts(ctx, out, 0);
    out->op_Tr(ctx, out, 0);
    for (const Run& run : rewrite->runs[object])
        showRun(ctx, doc, out, run, rewrite->textAxis);
    out->op_ET(ctx, out);
}

// 1 つの BT〜ET に何行も入っている PDF でも元の位置に挿入できるよう、
// 行の移動（Td・TD・Tm・T*・'・"）ごとに BT〜ET を区切ってから MuPDF の処理に渡す。
class TextObjectSplitter {
public:
    explicit TextObjectSplitter(pdf_sanitize_filter_options* options) : m_options(options) {}

    static pdf_processor* create(fz_context* ctx, pdf_document* doc, pdf_processor* chain, int structParents,
                                 fz_matrix transform, pdf_filter_options* options, void* opaque)
    {
        auto* self = static_cast<TextObjectSplitter*>(opaque);
        pdf_processor* p =
            pdf_new_sanitize_filter(ctx, doc, chain, structParents, transform, options, self->m_options);
        self->m_base = *p;
        s_current = self;
        p->op_q = [](fz_context* c, pdf_processor* q) {
            s_current->m_stack.push_back(s_current->m_state);
            s_current->m_base.op_q(c, q);
        };
        p->op_Q = [](fz_context* c, pdf_processor* q) {
            if (!s_current->m_stack.empty()) {
                s_current->m_state = s_current->m_stack.back();
                s_current->m_stack.pop_back();
            }
            s_current->m_base.op_Q(c, q);
        };
        p->op_BT = [](fz_context* c, pdf_processor* q) {
            s_current->m_line = fz_identity;
            s_current->m_inText = true;
            s_current->m_textDepth = s_current->m_depth;
            s_current->m_base.op_BT(c, q);
        };
        p->op_ET = [](fz_context* c, pdf_processor* q) {
            s_current->m_inText = false;
            s_current->m_base.op_ET(c, q);
        };
        p->op_BMC = [](fz_context* c, pdf_processor* q, const char* tag) {
            ++s_current->m_depth;
            s_current->m_base.op_BMC(c, q, tag);
        };
        p->op_BDC = [](fz_context* c, pdf_processor* q, const char* tag, pdf_obj* raw, pdf_obj* cooked) {
            ++s_current->m_depth;
            s_current->m_base.op_BDC(c, q, tag, raw, cooked);
        };
        p->op_EMC = [](fz_context* c, pdf_processor* q) {
            --s_current->m_depth;
            s_current->m_base.op_EMC(c, q);
        };
        p->op_TL = [](fz_context* c, pdf_processor* q, float leading) {
            s_current->m_state.leading = leading;
            s_current->m_base.op_TL(c, q, leading);
        };
        p->op_Tr = [](fz_context* c, pdf_processor* q, int render) {
            s_current->m_state.render = render;
            s_current->m_base.op_Tr(c, q, render);
        };
        p->op_Tm = [](fz_context* c, pdf_processor* q, float a, float b, float cc, float d, float e, float f) {
            s_current->moveTo(c, q, fz_make_matrix(a, b, cc, d, e, f));
        };
        p->op_Td = [](fz_context* c, pdf_processor* q, float x, float y) { s_current->moveBy(c, q, x, y); };
        p->op_TD = [](fz_context* c, pdf_processor* q, float x, float y) {
            s_current->m_state.leading = -y;
            s_current->m_base.op_TL(c, q, -y);
            s_current->moveBy(c, q, x, y);
        };
        p->op_Tstar = [](fz_context* c, pdf_processor* q) {
            s_current->moveBy(c, q, 0, -s_current->m_state.leading);
        };
        p->op_squote = [](fz_context* c, pdf_processor* q, char* str, size_t len) {
            s_current->moveBy(c, q, 0, -s_current->m_state.leading);
            s_current->m_base.op_Tj(c, q, str, len);
        };
        p->op_dquote = [](fz_context* c, pdf_processor* q, float aw, float ac, char* str, size_t len) {
            s_current->m_base.op_Tw(c, q, aw);
            s_current->m_base.op_Tc(c, q, ac);
            s_current->moveBy(c, q, 0, -s_current->m_state.leading);
            s_current->m_base.op_Tj(c, q, str, len);
        };
        return p;
    }

private:
    struct State {
        float leading = 0;
        int render = 0;
    };

    void moveBy(fz_context* ctx, pdf_processor* p, float x, float y)
    {
        moveTo(ctx, p, fz_pre_translate(m_line, x, y));
    }
    void moveTo(fz_context* ctx, pdf_processor* p, fz_matrix line)
    {
        // 文字を切り抜きに使う場合（Tr 4〜7）と、タグの範囲が食い違う場合は区切らない
        if (m_inText && m_state.render < 4 && m_depth == m_textDepth) {
            m_base.op_ET(ctx, p);
            m_base.op_BT(ctx, p);
        }
        m_line = line;
        m_base.op_Tm(ctx, p, line.a, line.b, line.c, line.d, line.e, line.f);
    }

    static thread_local TextObjectSplitter* s_current;
    pdf_sanitize_filter_options* m_options;
    pdf_processor m_base{};
    std::vector<State> m_stack;
    State m_state;
    fz_matrix m_line = fz_identity;
    bool m_inText = false;
    int m_depth = 0;
    int m_textDepth = 0;
};
thread_local TextObjectSplitter* TextObjectSplitter::s_current = nullptr;

std::string utf8Of(int unicode)
{
    std::string s;
    appendUtf8(s, unicode);
    return s;
}

class Hidden : public PdfError {
public:
    using PdfError::PdfError;
};

// 文字の並びを、ページの内容に足す命令にする
std::string commandsOf(const std::vector<Run>& runs, fz_point dir)
{
    std::string out = "BT\n";
    char text[200];
    for (const Run& run : runs) {
        fz_snprintf(text, sizeof text, "%g %g %g rg /%s %g Tf %g %g %g %g %g %g Tm [", (run.argb >> 16 & 255) / 255.0f,
                    (run.argb >> 8 & 255) / 255.0f, (run.argb & 255) / 255.0f, run.font.c_str(), run.size, dir.x, dir.y, -dir.y, dir.x,
                    run.origin.x, run.origin.y);
        out += text;
        for (const Run::Piece& piece : run.pieces) {
            fz_snprintf(text, sizeof text, "%g <", piece.adjust);
            out += text;
            for (const char ch : piece.bytes) {
                fz_snprintf(text, sizeof text, "%02x", static_cast<unsigned char>(ch));
                out += text;
            }
            out += ">";
        }
        out += "] TJ\n";
    }
    return out + "ET\n";
}

// ページの内容の最後に、命令を足す。元の内容は q と Q ではさむ
void appendContent(fz_context* ctx, pdf_document* doc, pdf_obj* page, const std::string& commands)
{
    fz_buffer* buffer = nullptr;
    pdf_obj* merged = nullptr;
    fz_var(buffer);
    fz_var(merged);
    fz_try(ctx)
    {
        pdf_obj* contents = pdf_dict_get(ctx, page, PDF_NAME(Contents));
        merged = pdf_new_array(ctx, doc, 4);
        buffer = fz_new_buffer_from_copied_data(ctx, reinterpret_cast<const unsigned char*>("q\n"), 2);
        pdf_array_push_drop(ctx, merged, pdf_add_stream(ctx, doc, buffer, nullptr, 0));
        if (pdf_is_array(ctx, contents))
            for (int i = 0; i < pdf_array_len(ctx, contents); ++i)
                pdf_array_push(ctx, merged, pdf_array_get(ctx, contents, i));
        else if (contents)
            pdf_array_push(ctx, merged, contents);
        fz_drop_buffer(ctx, buffer);
        buffer = nullptr;
        buffer = fz_new_buffer_from_copied_data(ctx, reinterpret_cast<const unsigned char*>(commands.data()), commands.size());
        pdf_array_push_drop(ctx, merged, pdf_add_stream(ctx, doc, buffer, nullptr, 0));
        pdf_dict_put(ctx, page, PDF_NAME(Contents), merged);
    }
    fz_always(ctx)
    {
        fz_drop_buffer(ctx, buffer);
        pdf_drop_obj(ctx, merged);
    }
    fz_catch(ctx) fz_rethrow(ctx);
}

} // namespace

std::vector<TextLine> listLines(const Document& document, int pageNumber)
{
    fz_context* ctx = document.ctx();
    StextHandle text(ctx);
    guard(ctx, [&] {
        fz_stext_options opts{};
        opts.flags = FZ_STEXT_PRESERVE_LIGATURES | FZ_STEXT_PRESERVE_WHITESPACE;
        text.ref() = fz_new_stext_page_from_page_number(ctx, &document.pdf()->super, pageNumber, &opts);
        tidyText(text.get());
    });
    std::vector<TextLine> lines;
    int block = -1;
    for (const auto& group : groupParagraphs(text.get())) {
        ++block;
        for (const fz_stext_line* l : group) {
            TextLine line;
            line.area = fz_empty_rect;
            line.block = block;
            line.vertical = l->wmode != 0;
            for (fz_stext_char* ch = l->first_char; ch; ch = ch->next) {
                appendUtf8(line.text, ch->c);
                line.area = fz_union_rect(line.area, fz_rect_from_quad(ch->quad));
            }
            if (const fz_stext_char* first = l->first_char) {
                line.size = first->size;
                line.color = first->argb & 0xFFFFFF;
                line.font = fz_font_name(ctx, first->font);
                line.serif = isSerif(line.font, fz_font_is_serif(ctx, first->font) != 0);
                line.bold = fz_font_is_bold(ctx, first->font);
            }
            std::vector<float> gaps;
            for (const fz_stext_char* ch = l->first_char; ch && ch->next; ch = ch->next)
                if (!(ch->flags & FZ_STEXT_SYNTHETIC) && !(ch->next->flags & FZ_STEXT_SYNTHETIC))
                    gaps.push_back(line.vertical ? ch->next->origin.y - ch->origin.y - ch->size : ch->next->quad.ul.x - ch->quad.ur.x);
            if (!gaps.empty()) {
                std::nth_element(gaps.begin(), gaps.begin() + std::ptrdiff_t(gaps.size() / 2), gaps.end());
                const float gap = gaps[gaps.size() / 2];
                line.spacing = std::fabs(gap) < 0.02f * line.size || std::fabs(gap) > 0.5f * line.size ? 0 : gap;
            }
            lines.push_back(std::move(line));
        }
    }
    return lines;
}

void addText(Document& document, const std::map<int, std::vector<TextPiece>>& pages, const FontFile& fontFile, bool invisible)
{
    fz_context* ctx = document.ctx();
    pdf_document* doc = document.pdf();
    AddedFont font(fontFile);
    document.operation("Add text", [&] {
        // 横書き用と縦書き用。縦書きは、文字を下へ並べる書体として登録する
        ObjHandle object(ctx), tall(ctx);
        const auto anyVertical = std::any_of(pages.begin(), pages.end(), [](const auto& p) {
            return std::any_of(p.second.begin(), p.second.end(), [](const TextPiece& t) { return t.vertical; });
        });
        // 先に、使う文字をすべて覚えさせてから登録する
        for (const auto& [number, pieces] : pages)
            for (const TextPiece& piece : pieces)
                for (const int rune : decodeUtf8(piece.text))
                    if (font.encode(rune, piece.vertical) == 0 && !invisible)
                        fail("この書体には「" + utf8Of(rune) + "」がありません");
        font.add(ctx, doc, false, object);
        if (anyVertical)
            guard(ctx, [&] {
                tall.ref() = pdf_add_new_dict(ctx, doc, 8);
                for (int i = 0; i < pdf_dict_len(ctx, object.get()); ++i)
                    pdf_dict_put(ctx, tall.get(), pdf_dict_get_key(ctx, object.get(), i), pdf_dict_get_val(ctx, object.get(), i));
                pdf_dict_put_name(ctx, tall.get(), PDF_NAME(Encoding), "Identity-V");
            });
        for (const auto& [number, pieces] : pages) {
            PageHandle page(ctx);
            fz_matrix toScreen{};
            guard(ctx, [&] {
                page.ref() = pdf_load_page(ctx, doc, number);
                fz_rect box;
                pdf_page_transform(ctx, page.get(), &box, &toScreen);
            });
            const fz_matrix toPdf = fz_invert_matrix(toScreen);
            std::string out = "Q\nq\nBT\n";
            out += invisible ? "3 Tr\n" : "0 Tr\n";
            char number8[200];
            for (const TextPiece& piece : pieces) {
                struct Cell {
                    int gid;
                    float width;
                };
                std::vector<Cell> cells;
                float natural = 0;
                for (const int rune : decodeUtf8(piece.text)) {
                    const int code = font.encode(rune, piece.vertical);
                    if (code == 0)
                        continue;
                    cells.push_back({code, font.width(code)});
                    natural += cells.back().width * piece.size;
                }
                if (cells.empty() || natural <= 0)
                    continue;
                const float stretch = piece.width > 0 && !piece.vertical ? piece.width / natural : 1;
                fz_snprintf(number8, sizeof number8, "/%s %g Tf %g %g %g rg\n", piece.vertical ? "PgSTall" : "PgSText", piece.size, float(piece.color >> 16 & 255) / 255,
                            float(piece.color >> 8 & 255) / 255, float(piece.color & 255) / 255);
                out += number8;
                const auto place = [&](fz_point at) {
                    // 文字の座標（上向き）→ 画面で見たページ → PDF の座標
                    fz_matrix m = fz_concat(fz_scale(stretch, -1), fz_rotate(piece.angle));
                    m = fz_concat(fz_concat(m, fz_translate(at.x, at.y)), toPdf);
                    fz_snprintf(number8, sizeof number8, "%g %g %g %g %g %g Tm\n", m.a, m.b, m.c, m.d, m.e, m.f);
                    out += number8;
                };
                const auto show = [&](int gid) {
                    fz_snprintf(number8, sizeof number8, "%04x", gid);
                    out += number8;
                };
                if (piece.vertical) { // 基準は、列の中央の上端。文字の間隔は字間で合わせる
                    place({piece.origin.x + piece.size / 2, piece.origin.y});
                    fz_snprintf(number8, sizeof number8, "%g Tc\n", piece.width > 0 ? piece.size - piece.width / float(cells.size()) : 0.f);
                    out += number8;
                } else {
                    place(piece.origin);
                }
                out += "<";
                for (const Cell& cell : cells)
                    show(cell.gid);
                out += piece.vertical ? "> Tj 0 Tc\n" : "> Tj\n";
            }
            out += "ET\nQ\n";
            guard(ctx, [&] {
                pdf_obj* resources = pdf_dict_get_inheritable(ctx, page->obj, PDF_NAME(Resources));
                pdf_obj* own = resources ? pdf_copy_dict(ctx, resources) : pdf_new_dict(ctx, doc, 2);
                pdf_dict_put_drop(ctx, page->obj, PDF_NAME(Resources), own);
                pdf_obj* old = pdf_dict_get(ctx, own, PDF_NAME(Font));
                pdf_obj* fonts = old ? pdf_copy_dict(ctx, old) : pdf_new_dict(ctx, doc, 4);
                pdf_dict_put_drop(ctx, own, PDF_NAME(Font), fonts);
            });
            // ページごとに、使われていない名前を選ぶ
            std::string name = "PgSText0";
            for (int serial = 0;; name = "PgSText" + std::to_string(++serial)) {
                pdf_obj* used = nullptr;
                guard(ctx, [&] { used = pdf_dict_gets(ctx, pdf_dict_getp(ctx, page->obj, "Resources/Font"), name.c_str()); });
                if (!used)
                    break;
            }
            const std::string tallName = name + "V";
            for (const auto& [from, to] : {std::pair<std::string, std::string>{"/PgSText ", name}, {"/PgSTall ", tallName}})
                for (size_t at = 0; (at = out.find(from, at)) != std::string::npos; at += to.size() + 2)
                    out.replace(at, from.size(), "/" + to + " ");
            guard(ctx, [&] {
                pdf_dict_puts(ctx, pdf_dict_getp(ctx, page->obj, "Resources/Font"), name.c_str(), object.get());
                if (tall)
                    pdf_dict_puts(ctx, pdf_dict_getp(ctx, page->obj, "Resources/Font"), tallName.c_str(), tall.get());
                appendContent(ctx, doc, page->obj, out);
            });
        }
    });
}

TextEditResult replaceText(Document& document, int pageNumber, const std::string& find,
                           const std::string& replacement, const TextEditOptions& options)
{
    fz_context* ctx = document.ctx();
    pdf_document* doc = document.pdf();
    const std::vector<int> needle = decodeUtf8(find);
    const std::vector<int> newText = decodeUtf8(replacement);
    if (needle.empty() && !options.paragraph)
        fail("探す文字がありません");
    if (options.paragraph && options.line < 0)
        fail("段落が指定されていません");

    PageHandle page(ctx);
    StextHandle text(ctx);
    fz_rect mediabox{};
    fz_matrix toScreen{};
    guard(ctx, [&] {
        page.ref() = pdf_load_page(ctx, doc, pageNumber);
        pdf_page_transform(ctx, page.get(), &mediabox, &toScreen);
        fz_stext_options opts{};
        opts.flags = FZ_STEXT_PRESERVE_LIGATURES | FZ_STEXT_PRESERVE_WHITESPACE;
        text.ref() = fz_new_stext_page_from_page(ctx, &page->super, &opts);
        tidyText(text.get());
    });
    const fz_matrix toPdf = fz_invert_matrix(toScreen);
    const float unit = fz_matrix_expansion(toPdf);

    // 1. 行を探す
    std::vector<Glyph> line;
    size_t start = 0;
    fz_point direction{1, 0};
    int remaining = options.occurrence;
    const fz_stext_line* found = nullptr;
    std::vector<fz_point> lineStarts; // 段落の、各行の始まり
    int number = 0;
    const auto paragraphs = groupParagraphs(text.get());
    for (size_t g = 0; g < paragraphs.size() && !found; ++g) {
        for (size_t k = 0; k < paragraphs[g].size() && !found; ++k) {
            const fz_stext_line* l = paragraphs[g][k];
            if (options.line >= 0 && number++ != options.line)
                continue;
            if (options.paragraph) {
                for (const fz_stext_line* each : paragraphs[g]) {
                    lineStarts.push_back(fz_transform_point(each->first_char->origin, toPdf));
                    for (fz_stext_char* ch = each->first_char; ch; ch = ch->next)
                        line.push_back({ch->c, fz_transform_point(ch->origin, toPdf), ch->size * unit, ch->argb,
                                        ch->font, (ch->flags & FZ_STEXT_SYNTHETIC) != 0});
                }
                found = l;
                direction = fz_normalize_vector(fz_transform_vector(l->dir, toPdf));
                break;
            }
            line.clear();
            for (fz_stext_char* ch = l->first_char; ch; ch = ch->next)
                line.push_back({ch->c, fz_transform_point(ch->origin, toPdf), ch->size * unit, ch->argb,
                                ch->font, (ch->flags & FZ_STEXT_SYNTHETIC) != 0});
            auto from = line.begin();
            while (true) {
                auto it = std::search(from, line.end(), needle.begin(), needle.end(),
                                      [](const Glyph& g, int c) { return g.unicode == c; });
                if (it == line.end())
                    break;
                if (remaining-- == 0) {
                    found = l;
                    start = size_t(it - line.begin());
                    direction = fz_normalize_vector(fz_transform_vector(l->dir, toPdf));
                    break;
                }
                from = it + 1;
            }
        }
    }
    if (!found)
        fail("文字が見つかりません: " + find);

    TextEditResult result;
    for (const Glyph& g : line)
        appendUtf8(result.lineBefore, g.unicode);

    // 2. ページのフォントを読み込む
    std::vector<std::unique_ptr<PageFont>> fonts;
    std::set<std::string> usedNames;
    {
        pdf_obj* dict = nullptr;
        int count = 0;
        guard(ctx, [&] {
            dict = pdf_dict_get(ctx, pdf_page_resources(ctx, page.get()), PDF_NAME(Font));
            count = pdf_dict_len(ctx, dict);
        });
        for (int i = 0; i < count; ++i) {
            pdf_obj* value = nullptr;
            const char* name = nullptr;
            guard(ctx, [&] {
                value = pdf_dict_get_val(ctx, dict, i);
                name = pdf_to_name(ctx, pdf_dict_get_key(ctx, dict, i));
            });
            usedNames.insert(name);
            try {
                fonts.push_back(std::make_unique<PageFont>(ctx, doc, value));
            } catch (const PdfError&) {
                // 読めないフォントは、使う文字に当たったときに知らせる
            }
        }
    }
    auto fontOf = [&](const Glyph& g) -> PageFont* {
        for (auto& f : fonts)
            if (f->matches(g.font))
                return f.get();
        for (auto& f : fonts)
            if (f->sameName(g.font))
                return f.get();
        return nullptr;
    };
    std::vector<std::pair<std::string, pdf_obj*>> newFonts; // ページに登録する名前とフォント
    std::map<PageFont*, std::string> names;
    int serial = 0;
    auto uniqueName = [&] {
        std::string name;
        do
            name = "PgS" + std::to_string(serial++);
        while (usedNames.count(name));
        return name;
    };
    auto nameOf = [&](PageFont* f) -> const std::string& {
        auto [it, added] = names.try_emplace(f);
        if (added) {
            it->second = uniqueName();
            newFonts.emplace_back(it->second, f->object());
        }
        return it->second;
    };

    // 3. 置き換える文字を並べる
    auto along = [&](fz_point p) { return p.x * direction.x + p.y * direction.y; };
    const size_t stop = options.paragraph ? line.size() : start + needle.size();
    while (options.paragraph && start + 1 < line.size() && line[start].synthetic)
        ++start;
    Glyph style = line[start];
    PageFont* styleFont = fontOf(style);
    if (!styleFont)
        fail("この文字は、部品（フォーム XObject）の中にあるか特殊なフォントのため、まだ編集できません");
    const bool vertical = found->wmode != 0;
    const bool stacked = vertical && !styleFont->vertical(); // 横書きのフォントで、1 字ずつ下へ置いてある
    if (stacked)
        for (auto& f : fonts)
            f->setStacked();
    if (!vertical && styleFont->vertical())
        fail("この縦書きの文字は特殊な書き方のため、まだ編集できません");
    // 文字の横の向きと、上の向き。縦書きでは、文字は立ったまま下へ並ぶ
    const fz_point axis = vertical ? fz_point{-direction.y, direction.x} : direction;
    const auto drawnAt = [&](fz_point origin, const Code& code, float size) {
        return fz_point{origin.x - (axis.x * code.shift.x - axis.y * code.shift.y) * size, origin.y - (axis.y * code.shift.x + axis.x * code.shift.y) * size};
    };
    // 縦書きの位置を、字形の位置から、列の中央の上端に直す
    const auto toOrigin = [&](Glyph& g, const Code& code) {
        g.origin = {g.drawn.x + (axis.x * code.shift.x - axis.y * code.shift.y) * g.size, g.drawn.y + (axis.y * code.shift.x + axis.x * code.shift.y) * g.size};
    };
    for (Glyph& g : line) {
        g.drawn = g.origin;
        if (!vertical)
            continue;
        PageFont* f = fontOf(g);
        const auto code = f && (f->vertical() || stacked) ? f->find(g.unicode) : std::nullopt;
        toOrigin(g, code ? *code : Code{0, 2, 1, {0.5f, 0.88f}});
    }
    if (vertical) {
        size_t at = 0;
        for (fz_point& p : lineStarts) { // 各行の最初の文字の位置も、同じように直す
            while (at < line.size() && (std::fabs(line[at].drawn.x - p.x) > 0.01f || std::fabs(line[at].drawn.y - p.y) > 0.01f))
                ++at;
            if (at < line.size())
                p = line[at].origin;
        }
        style = line[start];
    }

    // 元の字間を測り、新しい文字にも同じだけ付ける
    float extra = 0;
    int samples = 0;
    float lastAdvance = 0;
    for (size_t i = start; i < stop; ++i) {
        const auto code = styleFont->encode(line[i].unicode);
        lastAdvance = code ? code->width * line[i].size : line[i].size;
        if (code && i + 1 < line.size() && !line[i].synthetic && !line[i + 1].synthetic) {
            extra += along(line[i + 1].origin) - along(line[i].origin) - lastAdvance;
            ++samples;
        }
    }
    extra = samples ? extra / samples : 0;
    if (std::fabs(extra) > style.size * 0.5f || options.paragraph || !options.font.empty())
        extra = 0;
    const float oldSize = style.size;
    if (options.size > 0) {
        extra *= options.size / style.size;
        style.size = options.size;
    }
    if (options.spacing)
        extra = *options.spacing * unit;
    if (options.color)
        style.argb = 0xFF000000u | *options.color;

    // 段落は、元の左端・右端・行の間隔を使って折り返す
    float rightEdge = 0, leftEdge = 0;
    fz_point pitch{};
    size_t row = 0;
    if (options.paragraph) {
        for (const Glyph& g : line)
            if (!g.synthetic) {
                PageFont* f = fontOf(g);
                const auto code = f ? f->encode(g.unicode) : std::nullopt;
                rightEdge = std::max(rightEdge == 0 ? -1e9f : rightEdge, along(g.origin) + (code ? code->width : 1) * g.size);
            }
        // 1 行目の字下げは、そのまま残す
        leftEdge = along(lineStarts.size() > 1 ? lineStarts[1] : lineStarts[0]);
        const fz_point up{-direction.y, direction.x};
        float step = oldSize * 1.5f;
        if (lineStarts.size() > 1)
            step = std::fabs((lineStarts[1].x - lineStarts[0].x) * up.x + (lineStarts[1].y - lineStarts[0].y) * up.y);
        if (step < oldSize * 0.8f || step > oldSize * 4)
            step = oldSize * 1.5f;
        step = options.pitch > 0 ? options.pitch * style.size : step * style.size / oldSize;
        pitch = {-up.x * step, -up.y * step};
        if (lineStarts.size() == 1)
            rightEdge = std::max(rightEdge, leftEdge + 40 * style.size); // 1 行だけの段落は、幅が分からない
        if (options.align != TextEditOptions::Align::Keep) // 中央・右にそろえてあった行は、左端がばらばらになっている
            for (const fz_point& p : lineStarts)
                leftEdge = std::min(leftEdge, along(p));
    }
    const auto lineOrigin = [&](size_t n) {
        const fz_point first = lineStarts[0];
        const float back = n == 0 && options.align == TextEditOptions::Align::Keep ? 0 : leftEdge - along(first);
        return fz_point{first.x + pitch.x * float(n) + direction.x * back, first.y + pitch.y * float(n) + direction.y * back};
    };

    // 足すフォント。選んだ書体にない文字だけ、代わりの書体で書く
    struct Extra {
        std::unique_ptr<AddedFont> font;
        std::string name;
    };
    Extra chosen, fallback;
    const auto fromFile = [&](Extra& extra, const FontFile& file, int unicode, std::string& name) -> std::optional<Code> {
        if (file.empty())
            return {};
        if (!extra.font) {
            extra.font = std::make_unique<AddedFont>(file);
            extra.name = uniqueName();
        }
        const int code = extra.font->encode(unicode, vertical);
        if (code == 0)
            return {};
        name = extra.name;
        const float width = extra.font->width(code);
        return vertical ? Code{unsigned(code), 2, 1, {width / 2, 0.88f}} : Code{unsigned(code), 2, width, {}};
    };
    struct Placed {
        std::string font;
        Code code;
        Glyph glyph; // 置いた後の位置
        int source;  // 元の文字の番号。新しい文字は先頭の文字と同じ場所に入れる
    };
    std::vector<Placed> placed;
    fz_point pen = options.paragraph ? lineOrigin(0) : style.origin;
    for (size_t at = 0; at < newText.size(); ++at) {
        const int unicode = newText[at];
        if (unicode == '\n' && options.paragraph) {
            pen = lineOrigin(++row);
            continue;
        }
        std::string fontName;
        Code code;
        if (const auto picked = fromFile(chosen, options.font, unicode, fontName)) {
            code = *picked;
        } else if (const auto own = styleFont->encode(unicode)) {
            code = *own;
            fontName = nameOf(styleFont);
        } else if (const auto other = fromFile(fallback, options.fallbackFont, unicode, fontName)) {
            code = *other;
            result.substituted += utf8Of(unicode);
        } else {
            fail("「" + utf8Of(unicode) + "」は、元の書体にも代わりの書体にもありません");
        }
        if (options.paragraph && along(pen) + code.width * style.size > rightEdge + 0.5f * style.size / 10
            && along(pen) > leftEdge + 0.1f) {
            // 行の先頭に置けない文字は、前の文字と一緒に次の行へ送る。英単語は途中で切らない
            static const std::u32string kNotFirst = U"、。，．・：；？！」』）］】〕〉》ー々ぁぃぅぇぉっゃゅょァィゥェォッャュョ,.)]";
            static const std::u32string kNotLast = U"「『（［【〔〈《([";
            const auto latin = [](int ch) { return (ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || ch == '\'' || ch == '-'; };
            size_t carry = 0; // 次の行へ一緒に送る文字の数
            int next = unicode;
            while (carry < placed.size() && carry < 30) {
                const Glyph& previous = placed[placed.size() - 1 - carry].glyph;
                if (std::fabs(along(previous.origin) - along(lineOrigin(row))) < 0.1f)
                    break; // 行の最初の文字まで来た
                const bool keep = kNotFirst.find(char32_t(next)) != std::u32string::npos
                               || kNotLast.find(char32_t(previous.unicode)) != std::u32string::npos || (latin(next) && latin(previous.unicode));
                if (!keep)
                    break;
                next = previous.unicode;
                ++carry;
            }
            if (carry > 0 && std::fabs(along(placed[placed.size() - carry].glyph.origin) - along(lineOrigin(row))) < 0.1f)
                carry = 0; // 1 行がすべて 1 つの単語だった
            pen = lineOrigin(++row);
            for (size_t i = placed.size() - carry; i < placed.size(); ++i) {
                placed[i].glyph.origin = pen;
                const float advance = placed[i].code.width * style.size + extra;
                pen = {pen.x + direction.x * advance, pen.y + direction.y * advance};
            }
            if (unicode == ' ')
                continue;
        }
        placed.push_back({fontName, code, {unicode, pen, style.size, style.argb, nullptr, false, {}}, 0});
        const float advance = code.width * style.size + extra;
        pen = {pen.x + direction.x * advance, pen.y + direction.y * advance};
    }

    if (options.paragraph && options.align != TextEditOptions::Align::Keep && options.align != TextEditOptions::Align::Left) {
        const float share = options.align == TextEditOptions::Align::Center ? 0.5f : 1;
        for (size_t first = 0; first < placed.size();) {
            const auto level = [&](const Placed& p) { return p.glyph.origin.y * direction.x - p.glyph.origin.x * direction.y; };
            size_t end = first + 1;
            while (end < placed.size() && std::fabs(level(placed[end]) - level(placed[first])) < 0.1f)
                ++end;
            const float room = (rightEdge - along(placed[end - 1].glyph.origin) - placed[end - 1].code.width * style.size) * share;
            for (; first < end; ++first) {
                fz_point& o = placed[first].glyph.origin;
                o = {o.x + direction.x * room, o.y + direction.y * room};
            }
        }
    }

    // 4. 行の残りも書き直し、文字の順番を保つ。書き直せない文字があるときは、
    //    長さが同じ場合だけ、そのまま残す
    const float oldEnd = along(line[stop - 1].origin) + lastAdvance + extra;
    result.shift = options.paragraph ? 0 : along(pen) - oldEnd;
    if (std::fabs(result.shift) <= 0.01f)
        result.shift = 0;
    // 大きく離れた文字は、表の隣の列などとみなして動かさない
    size_t last = stop;
    for (float end = oldEnd - extra; last < line.size(); ++last) {
        if (line[last].synthetic)
            continue;
        if (along(line[last].origin) - end > 0.4f * style.size)
            break;
        PageFont* font = fontOf(line[last]);
        const auto code = font ? font->encode(line[last].unicode) : std::nullopt;
        end = along(line[last].origin) + (code ? code->width : 1) * line[last].size;
    }
    std::string blocked;
    for (size_t i = stop; i < last && blocked.empty(); ++i) {
        PageFont* font = line[i].synthetic ? nullptr : fontOf(line[i]);
        if (!line[i].synthetic && !(font && font->encode(line[i].unicode)))
            appendUtf8(blocked, line[i].unicode);
    }
    if (!blocked.empty()) {
        if (result.shift != 0)
            fail("後ろの文字「" + blocked + "」を動かせないため、この行は編集できません");
        last = stop;
    }

    std::vector<Glyph> removed;
    for (size_t i = start; i < stop; ++i)
        if (!line[i].synthetic)
            removed.push_back(line[i]);
    if (removed.empty() || line[start].synthetic)
        fail("この空白は、実際の文字ではないため編集できません");
    float newEnd = along(pen) - extra;
    for (size_t i = stop; i < last; ++i) {
        const Glyph& g = line[i];
        if (g.synthetic)
            continue;
        PageFont* font = fontOf(g);
        const Code code = *font->encode(g.unicode);
        Glyph moved = g;
        moved.origin = {g.origin.x + direction.x * result.shift, g.origin.y + direction.y * result.shift};
        placed.push_back({nameOf(font), code, moved, int(removed.size())});
        removed.push_back(g);
        newEnd = along(moved.origin) + code.width * g.size;
    }

    if (newEnd > oldEnd + 0.01f && !options.paragraph) {
        const fz_point base = style.origin;
        for (fz_stext_block* b = text->first_block; b; b = b->next)
            for (fz_stext_line* l = b->type == FZ_STEXT_BLOCK_TEXT ? b->u.t.first_line : nullptr; l; l = l->next)
                for (fz_stext_char* ch = l->first_char; ch; ch = ch->next) {
                    const fz_quad& q = ch->quad;
                    const fz_point o = fz_transform_point(vertical ? fz_make_point((q.ul.x + q.lr.x) / 2, (q.ul.y + q.lr.y) / 2) : ch->origin, toPdf);
                    if (l == found && along(o) < oldEnd)
                        continue;
                    if (l == found && last < line.size() && along(o) < along(line[last].origin))
                        continue;
                    if (l == found && last >= line.size())
                        continue;
                    const float side = (o.y - base.y) * direction.x - (o.x - base.x) * direction.y;
                    if (std::fabs(side) < 0.7f * style.size && along(o) > along(base) && along(o) < newEnd &&
                        ch->c != ' ' && ch->c != 0x3000)
                        result.overlapsNext = true;
                }
    }

    // 変わった範囲（上下は文字の大きさ分の余裕を見る）
    const float startPos = along(style.origin);
    if (result.shift == 0) // 長さが同じなら、後ろの文字の見た目は変わらない
        newEnd = oldEnd;
    const float endPos = std::max({newEnd, oldEnd, newEnd - result.shift}); // 動かす前の終わりも含める
    const fz_point up{-direction.y, direction.x};
    fz_rect area = fz_empty_rect;
    for (float t : {startPos - 0.15f * style.size, endPos + 0.15f * style.size})
        for (float h : {(vertical ? -0.7f : -0.4f) * style.size, (vertical ? 0.7f : 1.2f) * style.size}) {
            const float d = t - startPos;
            area = fz_include_point_in_rect(area, {style.origin.x + direction.x * d + up.x * h,
                                                   style.origin.y + direction.y * d + up.y * h});
        }
    if (options.paragraph) {
        for (const Glyph& g : line)
            area = fz_include_point_in_rect(area, g.origin);
        for (const Placed& p : placed)
            area = fz_include_point_in_rect(area, p.glyph.origin);
        area = fz_expand_rect(area, style.size * 1.2f);
    }
    result.changedArea = fz_transform_rect(area, toScreen);
    const fz_point tail = options.paragraph ? fz_transform_point(pen, toScreen) : fz_transform_point({style.origin.x + direction.x * (newEnd - startPos),
                                              style.origin.y + direction.y * (newEnd - startPos)},
                                             toScreen);
    const fz_rect paper = fz_transform_rect(mediabox, toScreen);
    result.outsidePage = tail.x < paper.x0 || tail.x > paper.x1 || tail.y < paper.y0 || tail.y > paper.y1;

    // 5. 書き込む。失敗したら、すべて取り消す
    for (Placed& p : placed)
        p.glyph.drawn = drawnAt(p.glyph.origin, p.code, p.glyph.size);
    Rewrite rewrite{removed, direction, std::vector<int>(removed.size(), -1), {}, axis};

    const auto write = [&](bool outside) { document.operation("Edit text", [&] {
        rewrite.runs.clear();
        std::fill(rewrite.objectOf.begin(), rewrite.objectOf.end(), -1);
        guard(ctx, [&] {
            page.reset();
            page.ref() = pdf_load_page(ctx, doc, pageNumber);
        });
        pdf_obj* fontDict = nullptr;
        pdf_sanitize_filter_options sanitize{};
        sanitize.opaque = &rewrite;
        sanitize.text_filter = textFilter;
        sanitize.after_text_object = insertText;
        auto filterPage = [&](bool update) {
            TextObjectSplitter splitter(&sanitize);
            rewrite.object = 0;
            guard(ctx, [&] {
                pdf_filter_factory filters[2] = {{TextObjectSplitter::create, &splitter}, {nullptr, nullptr}};
                pdf_filter_options filter{};
                filter.filters = filters;
                filter.no_update = !update;
                pdf_filter_page_contents(ctx, doc, page.get(), &filter);
            });
        };
        filterPage(false);
        std::vector<RunBuilder> builders(size_t(rewrite.object), RunBuilder(direction, vertical, stacked));
        for (int object : rewrite.objectOf)
            if (object < 0)
                fail("元の文字を取り除けないため、この行は編集できません");
        RunBuilder free(direction, vertical, stacked);
        for (const Placed& p : placed)
            (outside ? free : builders[size_t(rewrite.objectOf[size_t(p.source)])]).add(p.font, p.code, p.glyph.size,
                                                                                         p.glyph.argb, stacked ? p.glyph.drawn : p.glyph.origin);
        for (RunBuilder& builder : builders)
            rewrite.runs.push_back(builder.take());
        filterPage(true);
        guard(ctx, [&] {
            // 資源は、ほかのページと共有していない写しになっている
            pdf_obj* resources = pdf_dict_get(ctx, page->obj, PDF_NAME(Resources));
            fontDict = pdf_dict_get(ctx, resources, PDF_NAME(Font));
            if (!fontDict)
                fontDict = pdf_dict_put_dict(ctx, resources, PDF_NAME(Font), 4);
        });
        for (const auto& [name, object] : newFonts)
            guard(ctx, [&, n = name.c_str(), o = object] { pdf_dict_puts(ctx, fontDict, n, o); });
        for (const Extra* extra : {&chosen, &fallback})
            if (extra->font) {
                ObjHandle object(ctx);
                extra->font->add(ctx, doc, vertical && !stacked, object);
                guard(ctx, [&] { pdf_dict_puts(ctx, fontDict, extra->name.c_str(), object.get()); });
            }

        if (outside) {
            const std::string commands = "Q\nq\n" + commandsOf(free.take(), axis) + "Q\n";
            guard(ctx, [&] { appendContent(ctx, doc, page->obj, commands); });
        }

        // 書いた文字が、切り抜きの枠に隠れずに見えていることを確かめる
        StextHandle written(ctx);
        guard(ctx, [&] {
            fz_stext_options opts{};
            opts.flags = FZ_STEXT_PRESERVE_LIGATURES | FZ_STEXT_PRESERVE_WHITESPACE | FZ_STEXT_CLIP;
            written.ref() = fz_new_stext_page_from_page(ctx, &page->super, &opts);
            tidyText(written.get());
        });
        for (const Placed& p : placed) {
            if (p.glyph.unicode == ' ' || p.glyph.unicode == 0x3000 || p.glyph.unicode == 0xA0)
                continue;
            bool visible = false;
            for (fz_stext_block* b = written->first_block; b && !visible; b = b->next)
                for (fz_stext_line* l = b->type == FZ_STEXT_BLOCK_TEXT ? b->u.t.first_line : nullptr;
                     l && !visible; l = l->next)
                    for (fz_stext_char* ch = l->first_char; ch && !visible; ch = ch->next) {
                        const fz_point o = fz_transform_point(ch->origin, toPdf);
                        visible = ch->c == p.glyph.unicode && std::fabs(o.x - p.glyph.drawn.x) < 0.1f &&
                                  std::fabs(o.y - p.glyph.drawn.y) < 0.1f;
                    }
            if (!visible && !result.outsidePage)
                throw Hidden(FZ_ERROR_ARGUMENT, "文字が枠に隠れて見えなくなるため、編集を取り消しました。短い文字にしてください");
        }
    }); };
    try {
        write(false);
    } catch (const Hidden&) {
        // 段落ごとに切り抜きの枠が付いた PDF では、行が増えると枠からはみ出す。枠の外に書き直す
        if (!options.paragraph)
            throw;
        write(true);
    }
    return result;
}

} // namespace pagiseal::pdf
