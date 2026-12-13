#include "core/pdf/Links.h"

#include "core/pdf/Guard.h"

namespace pagiseal::pdf {

void addLink(Document& document, int pageNumber, const Link& target)
{
    document.operation("リンクの作成", [&] {
        fz_context* c = document.ctx();
        PageHandle page(c);
        Handle<fz_link, fz_drop_link> made(c);
        const std::string uri = target.page >= 0 ? "#page=" + std::to_string(target.page + 1) : target.uri;
        guard(c, [&] {
            page.ref() = pdf_load_page(c, document.pdf(), pageNumber);
            made.ref() = pdf_create_link(c, page.get(), target.area, uri.c_str());
        });
    });
}

void deleteLink(Document& document, int pageNumber, int index)
{
    document.operation("リンクの削除", [&] {
        fz_context* c = document.ctx();
        PageHandle page(c);
        Handle<fz_link, fz_drop_link> first(c);
        guard(c, [&] {
            page.ref() = pdf_load_page(c, document.pdf(), pageNumber);
            first.ref() = pdf_load_links(c, page.get());
            fz_link* link = first.get();
            for (int i = 0; link && i < index; ++i)
                link = link->next;
            if (link)
                pdf_delete_link(c, page.get(), link);
        });
    });
}

} // namespace pagiseal::pdf
