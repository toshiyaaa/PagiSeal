#include "core/pdf/Document.h"

#include "core/pdf/Linearize.h"
#include "core/pdf/TextTidy.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <random>

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace pagiseal::pdf {

std::string toUtf8(const fs::path& path)
{
    const auto s = path.u8string();
    return {reinterpret_cast<const char*>(s.data()), s.size()};
}

namespace {

// 電源が落ちても中身が残るよう、ディスクに書き切る
void flushToDisk(const fs::path& path)
{
#ifdef _WIN32
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    const bool ok = h != INVALID_HANDLE_VALUE && FlushFileBuffers(h);
    if (h != INVALID_HANDLE_VALUE)
        CloseHandle(h);
#else
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    const bool ok = fd >= 0 && ::fsync(fd) == 0;
    if (fd >= 0)
        ::close(fd);
#endif
    if (!ok)
        throw std::runtime_error("ディスクに書き込めません: " + toUtf8(path));
}

void replaceFile(const fs::path& from, const fs::path& to)
{
#ifdef _WIN32
    if (!MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        throw std::runtime_error("ファイルを置き換えられません: " + toUtf8(to));
#else
    std::error_code ec;
    if (fs::exists(to, ec))
        fs::permissions(from, fs::status(to).permissions(), ec);
    fs::rename(from, to);
#endif
}

bool canCreateIn(const fs::path& folder)
{
    const fs::path probe = folder / ".pagiseal-probe.tmp";
    const bool ok = std::ofstream(probe).good();
    std::error_code ec;
    fs::remove(probe, ec);
    return ok;
}

void overwrite(const fs::path& from, const fs::path& to)
{
    std::ifstream in(from, std::ios::binary);
    std::ofstream out(to, std::ios::binary | std::ios::trunc);
    out << in.rdbuf();
    out.close();
    if (!in || !out)
        throw std::runtime_error("ファイルに書き込めません: " + toUtf8(to));
    flushToDisk(to);
}

} // namespace

Document::Document(Context& context, const fs::path& path, const std::string& password)
    : m_context(context), m_password(password)
{
    fz_context* c = ctx();
    const std::string name = toUtf8(path);
    try {
        // ファイルを開いたままにしない。Windows では開いているファイルを置き換えられず、
        // どの OS でも、ほかのアプリが上書きすると読みかけの内容が壊れるため、先に全部読む
        guard(c, [&] {
            fz_buffer* data = nullptr;
            fz_stream* in = nullptr;
            fz_var(data);
            fz_var(in);
            fz_try(c)
            {
                data = fz_read_file(c, name.c_str());
                in = fz_open_buffer(c, data);
                m_doc = pdf_open_document_with_stream(c, in);
            }
            fz_always(c)
            {
                fz_drop_stream(c, in);
                fz_drop_buffer(c, data);
            }
            fz_catch(c) fz_rethrow(c);
        });
        authenticate();
        int repaired = 0;
        guard(c, [&] { repaired = pdf_was_repaired(c, m_doc); });
        if (repaired)
            rebuild();
        guard(c, [&] { pdf_enable_journal(c, m_doc); });
    } catch (...) {
        pdf_drop_document(c, m_doc);
        throw;
    }
}

Document::Document(Context& context) : m_context(context), m_created(true)
{
    fz_context* c = ctx();
    guard(c, [&] {
        m_doc = pdf_create_document(c);
        pdf_enable_journal(c, m_doc);
    });
}

void Document::authenticate()
{
    fz_context* c = ctx();
    int ok = 1;
    guard(c, [&] {
        if (pdf_needs_password(c, m_doc))
            ok = pdf_authenticate_password(c, m_doc, m_password.c_str());
    });
    if (!ok)
        throw PasswordError(FZ_ERROR_ARGUMENT, "パスワードが違います");
}

// 壊れた PDF は追記の形で書き出せないので、直した内容をメモリー上で正しい PDF に作り直す
void Document::rebuild()
{
    fz_context* c = ctx();
    pdf_document* fixed = nullptr;
    guard(c, [&] {
        fz_buffer* buffer = nullptr;
        fz_output* out = nullptr;
        fz_stream* in = nullptr;
        fz_var(buffer);
        fz_var(out);
        fz_var(in);
        fz_try(c)
        {
            buffer = fz_new_buffer(c, 0);
            out = fz_new_output_with_buffer(c, buffer);
            pdf_write_options opts = pdf_default_write_options;
            opts.do_garbage = 1;
            opts.do_encrypt = PDF_ENCRYPT_KEEP;
            pdf_write_document(c, m_doc, out, &opts);
            fz_close_output(c, out);
            in = fz_open_buffer(c, buffer);
            fixed = pdf_open_document_with_stream(c, in);
        }
        fz_always(c)
        {
            fz_drop_stream(c, in);
            fz_drop_output(c, out);
            fz_drop_buffer(c, buffer);
        }
        fz_catch(c) fz_rethrow(c);
    });
    pdf_drop_document(c, m_doc);
    m_doc = fixed;
    m_repaired = true;
    authenticate();
}

Document::~Document()
{
    m_drawings.clear();
    pdf_drop_document(ctx(), m_doc);
}

int Document::pageCount() const
{
    int n = 0;
    guard(ctx(), [&] { n = pdf_count_pages(ctx(), m_doc); });
    return n;
}

std::string Document::pageText(int page) const
{
    // 段落ごとに 1 行にする。折り返しは、日本語ならそのまま、英文なら空白を入れてつなぐ
    const auto wide = [](char32_t ch) { return ch >= 0x2E80 && !(ch >= 0xAC00 && ch <= 0xD7AF); };
    const std::vector<TextChar> chars = textChars(page);
    std::string result;
    for (size_t i = 0; i < chars.size(); ++i) {
        const TextChar& ch = chars[i];
        char utf8[8];
        const bool hyphen = ch.code == 0xAD;
        if (!hyphen)
            result.append(utf8, size_t(fz_runetochar(utf8, int(ch.code))));
        if (ch.blockEnd)
            result += '\n';
        else if (ch.lineEnd && !hyphen && ch.code != ' ' && i + 1 < chars.size() && !(wide(ch.code) && wide(chars[i + 1].code)))
            result += ' ';
    }
    return result;
}

Image Document::render(int page, float dpi) const
{
    fz_context* c = ctx();
    PixmapHandle pix(c);
    guard(c, [&] {
        pix.ref() = fz_new_pixmap_from_page_number(c, &m_doc->super, page, fz_scale(dpi / 72, dpi / 72),
                                                   fz_device_rgb(c), 0);
    });
    Image image{pix->w, pix->h, {}};
    image.rgb.reserve(size_t(pix->w) * pix->h * 3);
    for (int y = 0; y < pix->h; ++y) {
        const unsigned char* row = pix->samples + y * pix->stride;
        image.rgb.insert(image.rgb.end(), row, row + size_t(pix->w) * 3);
    }
    return image;
}

void Document::renderToPng(int page, float dpi, const fs::path& path) const
{
    fz_context* c = ctx();
    const std::string name = toUtf8(path);
    PixmapHandle pix(c);
    guard(c, [&] {
        pix.ref() = fz_new_pixmap_from_page_number(c, &m_doc->super, page, fz_scale(dpi / 72, dpi / 72),
                                                   fz_device_rgb(c), 0);
        fz_save_pixmap_as_png(c, pix.get(), name.c_str());
    });
}

std::vector<PageSize> Document::pageSizes() const
{
    fz_context* c = ctx();
    std::vector<PageSize> sizes(size_t(pageCount()), PageSize{595, 842});
    for (size_t i = 0; i < sizes.size(); ++i) {
        fz_rect box{};
        // 壊れたページがあっても、ほかのページは開けるようにする
        try {
            guard(c, [&] {
                fz_matrix ctm;
                pdf_page_obj_transform(c, pdf_lookup_page_obj(c, m_doc, int(i)), &box, &ctm);
                box = fz_transform_rect(box, ctm);
            });
        } catch (const PdfError&) {
            continue;
        }
        if (box.x1 - box.x0 >= 1 && box.y1 - box.y0 >= 1)
            sizes[i] = {box.x1 - box.x0, box.y1 - box.y0};
    }
    return sizes;
}

std::vector<int> Document::pageIds() const
{
    fz_context* c = ctx();
    std::vector<int> ids(static_cast<size_t>(pageCount()));
    guard(c, [&] {
        for (size_t i = 0; i < ids.size(); ++i)
            ids[i] = pdf_to_num(c, pdf_lookup_page_obj(c, m_doc, int(i)));
    });
    return ids;
}

std::vector<OutlineItem> Document::outline() const
{
    fz_context* c = ctx();
    Handle<fz_outline, fz_drop_outline> root(c);
    guard(c, [&] { root.ref() = fz_load_outline(c, &m_doc->super); });

    std::vector<OutlineItem> items;
    std::vector<const fz_outline*> parents;
    const fz_outline* node = root.get();
    while (node || !parents.empty()) {
        if (!node) {
            node = parents.back()->next;
            parents.pop_back();
            continue;
        }
        const bool inside = node->page.page >= 0;
        items.push_back({node->title ? node->title : "", int(parents.size()), inside ? node->page.page : -1,
                         std::isfinite(node->y) ? node->y : 0, node->is_open != 0,
                         !inside && node->uri ? node->uri : ""});
        if (node->down) {
            parents.push_back(node);
            node = node->down;
        } else {
            node = node->next;
        }
    }
    return items;
}

std::vector<Link> Document::links(int page) const
{
    fz_context* c = ctx();
    Handle<fz_page, fz_drop_page> p(c);
    Handle<fz_link, fz_drop_link> first(c);
    guard(c, [&] {
        p.ref() = fz_load_page(c, &m_doc->super, page);
        first.ref() = fz_load_links(c, p.get());
    });
    std::vector<Link> result;
    int index = -1;
    for (const fz_link* l = first.get(); l; l = l->next) {
        ++index;
        if (!l->uri)
            continue;
        Link link{l->rect, -1, 0, {}, index};
        float x = 0, y = 0;
        int external = 0;
        try {
            guard(c, [&] {
                external = fz_is_external_link(c, l->uri);
                if (!external)
                    link.page = fz_resolve_link(c, &m_doc->super, l->uri, &x, &y).page;
            });
        } catch (const PdfError&) {
            continue;
        }
        link.y = std::isfinite(y) ? y : 0;
        if (external)
            link.uri = l->uri;
        else if (link.page < 0)
            continue;
        result.push_back(std::move(link));
    }
    return result;
}

std::vector<TextChar> Document::textChars(int page) const
{
    fz_context* c = ctx();
    StextHandle text(c);
    guard(c, [&] { text.ref() = fz_new_stext_page_from_page_number(c, &m_doc->super, page, nullptr);
        tidyText(text.get()); });
    std::vector<TextChar> chars;
    for (const fz_stext_block* b = text->first_block; b; b = b->next) {
        if (b->type != FZ_STEXT_BLOCK_TEXT)
            continue;
        for (const fz_stext_line* l = b->u.t.first_line; l; l = l->next)
            for (const fz_stext_char* ch = l->first_char; ch; ch = ch->next)
                chars.push_back({char32_t(ch->c), ch->quad, ch->next == nullptr, ch->next == nullptr && l->next == nullptr, l->wmode != 0});
    }
    return chars;
}

const Document::Drawing& Document::drawing(int page) const
{
    for (auto it = m_drawings.begin(); it != m_drawings.end(); ++it)
        if (it->page == page) {
            m_drawings.splice(m_drawings.begin(), m_drawings, it);
            return m_drawings.front();
        }
    fz_context* c = ctx();
    Handle<fz_page, fz_drop_page> p(c);
    fz_display_list* list = nullptr;
    fz_rect box{};
    guard(c, [&] {
        p.ref() = fz_load_page(c, &m_doc->super, page);
        box = fz_bound_page(c, p.get());
        list = fz_new_display_list_from_page(c, p.get());
    });
    std::shared_ptr<fz_display_list> shared(list, [c](fz_display_list* l) { fz_drop_display_list(c, l); });
    m_drawings.push_front({page, {box.x1 - box.x0, box.y1 - box.y0}, std::move(shared)});
    constexpr size_t kKeep = 12;
    if (m_drawings.size() > kKeep)
        m_drawings.pop_back();
    return m_drawings.front();
}

bool Document::renderArea(int page, const RenderArea& area, unsigned char* rgb, int stride, Cancel* cancel) const
{
    fz_context* c = ctx();
    const Drawing& d = drawing(page);
    fz_matrix ctm = fz_concat(fz_scale(area.scale, area.scale), fz_rotate(float(area.rotation)));
    const fz_rect turned = fz_transform_rect({0, 0, d.size.width, d.size.height}, ctm);
    ctm = fz_concat(ctm, fz_translate(-turned.x0, -turned.y0));

    PixmapHandle pix(c);
    Handle<fz_device, fz_drop_device> device(c);
    fz_cookie* cookie = cancel ? cancel->cookie() : nullptr;
    guard(c, [&] {
        pix.ref() = fz_new_pixmap_with_data(c, fz_device_rgb(c), area.width, area.height, nullptr, 0, stride, rgb);
        pix->x = area.x;
        pix->y = area.y;
        fz_clear_pixmap_with_value(c, pix.get(), 255);
        device.ref() = fz_new_draw_device(c, fz_identity, pix.get());
        fz_run_display_list(c, d.list.get(), device.get(), ctm, fz_rect_from_irect(fz_pixmap_bbox(c, pix.get())), cookie);
        fz_close_device(c, device.get());
    });
    return !cancel || !cancel->requested();
}

void Document::operation(const char* name, const std::function<void()>& change)
{
    fz_context* c = ctx();
    contentChanged();
    guard(c, [&] {
        // MuPDF は、入れたフォントと画像の番号を覚えて使い回す。元に戻したり、文字を減らしたりした後は使えないので捨てる
        pdf_drop_resource_tables(c, m_doc);
        m_doc->resources = {};
        pdf_begin_operation(c, m_doc, name);
    });
    try {
        change();
        guard(c, [&] { pdf_end_operation(c, m_doc); });
    } catch (...) {
        try {
            guard(c, [&] { pdf_abandon_operation(c, m_doc); });
        } catch (const PdfError&) {
        }
        contentChanged();
        throw;
    }
    contentChanged();
}

int Document::historyPosition() const
{
    int steps = 0, position = 0;
    guard(ctx(), [&] { position = pdf_undoredo_state(ctx(), m_doc, &steps); });
    return position;
}

bool Document::canUndo() const
{
    int can = 0;
    guard(ctx(), [&] { can = pdf_can_undo(ctx(), m_doc); });
    return can != 0;
}

bool Document::canRedo() const
{
    int can = 0;
    guard(ctx(), [&] { can = pdf_can_redo(ctx(), m_doc); });
    return can != 0;
}

void Document::undo()
{
    contentChanged();
    guard(ctx(), [&] { pdf_undo(ctx(), m_doc); });
}

void Document::redo()
{
    contentChanged();
    guard(ctx(), [&] { pdf_redo(ctx(), m_doc); });
}

bool Document::hasSignature() const
{
    fz_context* c = ctx();
    int flags = 0;
    guard(c, [&] {
        pdf_obj* form = pdf_dict_getp(c, pdf_trailer(c, m_doc), "Root/AcroForm");
        flags = pdf_dict_get_int(c, form, PDF_NAME(SigFlags));
    });
    return (flags & 1) != 0;
}

// 元のファイルの後ろに、変更分だけを足したものを書く
void Document::writeSnapshot(const fs::path& output) const
{
    fz_context* c = ctx();
    const std::string name = toUtf8(output);
    // 通常の保存は開いている文書そのものを書き換え、取り消し履歴にも影響する。
    // そのため、文書を変えないスナップショットを書き出し、開き直した写しを整理する
    // MuPDF 1.28.7 のスナップショットは、変更分の数（num_incremental_sections）を 0 に戻して
    // しまい、その後の取り消しが効かなくなる。元の値に戻す（core_test で確認している）
    const int sections = m_doc->num_incremental_sections;
    guard(c, [&] {
        fz_try(c)
        {
            if (m_created) // 新しい文書には、元になるファイルがない
                pdf_save_document(c, m_doc, name.c_str(), nullptr);
            else
                pdf_save_snapshot(c, m_doc, name.c_str());
        }
        fz_always(c) m_doc->num_incremental_sections = sections;
        fz_catch(c) fz_rethrow(c);
    });
}

// 表示に要らない控え（ページの縮小版、作ったアプリの作業用データ）を除く。guard の中で呼ぶ
static void dropExtras(fz_context* c, pdf_document* doc)
{
    for (int i = 0, n = pdf_count_pages(c, doc); i < n; ++i) {
        pdf_obj* page = pdf_lookup_page_obj(c, doc, i);
        pdf_dict_dels(c, page, "Thumb");
        pdf_dict_dels(c, page, "PieceInfo");
    }
    pdf_dict_dels(c, pdf_dict_get(c, pdf_trailer(c, doc), PDF_NAME(Root)), "PieceInfo");
}

// 今の内容を output に書き、開き直して検査する
void Document::write(const fs::path& output, const fs::path& workFolder, const SaveOptions& wanted) const
{
    std::error_code ec;
    std::random_device random;
    const fs::path raw = workFolder / (".pagiseal-" + std::to_string(random()) + "-raw.tmp");
    const std::string outputName = toUtf8(output);
    fz_context* c = ctx();
    const int pages = pageCount();
    const bool plain = wanted.security == SaveOptions::Security::Keep && wanted.imageDpi <= 0 && !wanted.subsetFonts && !wanted.web;
    if (wanted.web && (wanted.security == SaveOptions::Security::Protect || (wanted.security == SaveOptions::Security::Keep && isEncrypted())))
        throw std::runtime_error("パスワードの付いた PDF は、Web 用に最適化できません。\n先に［保護と署名］の［パスワードを外して保存］を行ってください。");
    const fs::path plainFile = workFolder / (".pagiseal-" + std::to_string(random()) + "-web.tmp");
    const std::string writtenName = wanted.web ? toUtf8(plainFile) : outputName;
    if (plain && hasSignature() && !m_repaired) {
        // 署名は元の内容のバイト列に対するものなので、書き直さずに変更分だけを足す
        writeSnapshot(output);
        Document check(m_context, output, m_password);
        if (check.pageCount() != pages)
            throw std::runtime_error("保存したファイルの検査に失敗しました（ページ数が違います）");
        return;
    }
    try {
        writeSnapshot(raw);
        {
            Document copy(m_context, raw, m_password);
            if (wanted.imageDpi > 0 || wanted.subsetFonts) {
                const std::string quality = std::to_string(std::clamp(wanted.imageQuality, 1, 100));
                copy.operation("Reduce size", [&] { guard(c, [&] {
                    if (wanted.strong)
                        dropExtras(c, copy.m_doc);
                    if (wanted.subsetFonts)
                        pdf_subset_fonts(c, copy.m_doc, 0, nullptr);
                    if (wanted.imageDpi > 0) {
                        char* q = const_cast<char*>(quality.c_str());
                        pdf_image_rewriter_options o{};
                        // 2 値の画像（文字の読み取りなど）は、にじむので細かさを残す
                        const int dpi = wanted.imageDpi, limit = dpi + dpi / 4;
                        o.color_lossy_image_subsample_method = o.color_lossless_image_subsample_method = FZ_SUBSAMPLE_BICUBIC;
                        o.gray_lossy_image_subsample_method = o.gray_lossless_image_subsample_method = FZ_SUBSAMPLE_BICUBIC;
                        o.color_lossy_image_subsample_threshold = o.color_lossless_image_subsample_threshold = limit;
                        o.gray_lossy_image_subsample_threshold = o.gray_lossless_image_subsample_threshold = limit;
                        o.color_lossy_image_subsample_to = o.color_lossless_image_subsample_to = dpi;
                        o.gray_lossy_image_subsample_to = o.gray_lossless_image_subsample_to = dpi;
                        o.color_lossy_image_recompress_method = o.gray_lossy_image_recompress_method = FZ_RECOMPRESS_JPEG;
                        o.color_lossless_image_recompress_method = o.gray_lossless_image_recompress_method = FZ_RECOMPRESS_LOSSLESS;
                        o.color_lossy_image_recompress_quality = o.gray_lossy_image_recompress_quality = q;
                        o.bitonal_image_recompress_method = FZ_RECOMPRESS_FAX;
                        if (wanted.strong) {
                            o.color_lossless_image_recompress_method = o.gray_lossless_image_recompress_method = FZ_RECOMPRESS_JPEG;
                            o.color_lossless_image_recompress_quality = o.gray_lossless_image_recompress_quality = q;
                            o.bitonal_image_subsample_method = FZ_SUBSAMPLE_AVERAGE;
                            o.bitonal_image_subsample_threshold = 450;
                            o.bitonal_image_subsample_to = 300;
                        }
                        o.recompress_when = FZ_RECOMPRESS_WHEN_SMALLER;
                        pdf_rewrite_images(c, copy.m_doc, &o);
                    }
                }); });
            }
            guard(c, [&] {
                pdf_write_options opts = pdf_default_write_options;
                opts.do_compress = 1;
                opts.do_compress_images = 1;
                opts.do_compress_fonts = 1;
                opts.do_garbage = 2;
                opts.do_encrypt = PDF_ENCRYPT_KEEP;
                if (wanted.security == SaveOptions::Security::Remove)
                    opts.do_encrypt = PDF_ENCRYPT_NONE;
                if (wanted.security == SaveOptions::Security::Protect) {
                    opts.do_encrypt = PDF_ENCRYPT_AES_256;
                    fz_strlcpy(opts.upwd_utf8, wanted.userPassword.c_str(), sizeof opts.upwd_utf8);
                    fz_strlcpy(opts.opwd_utf8, wanted.ownerPassword.c_str(), sizeof opts.opwd_utf8);
                    int allowed = ~0;
                    if (!wanted.allowPrint)
                        allowed &= ~(PDF_PERM_PRINT | PDF_PERM_PRINT_HQ);
                    if (!wanted.allowCopy)
                        allowed &= ~PDF_PERM_COPY; // 読み上げは許可したままにする
                    if (!wanted.allowEdit)
                        allowed &= ~(PDF_PERM_MODIFY | PDF_PERM_ASSEMBLE);
                    if (!wanted.allowMarks)
                        allowed &= ~(PDF_PERM_ANNOTATE | PDF_PERM_FORM);
                    opts.permissions = allowed;
                }
                if (wanted.imageDpi > 0 || wanted.subsetFonts) {
                    opts.do_garbage = 3; // 同じ内容の部品を 1 つにまとめる
                    opts.do_use_objstms = !wanted.web; // Web 用では、このあと 1 つずつ並べ直す
                    opts.compression_effort = 100;
                }
                pdf_save_document(c, copy.m_doc, writtenName.c_str(), &opts);
            });
        }
        if (wanted.web) {
            linearize(m_context, plainFile, output);
            fs::remove(plainFile, ec);
        }
        fs::remove(raw, ec);
        const std::string password = wanted.security == SaveOptions::Security::Keep      ? m_password
                                   : wanted.security == SaveOptions::Security::Remove ? std::string()
                                   : !wanted.ownerPassword.empty()                     ? wanted.ownerPassword
                                                                                         : wanted.userPassword;
        Document check(m_context, output, password);
        if (check.pageCount() != pages)
            throw std::runtime_error("保存したファイルの検査に失敗しました（ページ数が違います）");
        if (wanted.web && check.wasRepaired())
            throw std::runtime_error("保存したファイルの検査に失敗しました（並びが正しくありません）");
        if (pages > 0)
            check.render(0, 18);
        if (wanted.web && pages > 1)
            check.render(pages - 1, 18);
    } catch (...) {
        fs::remove(raw, ec);
        fs::remove(plainFile, ec);
        throw;
    }
}

void Document::exportTo(const fs::path& path, const SaveOptions& options) const
{
    const fs::path temp = path.parent_path() / (".pagiseal-" + std::to_string(std::random_device{}()) + ".tmp");
    try {
        write(temp, path.parent_path(), options);
        flushToDisk(temp);
        replaceFile(temp, path);
    } catch (...) {
        std::error_code ec;
        fs::remove(temp, ec);
        throw;
    }
}

bool Document::isEncrypted() const
{
    bool encrypted = false;
    guard(ctx(), [&] { encrypted = m_doc->crypt != nullptr; });
    return encrypted;
}

void Document::writeCopy(const fs::path& path) const { write(path, path.parent_path()); }

void Document::saveAs(const fs::path& path) const
{

    // リンクの場合は、リンク自体ではなく実体を置き換える
    std::error_code ec;
    fs::path target = fs::weakly_canonical(path, ec);
    if (ec)
        target = path;

    std::random_device random;
    const std::string name = ".pagiseal-" + std::to_string(random()) + ".tmp";
    const fs::path temp = target.parent_path() / name;
    try {
        write(temp, target.parent_path());
        flushToDisk(temp);
        replaceFile(temp, target);
        return;
    } catch (...) {
        fs::remove(temp, ec);
        // 同じフォルダに新しいファイルを作れない場所（Flatpak のポータルなど）では、下の方法に切り替える
        if (!fs::exists(target, ec) || canCreateIn(target.parent_path()))
            throw;
    }
    // 作業用フォルダで作って検査し、元の控えを取ってから、中身だけを書き換える
    const fs::path work = fs::temp_directory_path();
    const fs::path made = work / name, backup = work / (name + ".bak");
    try {
        write(made, work);
        fs::copy_file(target, backup, fs::copy_options::overwrite_existing);
        try {
            overwrite(made, target);
        } catch (...) {
            overwrite(backup, target);
            throw;
        }
        fs::remove(made, ec);
        fs::remove(backup, ec);
    } catch (...) {
        fs::remove(made, ec);
        throw; // 控えが残っていれば、そのまま残す
    }
}

} // namespace pagiseal::pdf
