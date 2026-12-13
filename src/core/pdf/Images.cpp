#include "core/pdf/Images.h"

#include "core/pdf/Guard.h"

#include <algorithm>
#include <cstring>

namespace pagiseal::pdf {

namespace {

constexpr int kNameSize = 64;

// ページの命令をたどり、画像を数える・消す・置き直す。
// 置き直す画像は、切り抜きの枠に隠れない最初の場所に入れ、重なりの順番をできるだけ保つ
class ImageWalker {
public:
    // たどる前に設定する
    fz_matrix start = fz_identity;
    int target = -1;
    bool remove = false;
    const fz_matrix* matrix = nullptr; // ページの座標での、新しい置き方
    const char* newName = nullptr;     // 差し替える画像の名前
    fz_image* newImage = nullptr;
    fz_image** exported = nullptr;

    std::vector<PageImage>* list = nullptr;

    static pdf_processor* create(fz_context* ctx, pdf_document* doc, pdf_processor* chain, int structParents, fz_matrix transform,
                                 pdf_filter_options* options, void* opaque)
    {
        auto* self = static_cast<ImageWalker*>(opaque);
        static pdf_sanitize_filter_options sanitize{};
        pdf_processor* p = pdf_new_sanitize_filter(ctx, doc, chain, structParents, transform, options, &sanitize);
        self->m_base = *p;
        self->m_depth = 0;
        self->m_count = 0;
        self->m_levels[0] = {self->start, fz_infinite_rect};
        self->m_pending = false;
        s_current = self;
        p->op_q = [](fz_context* c, pdf_processor* q) {
            if (s_current->m_depth + 1 < kLevels)
                s_current->m_levels[s_current->m_depth + 1] = s_current->m_levels[s_current->m_depth];
            ++s_current->m_depth;
            s_current->m_base.op_q(c, q);
        };
        p->op_Q = [](fz_context* c, pdf_processor* q) {
            s_current->m_base.op_Q(c, q);
            if (s_current->m_depth > 0)
                --s_current->m_depth;
            s_current->flush(c, q, false);
        };
        p->op_cm = [](fz_context* c, pdf_processor* q, float a, float b, float cc, float d, float e, float f) {
            fz_matrix& m = s_current->level().ctm;
            m = fz_concat(fz_make_matrix(a, b, cc, d, e, f), m);
            s_current->m_base.op_cm(c, q, a, b, cc, d, e, f);
        };
        p->op_re = [](fz_context* c, pdf_processor* q, float x, float y, float w, float h) {
            s_current->include(x, y), s_current->include(x + w, y), s_current->include(x, y + h), s_current->include(x + w, y + h);
            s_current->m_base.op_re(c, q, x, y, w, h);
        };
        p->op_m = [](fz_context* c, pdf_processor* q, float x, float y) { s_current->include(x, y), s_current->m_base.op_m(c, q, x, y); };
        p->op_l = [](fz_context* c, pdf_processor* q, float x, float y) { s_current->include(x, y), s_current->m_base.op_l(c, q, x, y); };
        p->op_c = [](fz_context* c, pdf_processor* q, float a, float b, float d, float e, float f, float g) {
            s_current->include(a, b), s_current->include(d, e), s_current->include(f, g);
            s_current->m_base.op_c(c, q, a, b, d, e, f, g);
        };
        p->op_W = [](fz_context* c, pdf_processor* q) { s_current->m_clips = true, s_current->m_base.op_W(c, q); };
        p->op_Wstar = [](fz_context* c, pdf_processor* q) { s_current->m_clips = true, s_current->m_base.op_Wstar(c, q); };
#define PAGISEAL_PATH_END(op) \
        p->op = [](fz_context* c, pdf_processor* q) { \
            s_current->m_base.op(c, q); \
            s_current->endPath(); \
        };
        PAGISEAL_PATH_END(op_n)
        PAGISEAL_PATH_END(op_S)
        PAGISEAL_PATH_END(op_s)
        PAGISEAL_PATH_END(op_F)
        PAGISEAL_PATH_END(op_f)
        PAGISEAL_PATH_END(op_fstar)
        PAGISEAL_PATH_END(op_B)
        PAGISEAL_PATH_END(op_Bstar)
        PAGISEAL_PATH_END(op_b)
        PAGISEAL_PATH_END(op_bstar)
#undef PAGISEAL_PATH_END
        p->op_Do_image = [](fz_context* c, pdf_processor* q, const char* name, fz_image* image) {
            if (!s_current->visit(c, q, name, image))
                s_current->m_base.op_Do_image(c, q, name, image);
        };
        p->op_BI = [](fz_context* c, pdf_processor* q, fz_image* image, const char* colorspace) {
            if (!s_current->visit(c, q, nullptr, image))
                s_current->m_base.op_BI(c, q, image, colorspace);
        };
        p->close_processor = [](fz_context* c, pdf_processor* q) {
            s_current->flush(c, q, true);
            if (s_current->m_base.close_processor)
                s_current->m_base.close_processor(c, q);
        };
        return p;
    }

private:
    static constexpr int kLevels = 128;
    struct Level {
        fz_matrix ctm;
        fz_rect clip;
    };

    Level& level() { return m_levels[std::min(m_depth, kLevels - 1)]; }

    void include(float x, float y)
    {
        const fz_point p = fz_transform_point({x, y}, level().ctm);
        if (!m_hasPath)
            m_path = {p.x, p.y, p.x, p.y};
        m_path = {std::min(m_path.x0, p.x), std::min(m_path.y0, p.y), std::max(m_path.x1, p.x), std::max(m_path.y1, p.y)};
        m_hasPath = true;
    }

    void endPath()
    {
        if (m_clips)
            level().clip = m_hasPath ? fz_intersect_rect(level().clip, m_path) : fz_empty_rect;
        m_clips = m_hasPath = false;
    }

    // 対象の画像なら、その場では描かずに true を返す
    bool visit(fz_context* c, pdf_processor* q, const char* name, fz_image* image)
    {
        const int index = m_count++;
        const fz_matrix& m = level().ctm;
        if (list && m_listed < int(list->size())) {
            PageImage& item = (*list)[size_t(m_listed++)];
            item.index = index;
            item.matrix = m;
            item.area = fz_transform_rect(fz_unit_rect, m);
            item.width = image ? image->w : 0;
            item.height = image ? image->h : 0;
        }
        if (index != target)
            return false;
        if (exported && image)
            *exported = fz_keep_image(c, image);
        if (remove)
            return true;
        if (!matrix && !newName)
            return false;
        if (!name && !newName)
            fz_throw(c, FZ_ERROR_ARGUMENT, "この画像は、ページの命令の中に直接書かれているため、動かせません。書き出して差し替えてください");
        m_place = matrix ? *matrix : m;
        if (!newName)
            fz_strlcpy(m_name, name, sizeof m_name);
        else
            fz_strlcpy(m_name, newName, sizeof m_name);
        m_image = newName ? newImage : image; // 資源の一覧が持っている間は使える
        m_pending = true;
        flush(c, q, false);
        return true;
    }

    void flush(fz_context* c, pdf_processor* q, bool always)
    {
        if (!m_pending)
            return;
        const fz_rect area = fz_transform_rect(fz_unit_rect, m_place);
        if (!always && !fz_contains_rect(fz_expand_rect(level().clip, 0.5f), area))
            return;
        fz_matrix inverse;
        if (fz_try_invert_matrix(&inverse, level().ctm))
            return;
        m_pending = false;
        const fz_matrix m = fz_concat(m_place, inverse);
        m_base.op_q(c, q);
        m_base.op_cm(c, q, m.a, m.b, m.c, m.d, m.e, m.f);
        m_base.op_Do_image(c, q, m_name, m_image);
        m_base.op_Q(c, q);
    }

    static thread_local ImageWalker* s_current;
    pdf_processor m_base{};
    Level m_levels[kLevels];
    int m_depth = 0;
    int m_count = 0;
    int m_listed = 0;
    fz_rect m_path{};
    bool m_hasPath = false, m_clips = false;
    bool m_pending = false;
    fz_matrix m_place{};
    char m_name[kNameSize] = "";
    fz_image* m_image = nullptr;
};
thread_local ImageWalker* ImageWalker::s_current = nullptr;

using ImageHandle = Handle<fz_image, fz_drop_image>;

void walk(const Document& document, pdf_page* page, ImageWalker& walker, bool update)
{
    fz_context* c = document.ctx();
    guard(c, [&] {
        fz_rect box;
        pdf_page_transform(c, page, &box, &walker.start);
        pdf_filter_factory filters[2] = {{ImageWalker::create, &walker}, {nullptr, nullptr}};
        pdf_filter_options options{};
        options.filters = filters;
        options.no_update = !update;
        pdf_filter_page_contents(c, document.pdf(), page, &options);
    });
}

} // namespace

std::vector<PageImage> listImages(const Document& document, int number)
{
    fz_context* c = document.ctx();
    PageHandle page(c);
    guard(c, [&] { page.ref() = pdf_load_page(c, document.pdf(), number); });
    std::vector<PageImage> images(400); // 途中で例外が起きても安全なように、先に場所を取る
    for (PageImage& i : images)
        i.index = -1;
    ImageWalker walker;
    walker.list = &images;
    walk(document, page.get(), walker, false);
    std::erase_if(images, [](const PageImage& i) { return i.index < 0; });
    return images;
}

void changeImage(Document& document, int number, int index, const ImageChange& change)
{
    fz_context* c = document.ctx();
    document.operation("Change image", [&] {
        PageHandle page(c);
        guard(c, [&] { page.ref() = pdf_load_page(c, document.pdf(), number); });
        ImageWalker walker;
        walker.target = index;
        walker.remove = change.remove;
        walker.matrix = change.matrix ? &*change.matrix : nullptr;
        ImageHandle picture(c);
        char name[kNameSize] = "";
        if (change.replacement) {
            BufferHandle data(c);
            guard(c, [&] {
                data.ref() = fz_new_buffer_from_copied_data(c, change.replacement->data(), change.replacement->size());
                picture.ref() = fz_new_image_from_buffer(c, data.get());
                pdf_obj* objects = pdf_dict_get(c, pdf_page_resources(c, page.get()), PDF_NAME(XObject));
                int n = 0;
                do
                    fz_snprintf(name, sizeof name, "PgSImage%d", n++);
                while (pdf_dict_gets(c, objects, name));
            });
            walker.newName = name;
            walker.newImage = picture.get();
        }
        walk(document, page.get(), walker, true);
        if (change.replacement)
            guard(c, [&] {
                pdf_obj* resources = pdf_dict_get(c, page->obj, PDF_NAME(Resources));
                pdf_obj* objects = pdf_dict_get(c, resources, PDF_NAME(XObject));
                if (!objects)
                    objects = pdf_dict_put_dict(c, resources, PDF_NAME(XObject), 2);
                pdf_dict_puts_drop(c, objects, name, pdf_add_image(c, document.pdf(), picture.get()));
            });
    });
}

void addImage(Document& document, int number, const std::vector<unsigned char>& file, const fz_matrix& matrix)
{
    fz_context* c = document.ctx();
    document.operation("Add image", [&] {
        PageHandle page(c);
        BufferHandle data(c), before(c), after(c);
        ImageHandle picture(c);
        guard(c, [&] {
            page.ref() = pdf_load_page(c, document.pdf(), number);
            fz_rect box;
            fz_matrix toScreen;
            pdf_page_transform(c, page.get(), &box, &toScreen);
            const fz_matrix m = fz_concat(matrix, fz_invert_matrix(toScreen));
            data.ref() = fz_new_buffer_from_copied_data(c, file.data(), file.size());
            picture.ref() = fz_new_image_from_buffer(c, data.get());
            pdf_obj* shared = pdf_dict_get_inheritable(c, page->obj, PDF_NAME(Resources));
            pdf_obj* own = shared ? pdf_copy_dict(c, shared) : pdf_new_dict(c, document.pdf(), 2);
            pdf_dict_put_drop(c, page->obj, PDF_NAME(Resources), own);
            pdf_obj* old = pdf_dict_get(c, own, PDF_NAME(XObject));
            pdf_obj* objects = old ? pdf_copy_dict(c, old) : pdf_new_dict(c, document.pdf(), 2);
            pdf_dict_put_drop(c, own, PDF_NAME(XObject), objects);
            char name[kNameSize];
            int n = 0;
            do
                fz_snprintf(name, sizeof name, "PgSImage%d", n++);
            while (pdf_dict_gets(c, objects, name));
            pdf_dict_puts_drop(c, objects, name, pdf_add_image(c, document.pdf(), picture.get()));
            before.ref() = fz_new_buffer_from_copied_data(c, reinterpret_cast<const unsigned char*>("q\n"), 2);
            after.ref() = fz_new_buffer(c, 128);
            fz_append_printf(c, after.get(), "Q\nq %g %g %g %g %g %g cm /%s Do Q\n", m.a, m.b, m.c, m.d, m.e, m.f, name);
            pdf_obj* contents = pdf_dict_get(c, page->obj, PDF_NAME(Contents));
            pdf_obj* merged = pdf_new_array(c, document.pdf(), 4);
            fz_try(c)
            {
                pdf_array_push_drop(c, merged, pdf_add_stream(c, document.pdf(), before.get(), nullptr, 0));
                if (pdf_is_array(c, contents))
                    for (int i = 0; i < pdf_array_len(c, contents); ++i)
                        pdf_array_push(c, merged, pdf_array_get(c, contents, i));
                else if (contents)
                    pdf_array_push(c, merged, contents);
                pdf_array_push_drop(c, merged, pdf_add_stream(c, document.pdf(), after.get(), nullptr, 0));
                pdf_dict_put(c, page->obj, PDF_NAME(Contents), merged);
            }
            fz_always(c) pdf_drop_obj(c, merged);
            fz_catch(c) fz_rethrow(c);
        });
    });
}

std::vector<unsigned char> exportImage(const Document& document, int number, int index, std::string* extension)
{
    fz_context* c = document.ctx();
    PageHandle page(c);
    ImageHandle image(c);
    guard(c, [&] { page.ref() = pdf_load_page(c, document.pdf(), number); });
    ImageWalker walker;
    walker.target = index;
    walker.exported = &image.ref();
    walk(document, page.get(), walker, false);
    if (!image)
        throw PdfError(FZ_ERROR_ARGUMENT, "画像が見つかりません");
    BufferHandle out(c);
    bool jpeg = false;
    guard(c, [&] {
        fz_compressed_buffer* original = fz_compressed_image_buffer(c, image.get());
        jpeg = original && original->params.type == FZ_IMAGE_JPEG && !image->mask && image->colorspace && fz_colorspace_n(c, image->colorspace) != 4;
        out.ref() = jpeg ? fz_keep_buffer(c, original->buffer) : fz_new_buffer_from_image_as_png(c, image.get(), fz_default_color_params);
    });
    *extension = jpeg ? ".jpg" : ".png";
    return {out->data, out->data + out->len};
}

} // namespace pagiseal::pdf
