#include "core/pdf/Pages.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <set>

namespace pagiseal::pdf {

namespace {

namespace fs = std::filesystem;

// 親から受け継ぐ項目をページ自身に書き、ページの木を作り直しても変わらないようにする
void settlePage(fz_context* c, pdf_obj* page)
{
    for (pdf_obj* key : {PDF_NAME(Resources), PDF_NAME(MediaBox), PDF_NAME(CropBox), PDF_NAME(Rotate)}) {
        pdf_obj* value = pdf_dict_get_inheritable(c, page, key);
        if (value && !pdf_dict_get(c, page, key))
            pdf_dict_put(c, page, key, value);
    }
}

void removeFrom(fz_context* c, pdf_obj* array, pdf_obj* item)
{
    for (int i = pdf_array_len(c, array) - 1; i >= 0; --i)
        if (pdf_objcmp_resolve(c, pdf_array_get(c, array, i), item) == 0 && pdf_to_num(c, pdf_array_get(c, array, i)) == pdf_to_num(c, item))
            pdf_array_delete(c, array, i);
}

// 消すページの中身を空にする。しおりや文書の構造から参照が残っていても、内容はファイルに残らない
void hollowPage(fz_context* c, pdf_document* doc, pdf_obj* page)
{
    pdf_obj* fields = pdf_dict_getl(c, pdf_trailer(c, doc), PDF_NAME(Root), PDF_NAME(AcroForm), PDF_NAME(Fields), nullptr);
    pdf_obj* annots = pdf_dict_get(c, page, PDF_NAME(Annots));
    for (int i = 0; i < pdf_array_len(c, annots); ++i) {
        pdf_obj* annot = pdf_array_get(c, annots, i);
        if (pdf_dict_get(c, annot, PDF_NAME(Subtype)) != PDF_NAME(Widget))
            continue;
        pdf_obj* parent = pdf_dict_get(c, annot, PDF_NAME(Parent));
        pdf_obj* kids = pdf_dict_get(c, parent, PDF_NAME(Kids));
        if (kids) {
            removeFrom(c, kids, annot);
            if (pdf_array_len(c, kids) == 0)
                removeFrom(c, fields, parent);
        } else {
            removeFrom(c, fields, annot);
        }
    }
    for (int i = pdf_dict_len(c, page) - 1; i >= 0; --i)
        pdf_dict_del(c, page, pdf_dict_get_key(c, page, i));
    pdf_dict_put(c, page, PDF_NAME(Type), PDF_NAME(Page));
}

// 文書の構造（読み上げ用の情報）に入っている、消したページの文字を取り除く
void cleanStructure(fz_context* c, pdf_obj* node, const std::set<int>& removed, int depth)
{
    if (depth > 100 || !pdf_is_dict(c, node))
        return;
    if (removed.count(pdf_to_num(c, pdf_dict_gets(c, node, "Pg")))) {
        for (pdf_obj* key : {PDF_NAME(ActualText), PDF_NAME(Alt), PDF_NAME(E), PDF_NAME(T)})
            pdf_dict_del(c, node, key);
    }
    pdf_obj* kids = pdf_dict_get(c, node, PDF_NAME(K));
    if (pdf_is_array(c, kids)) {
        for (int i = 0; i < pdf_array_len(c, kids); ++i)
            cleanStructure(c, pdf_array_get(c, kids, i), removed, depth + 1);
    } else if (pdf_is_dict(c, kids)) {
        cleanStructure(c, kids, removed, depth + 1);
    }
}

pdf_obj* copyPage(fz_context* c, pdf_document* doc, pdf_obj* page)
{
    pdf_obj* copy = nullptr;
    pdf_obj* list = nullptr;
    pdf_obj* ref = nullptr;
    fz_var(copy);
    fz_var(list);
    fz_var(ref);
    fz_try(c)
    {
        copy = pdf_copy_dict(c, page);
        pdf_dict_del(c, copy, PDF_NAME(StructParents));
        pdf_obj* annots = pdf_dict_get(c, page, PDF_NAME(Annots));
        pdf_dict_del(c, copy, PDF_NAME(Annots));
        ref = pdf_add_object(c, doc, copy);
        if (annots) {
            list = pdf_new_array(c, doc, pdf_array_len(c, annots));
            for (int i = 0; i < pdf_array_len(c, annots); ++i) {
                pdf_obj* annot = pdf_array_get(c, annots, i);
                pdf_obj* type = pdf_dict_get(c, annot, PDF_NAME(Subtype));
                if (type == PDF_NAME(Popup) || !pdf_is_dict(c, annot))
                    continue;
                pdf_obj* own = pdf_add_object_drop(c, doc, pdf_copy_dict(c, annot));
                pdf_array_push_drop(c, list, own);
                pdf_dict_put(c, own, PDF_NAME(P), ref);
                pdf_dict_del(c, own, PDF_NAME(Popup));
                pdf_dict_del(c, own, PDF_NAME(StructParent));
            }
            pdf_dict_put(c, ref, PDF_NAME(Annots), list);
        }
    }
    fz_always(c)
    {
        pdf_drop_obj(c, copy);
        pdf_drop_obj(c, list);
    }
    fz_catch(c)
    {
        pdf_drop_obj(c, ref);
        fz_rethrow(c);
    }
    return ref;
}

void checkPages(const Document& document, const std::vector<int>& pages)
{
    const int count = document.pageCount();
    for (const int p : pages)
        if (p < 0 || p >= count)
            throw PdfError(FZ_ERROR_ARGUMENT, "ページの番号が正しくありません");
}

fz_matrix pageMatrix(Document& document, int page)
{
    fz_matrix m{};
    fz_rect box;
    fz_context* c = document.ctx();
    guard(c, [&] { pdf_page_obj_transform(c, pdf_lookup_page_obj(c, document.pdf(), page), &box, &m); });
    return m;
}

void drop(fz_context* c, std::vector<pdf_obj*>& objects)
{
    for (pdf_obj* o : objects)
        pdf_drop_obj(c, o);
    objects.clear();
}

} // namespace

void arrangePages(Document& document, const std::vector<int>& order)
{
    if (order.empty())
        throw PdfError(FZ_ERROR_ARGUMENT, "ページを 1 つも残さないことはできません");
    checkPages(document, order);
    fz_context* c = document.ctx();
    pdf_document* doc = document.pdf();
    const int count = document.pageCount();
    const std::vector<OutlineItem> outline = document.outline();

    std::vector<int> firstPlace(size_t(count), -1);
    for (size_t i = 0; i < order.size(); ++i)
        if (firstPlace[size_t(order[i])] < 0)
            firstPlace[size_t(order[i])] = int(i);
    const bool deleting = std::ranges::count(firstPlace, -1) > 0;

    document.operation("Arrange pages", [&] {
        std::vector<pdf_obj*> pages, arranged;
        pages.reserve(size_t(count));
        arranged.reserve(order.size());
        std::set<int> removed;
        try {
            for (int i = 0; i < count; ++i) {
                pdf_obj* page = nullptr;
                guard(c, [&] {
                    page = pdf_keep_obj(c, pdf_lookup_page_obj(c, doc, i));
                });
                pages.push_back(page);
            }
            for (pdf_obj* page : pages)
                guard(c, [&] { settlePage(c, page); });
            for (size_t i = 0; i < order.size(); ++i) {
                pdf_obj* page = pages[size_t(order[i])];
                pdf_obj* placed = nullptr;
                const bool original = firstPlace[size_t(order[i])] == int(i);
                guard(c, [&] { placed = original ? pdf_keep_obj(c, page) : copyPage(c, doc, page); });
                arranged.push_back(placed);
            }
            guard(c, [&] {
                pdf_obj* root = pdf_dict_getl(c, pdf_trailer(c, doc), PDF_NAME(Root), PDF_NAME(Pages), nullptr);
                pdf_obj* kids = pdf_dict_put_array(c, root, PDF_NAME(Kids), int(arranged.size()));
                for (pdf_obj* page : arranged) {
                    pdf_array_push(c, kids, page);
                    pdf_dict_put(c, page, PDF_NAME(Parent), root);
                }
                pdf_dict_put_int(c, root, PDF_NAME(Count), int64_t(arranged.size()));
                for (pdf_obj* key : {PDF_NAME(Resources), PDF_NAME(MediaBox), PDF_NAME(CropBox), PDF_NAME(Rotate)})
                    pdf_dict_del(c, root, key);
            });
            if (deleting) {
                for (int i = 0; i < count; ++i)
                    if (firstPlace[size_t(i)] < 0) {
                        removed.insert(pdf_to_num(c, pages[size_t(i)]));
                        guard(c, [&] { hollowPage(c, doc, pages[size_t(i)]); });
                    }
                guard(c, [&] {
                    cleanStructure(c, pdf_dict_getl(c, pdf_trailer(c, doc), PDF_NAME(Root), PDF_NAME(StructTreeRoot), nullptr), removed, 0);
                });
            }
        } catch (...) {
            drop(c, arranged);
            drop(c, pages);
            throw;
        }
        drop(c, arranged);
        drop(c, pages);
        // 同じ名前の欄が 2 つできないよう、複製したページのフォームは紙面に焼き付ける
        for (size_t i = 0; i < order.size(); ++i)
            if (firstPlace[size_t(order[i])] != int(i))
                flattenWidgets(document, int(i));

        if (deleting && !outline.empty()) {
            // 行き先のなくなったしおりを消す。下に残るしおりがあるものは、見出しとして残す
            std::vector<OutlineItem> kept;
            for (size_t i = outline.size(); i-- > 0;) {
                OutlineItem item = outline[i];
                const bool lost = item.page >= 0 && firstPlace[size_t(item.page)] < 0;
                const bool parent = !kept.empty() && kept.back().level > item.level;
                if (lost && !parent)
                    continue;
                item.page = item.page < 0 || lost ? -1 : firstPlace[size_t(item.page)];
                kept.push_back(std::move(item));
            }
            std::ranges::reverse(kept);
            setOutline(document, kept);
        }
    });
}

void deletePages(Document& document, const std::vector<int>& pages)
{
    const std::set<int> gone(pages.begin(), pages.end());
    std::vector<int> order;
    for (int i = 0; i < document.pageCount(); ++i)
        if (!gone.count(i))
            order.push_back(i);
    arrangePages(document, order);
}

void rotatePages(Document& document, const std::vector<int>& pages, int degrees)
{
    checkPages(document, pages);
    fz_context* c = document.ctx();
    document.operation("Rotate pages", [&] {
        guard(c, [&] {
            for (const int p : pages) {
                pdf_obj* page = pdf_lookup_page_obj(c, document.pdf(), p);
                const int now = pdf_to_int(c, pdf_dict_get_inheritable(c, page, PDF_NAME(Rotate)));
                pdf_dict_put_int(c, page, PDF_NAME(Rotate), ((now + degrees) % 360 + 360) % 360);
            }
        });
    });
}

// 紙の線を描く命令。四辺に余白を残し、線の間隔がそろうように、真ん中に寄せる
static std::string rulingCommands(PageSize size, Ruling ruling)
{
    if (ruling == Ruling::None)
        return {};
    constexpr float mm = 72.f / 25.4f;
    const bool grid = ruling == Ruling::Grid;
    const float edge = (grid ? 10 : 15) * mm, gap = (grid ? 5 : ruling == Ruling::Across ? 8 : 10) * mm;
    const int columns = int((size.width - 2 * edge) / gap), rows = int((size.height - 2 * edge) / gap);
    const float width = ruling == Ruling::Across ? size.width - 2 * edge : float(columns) * gap, height = ruling == Ruling::Down ? size.height - 2 * edge : float(rows) * gap;
    const float left = (size.width - width) / 2, bottom = (size.height - height) / 2;
    std::string out = "q 0.72 G 0.4 w\n";
    const auto line = [&out](float x0, float y0, float x1, float y1) {
        char text[96];
        std::snprintf(text, sizeof text, "%.2f %.2f m %.2f %.2f l S\n", double(x0), double(y0), double(x1), double(y1));
        out += text;
    };
    if (ruling != Ruling::Down)
        for (int i = 0; i <= rows; ++i)
            line(left, bottom + float(i) * gap, left + width, bottom + float(i) * gap);
    if (ruling != Ruling::Across)
        for (int i = 0; i <= columns; ++i)
            line(left + float(i) * gap, bottom, left + float(i) * gap, bottom + height);
    return out + "Q\n";
}

void insertBlankPage(Document& document, int at, PageSize size, Ruling ruling)
{
    fz_context* c = document.ctx();
    const std::string commands = rulingCommands(size, ruling);
    document.operation("Insert page", [&] {
        ObjHandle page(c), resources(c);
        BufferHandle contents(c);
        guard(c, [&] {
            resources.ref() = pdf_new_dict(c, document.pdf(), 1);
            contents.ref() = fz_new_buffer(c, commands.size() + 1);
            fz_append_data(c, contents.get(), commands.data(), commands.size());
            page.ref() = pdf_add_page(c, document.pdf(), {0, 0, size.width, size.height}, 0, resources.get(), contents.get());
            pdf_insert_page(c, document.pdf(), at, page.get());
        });
    });
}

void insertImagePage(Document& document, int at, const std::vector<unsigned char>& file, PageSize sheet)
{
    fz_context* c = document.ctx();
    document.operation("Insert image", [&] {
        ObjHandle page(c), resources(c), object(c);
        BufferHandle contents(c), data(c);
        Handle<fz_image, fz_drop_image> image(c);
        guard(c, [&] {
            data.ref() = fz_new_buffer_from_copied_data(c, file.data(), file.size());
            image.ref() = fz_new_image_from_buffer(c, data.get());
            int xres = 0, yres = 0;
            fz_image_resolution(image.get(), &xres, &yres);
            uint8_t orientation = fz_image_orientation(c, image.get());
            const bool sideways = orientation != 0 && (orientation - 1) % 2 == 1;
            float w = float(image->w) * 72 / float(std::max(1, xres)), h = float(image->h) * 72 / float(std::max(1, yres));
            if (sideways)
                std::swap(w, h);
            fz_rect box{0, 0, w, h}, area = box;
            if (sheet.width > 0) {
                // 用紙の向きを画像に合わせ、余白を付けずに中央へ収める
                float pw = sheet.width, ph = sheet.height;
                if ((w > h) != (pw > ph))
                    std::swap(pw, ph);
                const float k = std::min(pw / w, ph / h);
                box = {0, 0, pw, ph};
                area = {(pw - w * k) / 2, (ph - h * k) / 2, (pw + w * k) / 2, (ph + h * k) / 2};
            }
            object.ref() = pdf_add_image(c, document.pdf(), image.get());
            resources.ref() = pdf_new_dict(c, document.pdf(), 1);
            pdf_dict_puts(c, pdf_dict_put_dict(c, resources.get(), PDF_NAME(XObject), 1), "Im0", object.get());
            contents.ref() = fz_new_buffer(c, 64);
            // 写真の向きの情報に合わせて、1×1 の画像を回してから置く
            const fz_matrix upright = fz_image_orientation_matrix(c, image.get());
            fz_matrix m = fz_concat(upright, fz_make_matrix(area.x1 - area.x0, 0, 0, area.y1 - area.y0, area.x0, area.y0));
            fz_append_printf(c, contents.get(), "q %g %g %g %g %g %g cm /Im0 Do Q\n", m.a, m.b, m.c, m.d, m.e, m.f);
            page.ref() = pdf_add_page(c, document.pdf(), box, 0, resources.get(), contents.get());
            pdf_insert_page(c, document.pdf(), at, page.get());
        });
    });
}

void insertPages(Document& document, int at, Document& source, const std::vector<int>& pages, const std::string& title)
{
    checkPages(source, pages);
    for (const int p : std::set<int>(pages.begin(), pages.end()))
        flattenWidgets(source, p);
    fz_context* c = document.ctx();
    std::vector<OutlineItem> outline = document.outline();
    const std::vector<OutlineItem> sourceOutline = source.outline();
    std::vector<std::vector<Link>> links;
    for (const int p : pages)
        links.push_back(source.links(p));

    document.operation("Insert pages", [&] {
        Handle<pdf_graft_map, pdf_drop_graft_map> map(c);
        guard(c, [&] { map.ref() = pdf_new_graft_map(c, document.pdf()); });
        for (size_t i = 0; i < pages.size(); ++i) {
            const int to = at + int(i);
            guard(c, [&] {
                pdf_graft_mapped_page(c, map.get(), to, source.pdf(), pages[i]);
                // 注釈を移す。元のページを指す項目は、ほかのページまで連れてくるので外す
                pdf_obj* from = pdf_dict_get(c, pdf_lookup_page_obj(c, source.pdf(), pages[i]), PDF_NAME(Annots));
                pdf_obj* page = pdf_lookup_page_obj(c, document.pdf(), to);
                pdf_obj* list = nullptr;
                for (int k = 0; k < pdf_array_len(c, from); ++k) {
                    pdf_obj* annot = pdf_array_get(c, from, k);
                    pdf_obj* type = pdf_dict_get(c, annot, PDF_NAME(Subtype));
                    if (type == PDF_NAME(Link) || type == PDF_NAME(Widget) || type == PDF_NAME(Popup) || !pdf_is_dict(c, annot))
                        continue;
                    pdf_obj* light = pdf_copy_dict(c, annot);
                    pdf_obj* grafted = nullptr;
                    fz_var(grafted);
                    fz_try(c)
                    {
                        for (pdf_obj* key : {PDF_NAME(P), PDF_NAME(Popup), PDF_NAME(Parent), PDF_NAME(IRT), PDF_NAME(StructParent)})
                            pdf_dict_del(c, light, key);
                        grafted = pdf_graft_mapped_object(c, map.get(), light);
                        grafted = pdf_add_object_drop(c, document.pdf(), grafted);
                        pdf_dict_put(c, grafted, PDF_NAME(P), page);
                        if (!list)
                            list = pdf_dict_put_array(c, page, PDF_NAME(Annots), 4);
                        pdf_array_push(c, list, grafted);
                    }
                    fz_always(c)
                    {
                        pdf_drop_obj(c, light);
                        pdf_drop_obj(c, grafted);
                    }
                    fz_catch(c) fz_rethrow(c);
                }
            });
        }
        // リンクは、一緒に入れたページを指すものと、外部へのものだけを作り直す
        for (size_t i = 0; i < pages.size(); ++i) {
            const fz_matrix toPdf = fz_invert_matrix(pageMatrix(document, at + int(i)));
            for (const Link& link : links[i]) {
                const auto target = std::ranges::find(pages, link.page);
                if (link.page >= 0 ? target == pages.end() : link.uri.empty())
                    continue;
                const int page = link.page >= 0 ? at + int(target - pages.begin()) : -1;
                const fz_point top = page < 0 ? fz_point{} : fz_transform_point({0, link.y}, fz_invert_matrix(pageMatrix(document, page)));
                guard(c, [&] {
                    pdf_obj* own = pdf_lookup_page_obj(c, document.pdf(), at + int(i));
                    pdf_obj* list = pdf_dict_get(c, own, PDF_NAME(Annots));
                    if (!list)
                        list = pdf_dict_put_array(c, own, PDF_NAME(Annots), 4);
                    pdf_obj* annot = pdf_add_new_dict(c, document.pdf(), 6);
                    pdf_array_push_drop(c, list, annot);
                    pdf_dict_put(c, annot, PDF_NAME(Type), PDF_NAME(Annot));
                    pdf_dict_put(c, annot, PDF_NAME(Subtype), PDF_NAME(Link));
                    pdf_dict_put_rect(c, annot, PDF_NAME(Rect), fz_transform_rect(link.area, toPdf));
                    pdf_array_push_int(c, pdf_dict_put_array(c, annot, PDF_NAME(Border), 3), 0);
                    pdf_array_push_int(c, pdf_dict_get(c, annot, PDF_NAME(Border)), 0);
                    pdf_array_push_int(c, pdf_dict_get(c, annot, PDF_NAME(Border)), 0);
                    if (page >= 0) {
                        pdf_obj* dest = pdf_dict_put_array(c, annot, PDF_NAME(Dest), 5);
                        pdf_array_push(c, dest, pdf_lookup_page_obj(c, document.pdf(), page));
                        pdf_array_push(c, dest, PDF_NAME(XYZ));
                        pdf_array_push(c, dest, PDF_NULL);
                        pdf_array_push_real(c, dest, top.y);
                        pdf_array_push(c, dest, PDF_NULL);
                    } else {
                        pdf_obj* action = pdf_dict_put_dict(c, annot, PDF_NAME(A), 2);
                        pdf_dict_put(c, action, PDF_NAME(S), PDF_NAME(URI));
                        pdf_dict_put_string(c, action, PDF_NAME(URI), link.uri.c_str(), link.uri.size());
                    }
                });
            }
        }
        if (title.empty())
            return;
        const int added = int(pages.size());
        for (OutlineItem& item : outline)
            if (item.page >= at)
                item.page += added;
        std::vector<OutlineItem> inserted{{title, 0, at, 0, false, {}}};
        for (OutlineItem item : sourceOutline) {
            const auto target = std::ranges::find(pages, item.page);
            if (item.page >= 0 && target == pages.end())
                continue;
            item.page = item.page < 0 ? -1 : at + int(target - pages.begin());
            // 間の段が抜けても、つながるようにする
            item.level = std::min(item.level + 1, inserted.back().level + 1);
            inserted.push_back(std::move(item));
        }
        // 入れたページより前を指す、いちばん上の段のしおりの後ろに置く
        size_t place = outline.size();
        for (size_t i = outline.size(); i-- > 0;) {
            if (outline[i].level != 0)
                continue;
            if (outline[i].page >= 0 && outline[i].page < at)
                break;
            place = i;
        }
        outline.insert(outline.begin() + std::ptrdiff_t(place), inserted.begin(), inserted.end());
        setOutline(document, outline);
    });
}

void cropPages(Document& document, const std::vector<int>& pages, const Margins& m)
{
    checkPages(document, pages);
    fz_context* c = document.ctx();
    document.operation("Crop pages", [&] {
        for (const int p : pages) {
            fz_matrix matrix = pageMatrix(document, p);
            guard(c, [&] {
                pdf_obj* page = pdf_lookup_page_obj(c, document.pdf(), p);
                fz_rect box;
                pdf_page_obj_transform(c, page, &box, &matrix);
                const fz_rect seen = fz_transform_rect(box, matrix);
                const fz_rect kept{seen.x0 + m.left, seen.y0 + m.top, seen.x1 - m.right, seen.y1 - m.bottom};
                if (kept.x1 - kept.x0 < 10 || kept.y1 - kept.y0 < 10)
                    fz_throw(c, FZ_ERROR_ARGUMENT, "切り取る幅が大きすぎます（ページ %d）", p + 1);
                pdf_dict_put_rect(c, page, PDF_NAME(CropBox), fz_transform_rect(kept, fz_invert_matrix(matrix)));
            });
        }
    });
}

void resizePages(Document& document, const std::vector<int>& pages, PageSize size, bool fit)
{
    fz_context* c = document.ctx();
    document.operation("Resize pages", [&] {
        for (const int number : pages) {
            PageHandle page(c);
            BufferHandle before(c), after(c);
            guard(c, [&] {
                page.ref() = pdf_load_page(c, document.pdf(), number);
                pdf_obj* obj = page->obj;
                fz_rect view;
                fz_matrix toView;
                pdf_page_transform(c, page.get(), &view, &toView);
                view = fz_transform_rect(view, toView);
                const int rotate = pdf_dict_get_inheritable_int(c, obj, PDF_NAME(Rotate));
                const float w = view.x1 - view.x0, h = view.y1 - view.y0, k = fit ? std::min(size.width / w, size.height / h) : 1;
                // 画面で見た座標で動かしてから、同じ向きの新しい用紙の座標に戻す
                fz_matrix m = fz_concat(toView, fz_concat(fz_translate(-view.x0, -view.y0), fz_scale(k, k)));
                m = fz_concat(m, fz_translate((size.width - w * k) / 2, (size.height - h * k) / 2));
                const int turn = ((rotate % 360) + 360) % 360;
                const bool side = turn == 90 || turn == 270;
                const fz_rect box{0, 0, side ? size.height : size.width, side ? size.width : size.height};
                fz_matrix back = turn == 0 ? fz_make_matrix(1, 0, 0, -1, 0, size.height) : turn == 90 ? fz_make_matrix(0, 1, 1, 0, 0, 0)
                               : turn == 180 ? fz_make_matrix(-1, 0, 0, 1, size.width, 0) : fz_make_matrix(0, -1, -1, 0, size.height, size.width);
                m = fz_concat(m, back);
                before.ref() = fz_new_buffer(c, 64);
                fz_append_printf(c, before.get(), "q %g %g %g %g %g %g cm\n", m.a, m.b, m.c, m.d, m.e, m.f);
                after.ref() = fz_new_buffer_from_copied_data(c, reinterpret_cast<const unsigned char*>("\nQ\n"), 3);
                pdf_obj* old = pdf_dict_get(c, obj, PDF_NAME(Contents));
                pdf_obj* all = pdf_new_array(c, document.pdf(), 3);
                pdf_array_push_drop(c, all, pdf_add_stream(c, document.pdf(), before.get(), nullptr, 0));
                if (pdf_is_array(c, old))
                    for (int i = 0; i < pdf_array_len(c, old); ++i)
                        pdf_array_push(c, all, pdf_array_get(c, old, i));
                else if (old)
                    pdf_array_push(c, all, old);
                pdf_array_push_drop(c, all, pdf_add_stream(c, document.pdf(), after.get(), nullptr, 0));
                pdf_dict_put_drop(c, obj, PDF_NAME(Contents), all);
                pdf_dict_put_rect(c, obj, PDF_NAME(MediaBox), box);
                for (pdf_obj* key : {PDF_NAME(CropBox), PDF_NAME(TrimBox), PDF_NAME(BleedBox), PDF_NAME(ArtBox)})
                    pdf_dict_del(c, obj, key);
                // 注釈・リンク・入力欄。見た目は Rect に合わせて伸び縮みする
                pdf_obj* annots = pdf_dict_get(c, obj, PDF_NAME(Annots));
                for (int i = 0; i < pdf_array_len(c, annots); ++i) {
                    pdf_obj* a = pdf_array_get(c, annots, i);
                    pdf_dict_put_rect(c, a, PDF_NAME(Rect), fz_transform_rect(pdf_dict_get_rect(c, a, PDF_NAME(Rect)), m));
                    for (pdf_obj* key : {PDF_NAME(QuadPoints), PDF_NAME(L), PDF_NAME(Vertices), PDF_NAME(CL), PDF_NAME(InkList)}) {
                        pdf_obj* list = pdf_dict_get(c, a, key);
                        const bool nested = pdf_name_eq(c, key, PDF_NAME(InkList));
                        for (int n = 0; n < (nested ? pdf_array_len(c, list) : 1); ++n) {
                            pdf_obj* numbers = nested ? pdf_array_get(c, list, n) : list;
                            for (int j = 0; j + 1 < pdf_array_len(c, numbers); j += 2) {
                                const fz_point p = fz_transform_point({pdf_array_get_real(c, numbers, j), pdf_array_get_real(c, numbers, j + 1)}, m);
                                pdf_array_put_real(c, numbers, j, p.x);
                                pdf_array_put_real(c, numbers, j + 1, p.y);
                            }
                        }
                    }
                }
            });
        }
    });
}

void uncropPages(Document& document, const std::vector<int>& pages)
{
    checkPages(document, pages);
    fz_context* c = document.ctx();
    document.operation("Uncrop pages", [&] {
        guard(c, [&] {
            for (const int p : pages) {
                pdf_obj* page = pdf_lookup_page_obj(c, document.pdf(), p);
                pdf_dict_put_rect(c, page, PDF_NAME(CropBox), pdf_to_rect(c, pdf_dict_get_inheritable(c, page, PDF_NAME(MediaBox))));
            }
        });
    });
}

void setOutline(Document& document, const std::vector<OutlineItem>& items)
{
    fz_context* c = document.ctx();
    pdf_document* doc = document.pdf();
    std::vector<float> tops;
    for (const OutlineItem& item : items)
        tops.push_back(item.page < 0 ? 0 : fz_transform_point({0, item.y}, fz_invert_matrix(pageMatrix(document, item.page))).y);
    // 段ごとの、今の親と直前のしおり
    std::vector<pdf_obj*> parents(items.size() + 2), previous(items.size() + 2);
    document.operation("Change outline", [&] {
        guard(c, [&] {
            pdf_obj* root = pdf_dict_get(c, pdf_trailer(c, doc), PDF_NAME(Root));
            if (items.empty()) {
                pdf_dict_del(c, root, PDF_NAME(Outlines));
                return;
            }
            pdf_obj* outlines = pdf_add_new_dict(c, doc, 4);
            pdf_dict_put_drop(c, root, PDF_NAME(Outlines), outlines);
            pdf_dict_put(c, outlines, PDF_NAME(Type), PDF_NAME(Outlines));
            parents[0] = outlines;
            int level = 0;
            for (size_t i = 0; i < items.size(); ++i) {
                const OutlineItem& item = items[i];
                const int next = i == 0 ? 0 : std::clamp(item.level, 0, level + 1);
                if (next > level) {
                    parents[size_t(next)] = previous[size_t(level)];
                    previous[size_t(next)] = nullptr;
                }
                level = next;
                pdf_obj* parent = parents[size_t(level)];
                pdf_obj* node = pdf_add_new_dict(c, doc, 8);
                // 参照は、このあと親か隣のしおりが持つ
                if (previous[size_t(level)]) {
                    pdf_dict_put(c, previous[size_t(level)], PDF_NAME(Next), node);
                    pdf_dict_put(c, node, PDF_NAME(Prev), previous[size_t(level)]);
                } else {
                    pdf_dict_put(c, parent, PDF_NAME(First), node);
                }
                pdf_dict_put(c, parent, PDF_NAME(Last), node);
                pdf_dict_put(c, node, PDF_NAME(Parent), parent);
                pdf_drop_obj(c, node);
                previous[size_t(level)] = node;
                pdf_dict_put_text_string(c, node, PDF_NAME(Title), item.title.c_str());
                if (item.page >= 0) {
                    pdf_obj* dest = pdf_dict_put_array(c, node, PDF_NAME(Dest), 5);
                    pdf_array_push(c, dest, pdf_lookup_page_obj(c, doc, item.page));
                    pdf_array_push(c, dest, PDF_NAME(XYZ));
                    pdf_array_push(c, dest, PDF_NULL);
                    pdf_array_push_real(c, dest, tops[i]);
                    pdf_array_push(c, dest, PDF_NULL);
                } else if (!item.uri.empty()) {
                    pdf_obj* action = pdf_dict_put_dict(c, node, PDF_NAME(A), 2);
                    pdf_dict_put(c, action, PDF_NAME(S), PDF_NAME(URI));
                    pdf_dict_put_string(c, action, PDF_NAME(URI), item.uri.c_str(), item.uri.size());
                }
                // 開いているときに見える、下のしおりの数（閉じているときは負）
                int children = 0;
                for (size_t k = i + 1; k < items.size() && items[k].level > item.level; ++k)
                    children += items[k].level == item.level + 1;
                if (children > 0)
                    pdf_dict_put_int(c, node, PDF_NAME(Count), item.open ? children : -children);
            }
            int top = 0;
            for (const OutlineItem& item : items)
                top += item.level == 0;
            pdf_dict_put_int(c, outlines, PDF_NAME(Count), top);
        });
    });
}

void extractPages(const Document& document, const std::vector<int>& pages, const fs::path& path)
{
    splitDocument(document, {pages}, {path}, [](int) { return true; });
}

void splitDocument(const Document& document, const std::vector<std::vector<int>>& parts, const std::vector<fs::path>& paths,
                   const std::function<bool(int)>& progress)
{
    const fs::path work = paths.front().parent_path() / (".pagiseal-split-" + std::to_string(std::random_device{}()) + ".tmp");
    try {
        document.writeCopy(work);
        for (size_t i = 0; i < parts.size(); ++i) {
            if (!progress(int(i)))
                break;
            Document part(document.context(), work, document.password());
            arrangePages(part, parts[i]);
            part.exportTo(paths[i], {});
        }
    } catch (...) {
        std::error_code ec;
        fs::remove(work, ec);
        throw;
    }
    std::error_code ec;
    fs::remove(work, ec);
}

Properties properties(const Document& document)
{
    fz_context* c = document.ctx();
    Properties p;
    const std::pair<const char*, std::string*> fields[] = {{"Title", &p.title},       {"Author", &p.author},     {"Subject", &p.subject},
                                                           {"Keywords", &p.keywords}, {"Creator", &p.creator},   {"Producer", &p.producer},
                                                           {"CreationDate", &p.created}, {"ModDate", &p.modified}};
    for (const auto& [key, value] : fields) {
        const char* text = "";
        guard(c, [&] { text = pdf_to_text_string(c, pdf_dict_gets(c, pdf_dict_get(c, pdf_trailer(c, document.pdf()), PDF_NAME(Info)), key)); });
        *value = text;
    }
    int version = 0;
    guard(c, [&] { version = pdf_version(c, document.pdf()); });
    p.version = std::to_string(version / 10) + '.' + std::to_string(version % 10);
    return p;
}

void setProperties(Document& document, const Properties& p)
{
    fz_context* c = document.ctx();
    document.operation("Change properties", [&] {
        guard(c, [&] {
            pdf_obj* trailer = pdf_trailer(c, document.pdf());
            pdf_obj* info = pdf_dict_get(c, trailer, PDF_NAME(Info));
            if (!pdf_is_dict(c, info)) {
                info = pdf_add_new_dict(c, document.pdf(), 4);
                pdf_dict_put_drop(c, trailer, PDF_NAME(Info), info);
            }
            const struct {
                const char* key;
                const char* value;
            } fields[] = {{"Title", p.title.c_str()}, {"Author", p.author.c_str()}, {"Subject", p.subject.c_str()}, {"Keywords", p.keywords.c_str()}};
            for (const auto& f : fields) {
                if (*f.value)
                    pdf_dict_puts_drop(c, info, f.key, pdf_new_text_string(c, f.value));
                else
                    pdf_dict_dels(c, info, f.key);
            }
            // 古い内容が残る、もう 1 つの情報（XMP）は消す
            pdf_dict_del(c, pdf_dict_get(c, trailer, PDF_NAME(Root)), PDF_NAME(Metadata));
        });
    });
}

} // namespace pagiseal::pdf
