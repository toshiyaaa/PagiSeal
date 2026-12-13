#include "core/pdf/Redact.h"

#include "core/pdf/Appearance.h"

#include <set>

namespace pagiseal::pdf {

namespace {

template <class F>
void eachPage(const Document& document, F f)
{
    fz_context* c = document.ctx();
    for (int i = 0; i < document.pageCount(); ++i) {
        PageHandle page(c);
        fz_matrix matrix;
        loadPage(document, i, page, &matrix);
        f(page.get(), matrix);
    }
}

void drop(fz_context* c, pdf_obj* dict, pdf_obj* key)
{
    if (dict)
        pdf_dict_del(c, dict, key);
}

bool isRedact(fz_context* c, pdf_annot* a) { return pdf_annot_type(c, a) == PDF_ANNOT_REDACT; }

// 中身を追いながら、スクリプトを消す
void removeScripts(fz_context* c, pdf_obj* obj)
{
    pdf_dict_del(c, obj, PDF_NAME(AA));
    pdf_obj* action = pdf_dict_get(c, obj, PDF_NAME(A));
    if (action && pdf_name_eq(c, pdf_dict_get(c, action, PDF_NAME(S)), PDF_NAME(JavaScript)))
        pdf_dict_del(c, obj, PDF_NAME(A));
}

void removeFieldScripts(fz_context* c, pdf_obj* fields, int depth)
{
    for (int i = 0; depth < 20 && i < pdf_array_len(c, fields); ++i) {
        pdf_obj* field = pdf_array_get(c, fields, i);
        removeScripts(c, field);
        removeFieldScripts(c, pdf_dict_get(c, field, PDF_NAME(Kids)), depth + 1);
    }
}

void removeProperties(fz_context* c, pdf_document* doc)
{
    pdf_dict_del(c, pdf_trailer(c, doc), PDF_NAME(Info));
    pdf_obj* root = pdf_dict_get(c, pdf_trailer(c, doc), PDF_NAME(Root));
    pdf_dict_del(c, root, PDF_NAME(Metadata));
    pdf_dict_dels(c, root, "PieceInfo");
}

int countNames(fz_context* c, pdf_obj* node, int depth)
{
    int n = pdf_array_len(c, pdf_dict_get(c, node, PDF_NAME(Names))) / 2;
    pdf_obj* kids = pdf_dict_get(c, node, PDF_NAME(Kids));
    for (int i = 0; depth < 20 && i < pdf_array_len(c, kids); ++i)
        n += countNames(c, pdf_array_get(c, kids, i), depth + 1);
    return n;
}

bool hasInvisibleText(fz_context* c, pdf_page* page)
{
    StextHandle text(c);
    bool found = false;
    guard(c, [&] {
        fz_stext_options options{};
        text.ref() = fz_new_stext_page_from_page(c, &page->super, &options);
        for (fz_stext_block* b = text->first_block; b && !found; b = b->next)
            for (fz_stext_line* l = b->type == FZ_STEXT_BLOCK_TEXT ? b->u.t.first_line : nullptr; l && !found; l = l->next)
                for (fz_stext_char* ch = l->first_char; ch && !found; ch = ch->next)
                    found = !(ch->flags & (FZ_STEXT_FILLED | FZ_STEXT_STROKED | FZ_STEXT_SYNTHETIC)) && ch->c > ' ';
    });
    return found;
}

} // namespace

void markForRedaction(Document& document, int page, const std::vector<fz_rect>& areas)
{
    Mark mark;
    mark.type = MarkType::Redact;
    mark.color = 0xD2301F;
    fz_rect all = fz_empty_rect;
    for (const fz_rect& r : areas) {
        mark.quads.push_back(fz_quad_from_rect(r));
        all = fz_union_rect(all, r);
    }
    if (areas.empty() || fz_is_empty_rect(all))
        return;
    mark.look.width = all.x1 - all.x0;
    mark.look.height = all.y1 - all.y0;
    mark.look.multiply = true;
    mark.look.content = "/G0 gs 0.82 0.19 0.12 RG 1 0.78 0.74 rg 1 w\n";
    char line[160];
    for (const fz_rect& r : areas) {
        fz_snprintf(line, sizeof line, "%g %g %g %g re B\n", r.x0 - all.x0 + 0.5f, all.y1 - r.y1 + 0.5f,
                    std::max(0.1f, r.x1 - r.x0 - 1), std::max(0.1f, r.y1 - r.y0 - 1));
        mark.look.content += line;
    }
    mark.center = {(all.x0 + all.x1) / 2, (all.y0 + all.y1) / 2};
    addMark(document, page, mark);
}

int countRedactions(const Document& document)
{
    fz_context* c = document.ctx();
    int count = 0;
    eachPage(document, [&](pdf_page* page, fz_matrix) {
        guard(c, [&] {
            for (pdf_annot* a = pdf_first_annot(c, page); a; a = pdf_next_annot(c, a))
                count += isRedact(c, a);
        });
    });
    return count;
}

void applyRedactions(Document& document, const RedactionOptions& options)
{
    fz_context* c = document.ctx();
    document.operation("Redact", [&] {
        bool any = false;
        eachPage(document, [&](pdf_page* page, fz_matrix) {
            std::vector<fz_rect> areas;
            int count = 0;
            guard(c, [&] {
                for (pdf_annot* a = pdf_first_annot(c, page); a; a = pdf_next_annot(c, a))
                    count += isRedact(c, a) ? std::max(1, pdf_annot_quad_point_count(c, a)) : 0;
            });
            if (count == 0)
                return;
            any = true;
            areas.resize(size_t(count));
            guard(c, [&] {
                size_t n = 0;
                for (pdf_annot* a = pdf_first_annot(c, page); a; a = pdf_next_annot(c, a)) {
                    if (!isRedact(c, a))
                        continue;
                    const int quads = pdf_annot_quad_point_count(c, a);
                    for (int i = 0; i < quads; ++i)
                        areas[n++] = fz_rect_from_quad(pdf_annot_quad_point(c, a, i));
                    if (quads == 0)
                        areas[n++] = pdf_bound_annot(c, a);
                }
            });
            const auto covered = [&](fz_rect r) {
                for (const fz_rect& a : areas)
                    if (!fz_is_empty_rect(fz_intersect_rect(a, r)))
                        return true;
                return false;
            };
            // 重なっている注釈と入力欄は、内容の文字を持っているため、丸ごと消す
            guard(c, [&] {
                pdf_annot* next = nullptr;
                for (pdf_annot* a = pdf_first_annot(c, page); a; a = next) {
                    next = pdf_next_annot(c, a);
                    if (!isRedact(c, a) && pdf_annot_type(c, a) != PDF_ANNOT_POPUP && covered(pdf_bound_annot(c, a)))
                        pdf_delete_annot(c, page, a);
                }
                for (pdf_annot* a = pdf_first_widget(c, page); a; a = next) {
                    next = pdf_next_widget(c, a);
                    if (covered(pdf_bound_widget(c, a)))
                        pdf_delete_annot(c, page, a);
                }
                pdf_redact_options o{};
                o.black_boxes = 1;
                o.image_method = PDF_REDACT_IMAGE_PIXELS;
                o.line_art = options.removeTouchedArt ? PDF_REDACT_LINE_ART_REMOVE_IF_TOUCHED : PDF_REDACT_LINE_ART_REMOVE_IF_COVERED;
                o.text = PDF_REDACT_TEXT_REMOVE;
                pdf_redact_page(c, document.pdf(), page, &o);
                pdf_dict_dels(c, page->obj, "Thumb");
                pdf_dict_dels(c, page->obj, "PieceInfo");
            });
        });
        if (!any)
            return;
        // 読み上げ用の文字や、作成元アプリの控えに、消した内容が残らないようにする
        guard(c, [&] {
            pdf_obj* root = pdf_dict_get(c, pdf_trailer(c, document.pdf()), PDF_NAME(Root));
            pdf_dict_del(c, root, PDF_NAME(StructTreeRoot));
            pdf_dict_dels(c, root, "MarkInfo");
            pdf_dict_dels(c, root, "PieceInfo");
        });
    });
}

HiddenInfo findHidden(const Document& document)
{
    fz_context* c = document.ctx();
    pdf_document* doc = document.pdf();
    HiddenInfo info;
    guard(c, [&] {
        pdf_obj* trailer = pdf_trailer(c, doc);
        pdf_obj* root = pdf_dict_get(c, trailer, PDF_NAME(Root));
        pdf_obj* properties = pdf_dict_get(c, trailer, PDF_NAME(Info));
        info.properties = pdf_dict_len(c, properties) > 0 || pdf_dict_get(c, root, PDF_NAME(Metadata));
        info.outline = pdf_dict_getp(c, root, "Outlines/First") != nullptr;
        pdf_obj* names = pdf_dict_get(c, root, PDF_NAME(Names));
        info.attachments = countNames(c, pdf_dict_get(c, names, PDF_NAME(EmbeddedFiles)), 0);
        info.scripts = pdf_dict_get(c, names, PDF_NAME(JavaScript)) || pdf_dict_get(c, root, PDF_NAME(AA))
                    || pdf_name_eq(c, pdf_dict_getp(c, root, "OpenAction/S"), PDF_NAME(JavaScript));
        for (int i = 0, n = pdf_count_layers(c, doc); i < n; ++i)
            info.hiddenLayers = info.hiddenLayers || !pdf_layer_is_enabled(c, doc, i);
    });
    eachPage(document, [&](pdf_page* page, fz_matrix) {
        guard(c, [&] {
            for (pdf_annot* a = pdf_first_annot(c, page); a; a = pdf_next_annot(c, a)) {
                const auto type = pdf_annot_type(c, a);
                info.marks += type != PDF_ANNOT_LINK && type != PDF_ANNOT_POPUP;
                info.attachments += type == PDF_ANNOT_FILE_ATTACHMENT;
            }
            for (pdf_annot* a = pdf_first_widget(c, page); a; a = pdf_next_widget(c, a))
                info.scripts = info.scripts || pdf_dict_get(c, pdf_annot_obj(c, a), PDF_NAME(AA));
        });
        info.hiddenTextPages += hasInvisibleText(c, page);
    });
    return info;
}

void removeHidden(Document& document, const CleanOptions& options)
{
    fz_context* c = document.ctx();
    pdf_document* doc = document.pdf();
    if (options.hiddenText && countRedactions(document) > 0)
        throw PdfError(FZ_ERROR_ARGUMENT, "先に、墨消しの範囲を確定するか、取り消してください");
    document.operation("Remove hidden information", [&] {
        guard(c, [&] {
            pdf_obj* root = pdf_dict_get(c, pdf_trailer(c, doc), PDF_NAME(Root));
            pdf_obj* names = pdf_dict_get(c, root, PDF_NAME(Names));
            if (options.properties)
                removeProperties(c, doc);
            if (options.outline)
                pdf_dict_del(c, root, PDF_NAME(Outlines));
            if (options.attachments) {
                drop(c, names, PDF_NAME(EmbeddedFiles));
                pdf_dict_dels(c, root, "AF");
                pdf_dict_dels(c, root, "Collection");
            }
            if (options.scripts) {
                drop(c, names, PDF_NAME(JavaScript));
                pdf_dict_del(c, root, PDF_NAME(AA));
                if (pdf_name_eq(c, pdf_dict_getp(c, root, "OpenAction/S"), PDF_NAME(JavaScript)))
                    pdf_dict_dels(c, root, "OpenAction");
                removeFieldScripts(c, pdf_dict_getp(c, root, "AcroForm/Fields"), 0);
                if (pdf_obj* form = pdf_dict_get(c, root, PDF_NAME(AcroForm)))
                    pdf_dict_dels(c, form, "CO");
            }
        });
        eachPage(document, [&](pdf_page* page, fz_matrix) {
            const bool hidden = options.hiddenText && hasInvisibleText(c, page);
            guard(c, [&] {
                if (options.properties) {
                    pdf_dict_del(c, page->obj, PDF_NAME(Metadata));
                    pdf_dict_dels(c, page->obj, "PieceInfo");
                    pdf_dict_dels(c, page->obj, "Thumb");
                }
                if (options.scripts)
                    removeScripts(c, page->obj);
                pdf_annot* next = nullptr;
                for (pdf_annot* a = pdf_first_annot(c, page); a; a = next) {
                    next = pdf_next_annot(c, a);
                    const auto type = pdf_annot_type(c, a);
                    if (options.scripts)
                        removeScripts(c, pdf_annot_obj(c, a));
                    if ((options.marks && type != PDF_ANNOT_LINK && type != PDF_ANNOT_POPUP)
                        || (options.attachments && type == PDF_ANNOT_FILE_ATTACHMENT))
                        pdf_delete_annot(c, page, a);
                }
                if (hidden) {
                    pdf_annot* all = pdf_create_annot(c, page, PDF_ANNOT_REDACT);
                    fz_try(c)
                    {
                        pdf_set_annot_rect(c, all, pdf_bound_page(c, page, FZ_MEDIA_BOX));
                        pdf_redact_options o{};
                        o.image_method = PDF_REDACT_IMAGE_NONE;
                        o.line_art = PDF_REDACT_LINE_ART_NONE;
                        o.text = PDF_REDACT_TEXT_REMOVE_INVISIBLE;
                        pdf_redact_page(c, doc, page, &o);
                    }
                    fz_always(c) pdf_drop_annot(c, all);
                    fz_catch(c) fz_rethrow(c);
                }
            });
        });
    });
}

} // namespace pagiseal::pdf
