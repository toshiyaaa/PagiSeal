#include "core/pdf/Appearance.h"

#include <cmath>
#include <ctime>

namespace pagiseal::pdf {

Placement place(float w, float h, fz_point center, float angle, fz_matrix pageMatrix)
{
    const fz_matrix toPdf = fz_invert_matrix(pageMatrix);
    // 見た目の座標（左下原点）→ 画面で見たページ（左上原点）→ PDF の座標
    fz_matrix m = fz_concat(fz_translate(-w / 2, -h / 2), fz_scale(1, -1));
    m = fz_concat(m, fz_rotate(angle));
    m = fz_concat(m, fz_translate(center.x, center.y));
    m = fz_concat(m, toPdf);
    Placement p{m, fz_transform_rect({0, 0, w, h}, m), toPdf};
    p.form.e = p.form.f = 0;
    return p;
}

void writeAppearance(fz_context* c, pdf_document* doc, pdf_annot* annot, const char* appearanceState, const Appearance& look, fz_matrix form)
{
    pdf_obj* resources = nullptr;
    pdf_obj* image = nullptr;
    fz_buffer* buffer = nullptr;
    fz_image* picture = nullptr;
    fz_var(resources);
    fz_var(image);
    fz_var(buffer);
    fz_var(picture);
    fz_try(c)
    {
        resources = pdf_new_dict(c, doc, 2);
        pdf_obj* states = pdf_dict_put_dict(c, resources, PDF_NAME(ExtGState), 1);
        pdf_obj* state = pdf_dict_puts_dict(c, states, "G0", 3);
        pdf_dict_put_real(c, state, PDF_NAME(CA), look.opacity);
        pdf_dict_put_real(c, state, PDF_NAME(ca), look.opacity);
        if (look.multiply)
            pdf_dict_put(c, state, PDF_NAME(BM), PDF_NAME(Multiply));
        if (!look.images.empty()) {
            pdf_obj* objects = pdf_dict_put_dict(c, resources, PDF_NAME(XObject), 1);
            for (size_t i = 0; i < look.images.size(); ++i) {
                char name[16];
                fz_snprintf(name, sizeof name, "I%d", int(i));
                buffer = fz_new_buffer_from_copied_data(c, look.images[i].data(), look.images[i].size());
                picture = fz_new_image_from_buffer(c, buffer);
                image = pdf_add_image(c, doc, picture);
                pdf_dict_puts(c, objects, name, image);
                pdf_drop_obj(c, image);
                image = nullptr;
                fz_drop_image(c, picture);
                picture = nullptr;
                fz_drop_buffer(c, buffer);
                buffer = nullptr;
            }
        }
        buffer = fz_new_buffer_from_copied_data(
            c, reinterpret_cast<const unsigned char*>(look.content.data()), look.content.size());
        if (!appearanceState) {
            pdf_set_annot_appearance(c, annot, "N", nullptr, form, {0, 0, look.width, look.height}, resources,
                                 buffer);
        } else {
            // MuPDF 1.28.7 の状態つきの書き込みは、状態の一覧そのものを書き換えてしまうため、自分で入れる
            pdf_obj* obj = pdf_annot_obj(c, annot);
            pdf_obj* looks = pdf_dict_get(c, obj, PDF_NAME(AP));
            if (!looks)
                looks = pdf_dict_put_dict(c, obj, PDF_NAME(AP), 1);
            pdf_obj* normal = pdf_dict_get(c, looks, PDF_NAME(N));
            if (!pdf_is_dict(c, normal) || pdf_is_stream(c, normal))
                normal = pdf_dict_put_dict(c, looks, PDF_NAME(N), 2);
            pdf_dict_puts_drop(c, normal, appearanceState, pdf_new_xobject(c, doc, {0, 0, look.width, look.height}, form, resources, buffer));
        }
    }
    fz_always(c)
    {
        fz_drop_image(c, picture);
        fz_drop_buffer(c, buffer);
        pdf_drop_obj(c, image);
        pdf_drop_obj(c, resources);
    }
    fz_catch(c) fz_rethrow(c);
}

void loadPage(const Document& document, int number, PageHandle& page, fz_matrix* matrix)
{
    fz_context* c = document.ctx();
    guard(c, [&] {
        page.ref() = pdf_load_page(c, document.pdf(), number);
        fz_rect box;
        pdf_page_transform(c, page.get(), &box, matrix);
    });
}

namespace {

using AnnotType = decltype(PDF_ANNOT_UNKNOWN); // 同じ名前の関数があるため、別名にする
constexpr const char* kDataKey = "PagiSeal";

AnnotType annotType(MarkType type)
{
    switch (type) {
    case MarkType::Stamp: return PDF_ANNOT_STAMP;
    case MarkType::Text: return PDF_ANNOT_FREE_TEXT;
    case MarkType::Note: return PDF_ANNOT_TEXT;
    case MarkType::Highlight: return PDF_ANNOT_HIGHLIGHT;
    case MarkType::Underline: return PDF_ANNOT_UNDERLINE;
    case MarkType::StrikeOut: return PDF_ANNOT_STRIKE_OUT;
    case MarkType::Ink: return PDF_ANNOT_INK;
    case MarkType::Line: return PDF_ANNOT_LINE;
    case MarkType::Rectangle: return PDF_ANNOT_SQUARE;
    case MarkType::Ellipse: return PDF_ANNOT_CIRCLE;
    case MarkType::Redact: return PDF_ANNOT_REDACT;
    case MarkType::Polygon: return PDF_ANNOT_POLYGON;
    case MarkType::PolyLine: return PDF_ANNOT_POLY_LINE;
    case MarkType::Other: break;
    }
    return PDF_ANNOT_UNKNOWN;
}

MarkType markType(AnnotType type)
{
    switch (type) {
    case PDF_ANNOT_STAMP: return MarkType::Stamp;
    case PDF_ANNOT_FREE_TEXT: return MarkType::Text;
    case PDF_ANNOT_TEXT: return MarkType::Note;
    case PDF_ANNOT_HIGHLIGHT: return MarkType::Highlight;
    case PDF_ANNOT_UNDERLINE:
    case PDF_ANNOT_SQUIGGLY: return MarkType::Underline;
    case PDF_ANNOT_STRIKE_OUT: return MarkType::StrikeOut;
    case PDF_ANNOT_INK: return MarkType::Ink;
    case PDF_ANNOT_LINE: return MarkType::Line;
    case PDF_ANNOT_SQUARE: return MarkType::Rectangle;
    case PDF_ANNOT_CIRCLE: return MarkType::Ellipse;
    case PDF_ANNOT_REDACT: return MarkType::Redact;
    case PDF_ANNOT_POLYGON: return MarkType::Polygon;
    case PDF_ANNOT_POLY_LINE: return MarkType::PolyLine;
    default: return MarkType::Other;
    }
}

Placement placeMark(const Mark& mark, fz_matrix pageMatrix)
{
    return place(mark.look.width, mark.look.height, mark.center, mark.angle, pageMatrix);
}

void putPoint(fz_context* c, pdf_obj* array, fz_point p, fz_matrix m)
{
    p = fz_transform_point(p, m);
    pdf_array_push_real(c, array, p.x);
    pdf_array_push_real(c, array, p.y);
}

// 見た目以外の、規格で決まった情報。ほかのソフトが注釈の種類を正しく扱うために入れる
void writeProperties(fz_context* c, pdf_obj* obj, const Mark& mark, const Placement& p)
{
    const float rgb[3] = {float(mark.color >> 16 & 255) / 255, float(mark.color >> 8 & 255) / 255,
                          float(mark.color & 255) / 255};
    pdf_dict_put_rect(c, obj, PDF_NAME(Rect), p.rect);
    pdf_dict_put_int(c, obj, PDF_NAME(F), PDF_ANNOT_IS_PRINT);
    pdf_dict_put_text_string(c, obj, PDF_NAME(Contents), mark.contents.c_str());
    if (!mark.author.empty())
        pdf_dict_put_text_string(c, obj, PDF_NAME(T), mark.author.c_str());
    if (!mark.data.empty())
        pdf_dict_puts_drop(c, obj, kDataKey, pdf_new_text_string(c, mark.data.c_str()));
    pdf_dict_put_date(c, obj, PDF_NAME(M), int64_t(std::time(nullptr)));
    if (mark.type != MarkType::Stamp && mark.type != MarkType::Text) {
        pdf_obj* color = pdf_dict_put_array(c, obj, PDF_NAME(C), 3);
        for (const float v : rgb)
            pdf_array_push_real(c, color, v);
        if (mark.look.opacity < 1)
            pdf_dict_put_real(c, obj, PDF_NAME(CA), mark.look.opacity);
    }
    if (mark.type == MarkType::Text)
        pdf_dict_put_text_string(c, obj, PDF_NAME(DA), "/Helv 12 Tf 0 g");
    if (mark.type == MarkType::Note)
        pdf_dict_put_name(c, obj, PDF_NAME(Name), "Comment");
    if (mark.type == MarkType::Stamp)
        pdf_dict_put_name(c, obj, PDF_NAME(Name), "PagiSeal");
    if (mark.type == MarkType::Ink || mark.type == MarkType::Line || mark.type == MarkType::Rectangle
        || mark.type == MarkType::Ellipse || mark.type == MarkType::Polygon || mark.type == MarkType::PolyLine) {
        pdf_obj* border = pdf_dict_put_dict(c, obj, PDF_NAME(BS), 1);
        pdf_dict_put_real(c, border, PDF_NAME(W), mark.lineWidth);
    }
    if (!mark.quads.empty()) {
        pdf_obj* quads = pdf_dict_put_array(c, obj, PDF_NAME(QuadPoints), int(mark.quads.size()) * 8);
        for (const fz_quad& q : mark.quads) {
            putPoint(c, quads, q.ul, p.toPdf);
            putPoint(c, quads, q.ur, p.toPdf);
            putPoint(c, quads, q.ll, p.toPdf);
            putPoint(c, quads, q.lr, p.toPdf);
        }
    }
    if (mark.type == MarkType::Ink) {
        pdf_obj* list = pdf_dict_put_array(c, obj, PDF_NAME(InkList), int(mark.strokes.size()));
        for (const auto& stroke : mark.strokes) {
            pdf_obj* line = pdf_array_push_array(c, list, int(stroke.size()) * 2);
            for (const fz_point& q : stroke)
                putPoint(c, line, q, p.toPdf);
        }
    }
    if ((mark.type == MarkType::Polygon || mark.type == MarkType::PolyLine) && !mark.strokes.empty()) {
        pdf_obj* points = pdf_dict_put_array(c, obj, PDF_NAME(Vertices), int(mark.strokes[0].size()) * 2);
        for (const fz_point& q : mark.strokes[0])
            putPoint(c, points, q, p.toPdf);
    }
    if (mark.dimension)
        pdf_dict_put_name(c, obj, PDF_NAME(IT), mark.type == MarkType::Line ? "LineDimension" : mark.type == MarkType::Polygon ? "PolygonDimension" : "PolyLineDimension");
    if (mark.type == MarkType::Text && !mark.strokes.empty()) { // 吹き出し
        pdf_dict_put_name(c, obj, PDF_NAME(IT), "FreeTextCallout");
        pdf_obj* line = pdf_dict_put_array(c, obj, PDF_NAME(CL), 6);
        for (const fz_point& q : mark.strokes[0])
            putPoint(c, line, q, p.toPdf);
    }
    if (mark.type == MarkType::Line && !mark.strokes.empty() && mark.strokes[0].size() == 2) {
        pdf_obj* line = pdf_dict_put_array(c, obj, PDF_NAME(L), 4);
        putPoint(c, line, mark.strokes[0][0], p.toPdf);
        putPoint(c, line, mark.strokes[0][1], p.toPdf);
        pdf_obj* ends = pdf_dict_put_array(c, obj, PDF_NAME(LE), 2);
        pdf_array_push_name(c, ends, "None");
        pdf_array_push_name(c, ends, mark.arrow ? "ClosedArrow" : "None");
    }
}

pdf_annot* findAnnot(fz_context* c, pdf_page* page, int id)
{
    for (pdf_annot* a = pdf_first_annot(c, page); a; a = pdf_next_annot(c, a))
        if (pdf_to_num(c, pdf_annot_obj(c, a)) == id)
            return a;
    fz_throw(c, FZ_ERROR_ARGUMENT, "annotation not found");
}

void shiftNumbers(fz_context* c, pdf_obj* array, float dx, float dy, int depth)
{
    const int n = pdf_array_len(c, array);
    for (int i = 0; i < n; ++i) {
        pdf_obj* item = pdf_array_get(c, array, i);
        if (pdf_is_array(c, item)) {
            if (depth < 3)
                shiftNumbers(c, item, dx, dy, depth + 1);
        } else if (pdf_is_number(c, item)) {
            pdf_array_put_real(c, array, i, pdf_to_real(c, item) + (i % 2 ? dy : dx));
        }
    }
}

} // namespace

int addMark(Document& document, int number, const Mark& mark)
{
    const AnnotType type = annotType(mark.type);
    if (type == PDF_ANNOT_UNKNOWN)
        throw PdfError(FZ_ERROR_ARGUMENT, "この種類の注釈は作れません");
    fz_context* c = document.ctx();
    PageHandle page(c);
    fz_matrix matrix;
    loadPage(document, number, page, &matrix);
    const Placement p = placeMark(mark, matrix);
    int id = 0;
    document.operation("Add mark", [&] {
        guard(c, [&] {
            pdf_annot* annot = pdf_create_annot_raw(c, page.get(), type);
            fz_try(c)
            {
                pdf_obj* obj = pdf_annot_obj(c, annot);
                writeProperties(c, obj, mark, p);
                pdf_dict_put_date(c, obj, PDF_NAME(CreationDate), int64_t(std::time(nullptr)));
                writeAppearance(c, document.pdf(), annot, nullptr, mark.look, p.form);
                id = pdf_to_num(c, obj);
            }
            fz_always(c) pdf_drop_annot(c, annot);
            fz_catch(c) fz_rethrow(c);
        });
    });
    return id;
}

void updateMark(Document& document, int number, int id, const Mark& mark)
{
    fz_context* c = document.ctx();
    PageHandle page(c);
    fz_matrix matrix;
    loadPage(document, number, page, &matrix);
    const Placement p = placeMark(mark, matrix);
    document.operation("Change mark", [&] {
        guard(c, [&] {
            pdf_annot* annot = findAnnot(c, page.get(), id);
            writeProperties(c, pdf_annot_obj(c, annot), mark, p);
            writeAppearance(c, document.pdf(), annot, nullptr, mark.look, p.form);
        });
    });
}

void moveMark(Document& document, int number, int id, float dx, float dy)
{
    fz_context* c = document.ctx();
    PageHandle page(c);
    fz_matrix matrix;
    loadPage(document, number, page, &matrix);
    const fz_point d = fz_transform_vector({dx, dy}, fz_invert_matrix(matrix));
    document.operation("Move mark", [&] {
        guard(c, [&] {
            pdf_obj* obj = pdf_annot_obj(c, findAnnot(c, page.get(), id));
            pdf_dict_put_rect(c, obj, PDF_NAME(Rect), fz_translate_rect(pdf_dict_get_rect(c, obj, PDF_NAME(Rect)), d.x, d.y));
            for (pdf_obj* key : {PDF_NAME(QuadPoints), PDF_NAME(InkList), PDF_NAME(L), PDF_NAME(Vertices), PDF_NAME(CL)})
                shiftNumbers(c, pdf_dict_get(c, obj, key), d.x, d.y, 0);
            pdf_dict_put_date(c, obj, PDF_NAME(M), int64_t(std::time(nullptr)));
        });
    });
}

void setMarkContents(Document& document, int number, int id, const std::string& contents)
{
    fz_context* c = document.ctx();
    PageHandle page(c);
    fz_matrix matrix;
    loadPage(document, number, page, &matrix);
    document.operation("Change comment", [&] {
        guard(c, [&] {
            pdf_obj* obj = pdf_annot_obj(c, findAnnot(c, page.get(), id));
            pdf_dict_put_text_string(c, obj, PDF_NAME(Contents), contents.c_str());
            pdf_dict_put_date(c, obj, PDF_NAME(M), int64_t(std::time(nullptr)));
        });
    });
}

void deleteMark(Document& document, int number, int id)
{
    fz_context* c = document.ctx();
    PageHandle page(c);
    fz_matrix matrix;
    loadPage(document, number, page, &matrix);
    document.operation("Delete mark", [&] {
        guard(c, [&] {
            // 返信の返信まで、たどって消す
            for (bool again = true; again;) {
                again = false;
                for (pdf_annot* a = pdf_first_annot(c, page.get()); a; a = pdf_next_annot(c, a))
                    if (pdf_obj* parent = pdf_dict_get(c, pdf_annot_obj(c, a), PDF_NAME(IRT)); parent && pdf_to_num(c, parent) == id) {
                        // 返信の子は、この返信が消えると相手を失うため、先に付け替える
                        const int child = pdf_to_num(c, pdf_annot_obj(c, a));
                        for (pdf_annot* b = pdf_first_annot(c, page.get()); b; b = pdf_next_annot(c, b))
                            if (pdf_to_num(c, pdf_dict_get(c, pdf_annot_obj(c, b), PDF_NAME(IRT))) == child)
                                pdf_dict_put(c, pdf_annot_obj(c, b), PDF_NAME(IRT), parent);
                        pdf_delete_annot(c, page.get(), a);
                        again = true;
                        break;
                    }
            }
            pdf_delete_annot(c, page.get(), findAnnot(c, page.get(), id));
        });
    });
}

int addReply(Document& document, int number, int id, const std::string& contents, const std::string& author)
{
    fz_context* c = document.ctx();
    PageHandle page(c);
    fz_matrix matrix;
    loadPage(document, number, page, &matrix);
    int reply = 0;
    document.operation("Reply", [&] {
        guard(c, [&] {
            pdf_obj* parent = pdf_annot_obj(c, findAnnot(c, page.get(), id));
            const fz_rect at = pdf_dict_get_rect(c, parent, PDF_NAME(Rect));
            pdf_annot* annot = pdf_create_annot_raw(c, page.get(), PDF_ANNOT_TEXT);
            fz_try(c)
            {
                pdf_obj* obj = pdf_annot_obj(c, annot);
                pdf_dict_put_rect(c, obj, PDF_NAME(Rect), {at.x0, at.y1 - 1, at.x0 + 1, at.y1});
                pdf_dict_put(c, obj, PDF_NAME(IRT), parent);
                pdf_dict_put_name(c, obj, PDF_NAME(RT), "R");
                pdf_dict_put_int(c, obj, PDF_NAME(F), PDF_ANNOT_IS_PRINT | PDF_ANNOT_IS_NO_ZOOM | PDF_ANNOT_IS_NO_ROTATE);
                pdf_dict_put_text_string(c, obj, PDF_NAME(Contents), contents.c_str());
                pdf_dict_put_text_string(c, obj, PDF_NAME(T), author.c_str());
                pdf_dict_put_date(c, obj, PDF_NAME(M), int64_t(std::time(nullptr)));
                pdf_dict_put_date(c, obj, PDF_NAME(CreationDate), int64_t(std::time(nullptr)));
                // 返信は一覧だけに出す。紙面には印を描かない
                fz_buffer* none = fz_new_buffer(c, 1);
                fz_try(c) pdf_set_annot_appearance(c, annot, "N", nullptr, fz_identity, {0, 0, 1, 1}, nullptr, none);
                fz_always(c) fz_drop_buffer(c, none);
                fz_catch(c) fz_rethrow(c);
                reply = pdf_to_num(c, obj);
            }
            fz_always(c) pdf_drop_annot(c, annot);
            fz_catch(c) fz_rethrow(c);
        });
    });
    return reply;
}

namespace {

// 注釈を、別の文書のページへ写す。返信の相手も付け替える
int copyMarks(fz_context* c, pdf_document* to, pdf_page* target, pdf_page* source, const std::vector<int>& skip)
{
    struct Pair {
        int from;
        pdf_obj* obj;
    };
    Pair pairs[1000];
    int count = 0;
    pdf_graft_map* map = pdf_new_graft_map(c, to);
    fz_try(c)
    {
        for (pdf_annot* a = pdf_first_annot(c, source); a && count < 1000; a = pdf_next_annot(c, a)) {
            pdf_obj* obj = pdf_annot_obj(c, a);
            const int type = pdf_annot_type_from_string(c, pdf_dict_get_name(c, obj, PDF_NAME(Subtype)));
            const int id = pdf_to_num(c, obj);
            bool skipped = type == PDF_ANNOT_LINK || type == PDF_ANNOT_POPUP || type == PDF_ANNOT_WIDGET || id <= 0;
            for (const int s : skip)
                skipped = skipped || s == id;
            if (skipped)
                continue;
            pdf_obj* copy = pdf_new_dict(c, to, pdf_dict_len(c, obj));
            pdf_obj* added = pdf_add_object_drop(c, to, copy);
            pdf_obj* annots = pdf_dict_get(c, target->obj, PDF_NAME(Annots));
            if (!annots)
                annots = pdf_dict_put_array(c, target->obj, PDF_NAME(Annots), 4);
            pdf_array_push_drop(c, annots, added);
            added = pdf_array_get(c, annots, pdf_array_len(c, annots) - 1);
            for (int i = 0; i < pdf_dict_len(c, obj); ++i) {
                pdf_obj* key = pdf_dict_get_key(c, obj, i);
                // ページや親を指すものを写すと、元の文書が丸ごと付いてくる
                if (pdf_name_eq(c, key, PDF_NAME(P)) || pdf_name_eq(c, key, PDF_NAME(Parent)) || pdf_name_eq(c, key, PDF_NAME(Popup)) || pdf_name_eq(c, key, PDF_NAME(IRT))
                    || pdf_name_eq(c, key, PDF_NAME(A)) || pdf_name_eq(c, key, PDF_NAME(AA)) || pdf_name_eq(c, key, PDF_NAME(StructParent)))
                    continue;
                pdf_dict_put_drop(c, added, key, pdf_graft_mapped_object(c, map, pdf_dict_get_val(c, obj, i)));
            }
            pdf_dict_put(c, added, PDF_NAME(P), target->obj);
            const int parent = pdf_to_num(c, pdf_dict_get(c, obj, PDF_NAME(IRT)));
            for (int i = 0; parent && i < count; ++i)
                if (pairs[i].from == parent)
                    pdf_dict_put(c, added, PDF_NAME(IRT), pairs[i].obj);
            pairs[count++] = {id, added};
        }
    }
    fz_always(c) pdf_drop_graft_map(c, map);
    fz_catch(c) fz_rethrow(c);
    return count;
}

} // namespace

void exportMarks(const Document& document, const std::filesystem::path& path)
{
    fz_context* c = document.ctx();
    Document out(document.context());
    for (int i = 0; i < document.pageCount(); ++i)
        guard(c, [&] {
            pdf_obj* from = pdf_lookup_page_obj(c, document.pdf(), i);
            pdf_obj* page = pdf_add_page(c, out.pdf(), pdf_to_rect(c, pdf_dict_get_inheritable(c, from, PDF_NAME(MediaBox))), pdf_dict_get_inheritable_int(c, from, PDF_NAME(Rotate)), nullptr, nullptr);
            fz_try(c)
            {
                if (pdf_obj* crop = pdf_dict_get_inheritable(c, from, PDF_NAME(CropBox)))
                    pdf_dict_put_rect(c, page, PDF_NAME(CropBox), pdf_to_rect(c, crop));
                pdf_insert_page(c, out.pdf(), -1, page);
            }
            fz_always(c) pdf_drop_obj(c, page);
            fz_catch(c) fz_rethrow(c);
        });
    if (importMarks(out, document) == 0)
        throw PdfError(FZ_ERROR_ARGUMENT, "書き出す注釈がありません");
    out.saveAs(path);
}

int importMarks(Document& document, const Document& source)
{
    fz_context* c = document.ctx();
    int total = 0;
    document.operation("Import marks", [&] {
        for (int i = 0; i < std::min(document.pageCount(), source.pageCount()); ++i) {
            // 種類・場所・文字・時刻が同じものは、すでに取り込んである
            const std::vector<MarkInfo> have = listMarks(document, i);
            std::vector<int> skip;
            for (const MarkInfo& m : listMarks(source, i))
                for (const MarkInfo& h : have)
                    if (h.type == m.type && h.contents == m.contents && h.modified == m.modified && std::fabs(h.area.x0 - m.area.x0) < 0.5f && std::fabs(h.area.y0 - m.area.y0) < 0.5f) {
                        skip.push_back(m.id);
                        break;
                    }
            PageHandle from(c), to(c);
            guard(c, [&] {
                from.ref() = pdf_load_page(c, source.pdf(), i);
                to.ref() = pdf_load_page(c, document.pdf(), i);
                total += copyMarks(c, document.pdf(), to.get(), from.get(), skip);
            });
        }
    });
    return total;
}

std::vector<MarkInfo> listMarks(const Document& document, int number)
{
    fz_context* c = document.ctx();
    PageHandle page(c);
    guard(c, [&] { page.ref() = pdf_load_page(c, document.pdf(), number); });
    std::vector<MarkInfo> marks;
    pdf_annot* annot = nullptr;
    guard(c, [&] { annot = pdf_first_annot(c, page.get()); });
    while (annot) {
        MarkInfo info;
        const char* contents = "";
        const char* author = "";
        const char* data = "";
        AnnotType type = PDF_ANNOT_UNKNOWN;
        int flags = 0;
        guard(c, [&] {
            pdf_obj* obj = pdf_annot_obj(c, annot);
            type = AnnotType(pdf_annot_type_from_string(c, pdf_dict_get_name(c, obj, PDF_NAME(Subtype))));
            info.id = pdf_to_num(c, obj);
            info.area = pdf_bound_annot(c, annot);
            contents = pdf_dict_get_text_string(c, obj, PDF_NAME(Contents));
            author = pdf_dict_get_text_string(c, obj, PDF_NAME(T));
            data = pdf_to_text_string(c, pdf_dict_gets(c, obj, kDataKey));
            info.modified = pdf_dict_get_date(c, obj, PDF_NAME(M));
            flags = pdf_dict_get_int(c, obj, PDF_NAME(F));
            info.replyTo = pdf_to_num(c, pdf_dict_get(c, obj, PDF_NAME(IRT)));
        });
        info.type = markType(type);
        info.contents = contents;
        info.author = author;
        info.data = data;
        info.locked = (flags & (PDF_ANNOT_IS_READ_ONLY | PDF_ANNOT_IS_LOCKED)) != 0;
        if (type != PDF_ANNOT_POPUP && type != PDF_ANNOT_LINK && type != PDF_ANNOT_WIDGET && info.id > 0
            && !(flags & PDF_ANNOT_IS_HIDDEN))
            marks.push_back(std::move(info));
        guard(c, [&] { annot = pdf_next_annot(c, annot); });
    }
    return marks;
}

namespace {

// 注釈の外観を、ページの内容として描く命令にする
enum class Flatten { Marks, Widgets, One };

void flattenPage(fz_context* c, pdf_document* doc, pdf_page* page, Flatten which, int id, bool behind)
{
    fz_buffer* out = nullptr;
    pdf_obj* stream = nullptr;
    pdf_obj* merged = nullptr;
    fz_var(out);
    fz_var(stream);
    fz_var(merged);
    fz_try(c)
    {
        out = fz_new_buffer(c, 256);
        if (!behind)
            fz_append_string(c, out, "Q\n");
        pdf_obj* resources = pdf_dict_get_inheritable(c, page->obj, PDF_NAME(Resources));
        // ほかのページと共有している資源を書き換えない
        pdf_obj* own = resources ? pdf_copy_dict(c, resources) : pdf_new_dict(c, doc, 2);
        pdf_dict_put_drop(c, page->obj, PDF_NAME(Resources), own);
        pdf_obj* old = pdf_dict_get(c, own, PDF_NAME(XObject));
        pdf_obj* objects = old ? pdf_copy_dict(c, old) : pdf_new_dict(c, doc, 4);
        pdf_dict_put_drop(c, own, PDF_NAME(XObject), objects);
        int count = 0;
        pdf_annot* next = nullptr;
        const bool widgets = which == Flatten::Widgets;
        for (pdf_annot* a = widgets ? pdf_first_widget(c, page) : pdf_first_annot(c, page); a; a = next) {
            next = widgets ? pdf_next_widget(c, a) : pdf_next_annot(c, a);
            pdf_obj* obj = pdf_annot_obj(c, a);
            if (which == Flatten::One && pdf_to_num(c, obj) != id)
                continue;
            const int type = pdf_annot_type_from_string(c, pdf_dict_get_name(c, obj, PDF_NAME(Subtype)));
            const int flags = pdf_dict_get_int(c, obj, PDF_NAME(F));
            if (type == PDF_ANNOT_LINK || type == PDF_ANNOT_REDACT)
                continue;
            pdf_obj* look = pdf_annot_ap(c, a);
            if (type != PDF_ANNOT_POPUP && type != PDF_ANNOT_TEXT && look && !(flags & (PDF_ANNOT_IS_HIDDEN | PDF_ANNOT_IS_NO_VIEW))) {
                char name[40];
                do
                    fz_snprintf(name, sizeof name, "PagiSealMark%d", count++);
                while (pdf_dict_gets(c, objects, name));
                pdf_dict_puts(c, objects, name, look);
                pdf_dict_put(c, look, PDF_NAME(Type), PDF_NAME(XObject));
                pdf_dict_put(c, look, PDF_NAME(Subtype), PDF_NAME(Form));
                const fz_rect from = fz_transform_rect(pdf_dict_get_rect(c, look, PDF_NAME(BBox)),
                                                       pdf_dict_get_matrix(c, look, PDF_NAME(Matrix)));
                const fz_rect to = pdf_dict_get_rect(c, obj, PDF_NAME(Rect));
                const float sx = from.x1 > from.x0 ? (to.x1 - to.x0) / (from.x1 - from.x0) : 1;
                const float sy = from.y1 > from.y0 ? (to.y1 - to.y0) / (from.y1 - from.y0) : 1;
                fz_append_printf(c, out, "q %g 0 0 %g %g %g cm /%s Do Q\n", sx, sy, to.x0 - from.x0 * sx,
                                 to.y0 - from.y0 * sy, name);
            }
            pdf_delete_annot(c, page, a);
        }
        if (count > 0) {
            // 元の内容を q と Q ではさみ、座標の変更が後ろに残らないようにする
            stream = pdf_add_stream(c, doc, out, nullptr, 0);
            merged = pdf_new_array(c, doc, 4);
            if (behind)
                pdf_array_push(c, merged, stream);
            fz_drop_buffer(c, out);
            out = nullptr;
            out = fz_new_buffer_from_copied_data(c, reinterpret_cast<const unsigned char*>("q\n"), 2);
            if (!behind)
                pdf_array_push_drop(c, merged, pdf_add_stream(c, doc, out, nullptr, 0));
            pdf_obj* contents = pdf_dict_get(c, page->obj, PDF_NAME(Contents));
            if (pdf_is_array(c, contents))
                for (int i = 0; i < pdf_array_len(c, contents); ++i)
                    pdf_array_push(c, merged, pdf_array_get(c, contents, i));
            else if (contents)
                pdf_array_push(c, merged, contents);
            if (!behind)
                pdf_array_push(c, merged, stream);
            pdf_dict_put(c, page->obj, PDF_NAME(Contents), merged);
        }
    }
    fz_always(c)
    {
        fz_drop_buffer(c, out);
        pdf_drop_obj(c, stream);
        pdf_drop_obj(c, merged);
    }
    fz_catch(c) fz_rethrow(c);
}

} // namespace

void flattenMarks(Document& document, int number)
{
    const int first = number < 0 ? 0 : number, last = number < 0 ? document.pageCount() - 1 : number;
    document.operation("Flatten marks", [&] {
        fz_context* c = document.ctx();
        for (int i = first; i <= last; ++i) {
            PageHandle page(c);
            int any = 0;
            guard(c, [&] {
                page.ref() = pdf_load_page(c, document.pdf(), i);
                any = pdf_first_annot(c, page.get()) != nullptr;
            });
            if (any)
                guard(c, [&] { flattenPage(c, document.pdf(), page.get(), Flatten::Marks, 0, false); });
        }
    });
}

void flattenWidgets(Document& document, int number)
{
    fz_context* c = document.ctx();
    document.operation("Flatten form", [&] {
        PageHandle page(c);
        guard(c, [&] {
            page.ref() = pdf_load_page(c, document.pdf(), number);
            pdf_update_page(c, page.get()); // 見た目のない欄も描けるようにする
            if (pdf_first_widget(c, page.get()))
                flattenPage(c, document.pdf(), page.get(), Flatten::Widgets, 0, false);
        });
    });
}

void drawOnPage(Document& document, int number, const Mark& mark, bool behind)
{
    document.operation("Draw on page", [&] {
        const int id = addMark(document, number, mark);
        fz_context* c = document.ctx();
        PageHandle page(c);
        guard(c, [&] {
            page.ref() = pdf_load_page(c, document.pdf(), number);
            flattenPage(c, document.pdf(), page.get(), Flatten::One, id, behind);
        });
    });
}

} // namespace pagiseal::pdf
