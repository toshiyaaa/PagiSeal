#include "core/pdf/Attachments.h"

#include "core/pdf/Guard.h"
#include "core/pdf/Pages.h"
#include "core/pdf/Redact.h"

#include <ctime>
#include <random>
#include <cstring>
#include <set>

namespace fs = std::filesystem;

namespace pagiseal::pdf {

namespace {

pdf_obj* embeddedTree(fz_context* c, pdf_document* doc)
{
    return pdf_dict_getl(c, pdf_trailer(c, doc), PDF_NAME(Root), PDF_NAME(Names), PDF_NAME(EmbeddedFiles), nullptr);
}

// 名前の木をたどり、index 番目（-1 なら数えるだけ）を返す
pdf_obj* findFile(fz_context* c, pdf_obj* node, int index, int* count, pdf_obj** parent, int* at, int depth)
{
    if (!node || depth > 20)
        return nullptr;
    pdf_obj* names = pdf_dict_get(c, node, PDF_NAME(Names));
    for (int i = 0; i + 1 < pdf_array_len(c, names); i += 2)
        if ((*count)++ == index) {
            *parent = names;
            *at = i;
            return pdf_array_get(c, names, i + 1);
        }
    pdf_obj* kids = pdf_dict_get(c, node, PDF_NAME(Kids));
    for (int i = 0; i < pdf_array_len(c, kids); ++i)
        if (pdf_obj* found = findFile(c, pdf_array_get(c, kids, i), index, count, parent, at, depth + 1))
            return found;
    return nullptr;
}

struct Found {
    pdf_obj* file = nullptr;
    pdf_obj* names = nullptr;
    int at = 0, count = 0;
};
Found find(const Document& document, int index)
{
    fz_context* c = document.ctx();
    Found f;
    guard(c, [&] { f.file = findFile(c, embeddedTree(c, document.pdf()), index, &f.count, &f.names, &f.at, 0); });
    return f;
}

std::string xml(const std::string& s)
{
    std::string out;
    for (const char ch : s)
        out += ch == '&' ? "&amp;" : ch == '<' ? "&lt;" : ch == '>' ? "&gt;" : std::string(static_cast<unsigned char>(ch) < 0x20 ? 0 : 1, ch);
    return out;
}

std::string isoTime(int64_t t)
{
    char s[32];
    const std::time_t time = std::time_t(t);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &time);
#else
    gmtime_r(&time, &tm);
#endif
    std::strftime(s, sizeof s, "%Y-%m-%dT%H:%M:%SZ", &tm);
    return s;
}

std::string metadata(const Properties& p, int64_t created, int64_t modified)
{
    std::string s = "<?xpacket begin=\"\xEF\xBB\xBF\" id=\"W5M0MpCehiHzreSzNTczkc9d\"?>\n<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
                    "<rdf:Description rdf:about=\"\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:xmp=\"http://ns.adobe.com/xap/1.0/\" xmlns:pdf=\"http://ns.adobe.com/pdf/1.3/\" "
                    "xmlns:pdfaid=\"http://www.aiim.org/pdfa/ns/id/\"><pdfaid:part>2</pdfaid:part><pdfaid:conformance>B</pdfaid:conformance>";
    if (!p.title.empty())
        s += "<dc:title><rdf:Alt><rdf:li xml:lang=\"x-default\">" + xml(p.title) + "</rdf:li></rdf:Alt></dc:title>";
    if (!p.author.empty())
        s += "<dc:creator><rdf:Seq><rdf:li>" + xml(p.author) + "</rdf:li></rdf:Seq></dc:creator>";
    if (!p.subject.empty())
        s += "<dc:description><rdf:Alt><rdf:li xml:lang=\"x-default\">" + xml(p.subject) + "</rdf:li></rdf:Alt></dc:description>";
    if (!p.keywords.empty())
        s += "<pdf:Keywords>" + xml(p.keywords) + "</pdf:Keywords>";
    if (!p.producer.empty())
        s += "<pdf:Producer>" + xml(p.producer) + "</pdf:Producer>";
    if (!p.creator.empty())
        s += "<xmp:CreatorTool>" + xml(p.creator) + "</xmp:CreatorTool>";
    if (created)
        s += "<xmp:CreateDate>" + isoTime(created) + "</xmp:CreateDate>";
    return s + "<xmp:ModifyDate>" + isoTime(modified) + "</xmp:ModifyDate></rdf:Description></rdf:RDF></x:xmpmeta>\n" + std::string(1024, ' ') + "\n<?xpacket end=\"w\"?>";
}

bool embedded(fz_context* c, pdf_obj* descriptor)
{
    return pdf_dict_get(c, descriptor, PDF_NAME(FontFile)) || pdf_dict_get(c, descriptor, PDF_NAME(FontFile2)) || pdf_dict_get(c, descriptor, PDF_NAME(FontFile3));
}

} // namespace

std::vector<Attachment> listAttachments(const Document& document)
{
    fz_context* c = document.ctx();
    std::vector<Attachment> all;
    const int count = find(document, -1).count;
    for (int i = 0; i < count; ++i) {
        const Found f = find(document, i);
        pdf_filespec_params p{};
        guard(c, [&] {
            if (pdf_is_embedded_file(c, f.file))
                pdf_get_filespec_params(c, f.file, &p);
        });
        if (p.filename)
            all.push_back({i, p.filename, p.mimetype ? p.mimetype : "", p.size, p.modified});
    }
    return all;
}

std::vector<unsigned char> attachmentData(const Document& document, int index)
{
    fz_context* c = document.ctx();
    const Found f = find(document, index);
    if (!f.file)
        throw PdfError(FZ_ERROR_ARGUMENT, "添付ファイルが見つかりません");
    BufferHandle data(c);
    guard(c, [&] { data.ref() = pdf_load_embedded_file_contents(c, f.file); });
    return {data->data, data->data + data->len};
}

void addAttachment(Document& document, const std::string& name, const std::string& type, const std::vector<unsigned char>& bytes)
{
    fz_context* c = document.ctx();
    for (const Attachment& a : listAttachments(document))
        if (a.name == name)
            throw PdfError(FZ_ERROR_ARGUMENT, "同じ名前の添付ファイルがあります: " + name);
    document.operation("Add attachment", [&] {
        BufferHandle data(c);
        ObjHandle file(c);
        guard(c, [&] {
            data.ref() = fz_new_buffer_from_copied_data(c, bytes.data(), bytes.size());
            const int64_t now = int64_t(std::time(nullptr));
            file.ref() = pdf_add_embedded_file(c, document.pdf(), name.c_str(), type.empty() ? nullptr : type.c_str(), data.get(), now, now, 1);
            pdf_obj* root = pdf_dict_get(c, pdf_trailer(c, document.pdf()), PDF_NAME(Root));
            pdf_obj* names = pdf_dict_get(c, root, PDF_NAME(Names));
            if (!names)
                names = pdf_dict_put_dict(c, root, PDF_NAME(Names), 1);
            pdf_obj* tree = pdf_dict_get(c, names, PDF_NAME(EmbeddedFiles));
            if (!tree)
                tree = pdf_dict_put_dict(c, names, PDF_NAME(EmbeddedFiles), 1);
            // 子に分かれた木には、新しい子として足す
            if (pdf_obj* kids = pdf_dict_get(c, tree, PDF_NAME(Kids))) {
                pdf_obj* kid = pdf_new_dict(c, document.pdf(), 2);
                pdf_array_push_drop(c, kids, pdf_add_object_drop(c, document.pdf(), kid));
                tree = pdf_array_get(c, kids, pdf_array_len(c, kids) - 1);
                pdf_obj* limits = pdf_dict_put_array(c, tree, PDF_NAME(Limits), 2);
                pdf_array_push_text_string(c, limits, name.c_str());
                pdf_array_push_text_string(c, limits, name.c_str());
            }
            pdf_obj* list = pdf_dict_get(c, tree, PDF_NAME(Names));
            if (!list)
                list = pdf_dict_put_array(c, tree, PDF_NAME(Names), 2);
            pdf_array_push_text_string(c, list, name.c_str());
            pdf_array_push(c, list, file.get());
        });
    });
}

void removeAttachment(Document& document, int index)
{
    fz_context* c = document.ctx();
    document.operation("Remove attachment", [&] {
        const Found f = find(document, index);
        if (!f.file)
            throw PdfError(FZ_ERROR_ARGUMENT, "添付ファイルが見つかりません");
        guard(c, [&] {
            pdf_array_delete(c, f.names, f.at + 1);
            pdf_array_delete(c, f.names, f.at);
        });
    });
}

std::vector<std::string> checkArchive(const Document& document)
{
    fz_context* c = document.ctx();
    pdf_document* doc = document.pdf();
    std::vector<std::string> problems;
    std::set<std::string> fonts;
    bool lzw = false, cmyk = false;
    int count = 0, parts = 0, intents = 0;
    guard(c, [&] { count = pdf_count_objects(c, doc); });
    for (int i = 1; i < count; ++i) {
        const char* font = nullptr;
        try {
            ObjHandle obj(c);
            guard(c, [&] {
                obj.ref() = pdf_load_object(c, doc, i);
                pdf_obj* o = obj.get();
                if (!pdf_is_dict(c, o))
                    return;
                pdf_obj* sub = pdf_dict_get(c, o, PDF_NAME(Subtype));
                if (pdf_name_eq(c, pdf_dict_get(c, o, PDF_NAME(Type)), PDF_NAME(Font)) && !pdf_name_eq(c, sub, PDF_NAME(Type0)) && !pdf_name_eq(c, sub, PDF_NAME(Type3))
                    && !embedded(c, pdf_dict_get(c, o, PDF_NAME(FontDescriptor))))
                    font = pdf_dict_get_name(c, o, PDF_NAME(BaseFont));
                pdf_obj* filter = pdf_dict_get(c, o, PDF_NAME(Filter));
                lzw = lzw || pdf_name_eq(c, filter, PDF_NAME(LZWDecode)) || pdf_name_eq(c, pdf_array_get(c, filter, 0), PDF_NAME(LZWDecode));
                cmyk = cmyk || pdf_name_eq(c, pdf_dict_get(c, o, PDF_NAME(ColorSpace)), PDF_NAME(DeviceCMYK));
            });
            if (font)
                fonts.insert(font);
        } catch (const PdfError&) {
            // 使われていない番号
        }
    }
    const char* outputName = "";
    bool encrypted = document.isEncrypted();
    const char* metadataText = nullptr;
    BufferHandle xmp(c);
    guard(c, [&] {
        pdf_obj* root = pdf_dict_get(c, pdf_trailer(c, doc), PDF_NAME(Root));
        pdf_obj* list = pdf_dict_get(c, root, PDF_NAME(OutputIntents));
        intents = pdf_array_len(c, list);
        outputName = pdf_dict_get_name(c, pdf_array_get(c, list, 0), PDF_NAME(S));
        if (pdf_obj* m = pdf_dict_get(c, root, PDF_NAME(Metadata))) {
            xmp.ref() = pdf_load_stream(c, m);
            metadataText = fz_string_from_buffer(c, xmp.get());
        }
        parts = metadataText && std::strstr(metadataText, "pdfaid");
    });
    if (!fonts.empty()) {
        std::string names;
        for (const std::string& f : fonts)
            names += (names.empty() ? "" : "、") + f;
        problems.push_back("フォントが埋め込まれていません（" + names + "）。ほかの PC で違う文字の形になることがあります");
    }
    if (encrypted)
        problems.push_back("パスワードで保護されています");
    if (lzw)
        problems.push_back("使えない圧縮方式（LZW）のデータがあります");
    if (cmyk)
        problems.push_back("印刷用の色（CMYK）の画像があります。色の基準が違うため、正しい形式と判定されないことがあります");
    if (!parts)
        problems.push_back("PDF/A であることを示す情報がありません");
    if (intents < 1 || std::string(outputName) != "GTS_PDFA1")
        problems.push_back("色の基準（出力インテント）がありません");
    const HiddenInfo hidden = findHidden(document);
    if (hidden.scripts)
        problems.push_back("スクリプトが入っています");
    if (hidden.attachments)
        problems.push_back("添付ファイルがあります");
    return problems;
}

std::vector<std::string> writeArchive(const Document& document, const fs::path& output)
{
    const fs::path temp = output.parent_path() / (".pagiseal-" + std::to_string(std::random_device{}()) + ".tmp");
    std::vector<std::string> problems;
    std::error_code ec;
    try {
        document.writeCopy(temp);
        {
            Document work(document.context(), temp, document.password());
            CleanOptions clean;
            clean.attachments = clean.scripts = true;
            removeHidden(work, clean);
            fz_context* c = work.ctx();
            pdf_document* doc = work.pdf();
            work.operation("PDF/A", [&] {
                // 印刷されない注釈は使えない
                for (int i = 0; i < work.pageCount(); ++i) {
                    PageHandle page(c);
                    guard(c, [&] {
                        page.ref() = pdf_load_page(c, doc, i);
                        pdf_annot* next = nullptr;
                        for (pdf_annot* a = pdf_first_annot(c, page.get()); a; a = next) {
                            next = pdf_next_annot(c, a);
                            pdf_obj* obj = pdf_annot_obj(c, a);
                            const int type = pdf_annot_type_from_string(c, pdf_dict_get_name(c, obj, PDF_NAME(Subtype)));
                            if (type == PDF_ANNOT_SOUND || type == PDF_ANNOT_MOVIE || type == PDF_ANNOT_SCREEN || type == PDF_ANNOT_3D || type == PDF_ANNOT_RICH_MEDIA || type == PDF_ANNOT_FILE_ATTACHMENT) {
                                pdf_delete_annot(c, page.get(), a);
                                continue;
                            }
                            const int flags = pdf_dict_get_int(c, obj, PDF_NAME(F));
                            pdf_dict_put_int(c, obj, PDF_NAME(F), (flags | PDF_ANNOT_IS_PRINT) & ~(PDF_ANNOT_IS_HIDDEN | PDF_ANNOT_IS_INVISIBLE | PDF_ANNOT_IS_NO_VIEW | PDF_ANNOT_IS_TOGGLE_NO_VIEW));
                        }
                        for (pdf_annot* w = pdf_first_widget(c, page.get()); w; w = pdf_next_widget(c, w)) {
                            pdf_obj* obj = pdf_annot_obj(c, w);
                            pdf_dict_put_int(c, obj, PDF_NAME(F), PDF_ANNOT_IS_PRINT);
                            pdf_dict_del(c, obj, PDF_NAME(A));
                        }
                    });
                }
                const int count = pdf_count_objects(c, doc);
                for (int i = 1; i < count; ++i) {
                    try {
                        guard(c, [&] {
                            pdf_obj* o = pdf_load_object(c, doc, i);
                            fz_try(c)
                                if (pdf_is_dict(c, o) && pdf_name_eq(c, pdf_dict_get(c, o, PDF_NAME(Subtype)), PDF_NAME(CIDFontType2)) && !pdf_dict_get(c, o, PDF_NAME(CIDToGIDMap)))
                                    pdf_dict_put(c, o, PDF_NAME(CIDToGIDMap), PDF_NAME(Identity));
                            fz_always(c) pdf_drop_obj(c, o);
                            fz_catch(c) fz_rethrow(c);
                        });
                    } catch (const PdfError&) {
                    }
                }
                const Properties p = properties(work);
                const int64_t now = int64_t(std::time(nullptr));
                int64_t created = 0;
                guard(c, [&] {
                    pdf_obj* info = pdf_dict_get(c, pdf_trailer(c, doc), PDF_NAME(Info));
                    if (!info)
                        return;
                    created = pdf_dict_get_date(c, info, PDF_NAME(CreationDate));
                    pdf_dict_put_date(c, info, PDF_NAME(ModDate), now);
                    if (created)
                        pdf_dict_put_date(c, info, PDF_NAME(CreationDate), created); // XMP と同じ世界標準時にする
                    pdf_dict_dels(c, info, "Trapped");
                });
                const std::string text = metadata(p, created, now);
                BufferHandle buffer(c);
                guard(c, [&] {
                    buffer.ref() = fz_new_buffer_from_copied_data(c, reinterpret_cast<const unsigned char*>(text.data()), text.size());
                    pdf_obj* root = pdf_dict_get(c, pdf_trailer(c, doc), PDF_NAME(Root));
                    pdf_obj* meta = pdf_add_stream(c, doc, buffer.get(), nullptr, 0);
                    pdf_dict_put(c, meta, PDF_NAME(Type), PDF_NAME(Metadata));
                    pdf_dict_put(c, meta, PDF_NAME(Subtype), PDF_NAME(XML));
                    pdf_dict_put_drop(c, root, PDF_NAME(Metadata), meta);
                    pdf_obj* intents = pdf_dict_put_array(c, root, PDF_NAME(OutputIntents), 1);
                    pdf_obj* intent = pdf_array_push_dict(c, intents, 4);
                    pdf_dict_put(c, intent, PDF_NAME(Type), PDF_NAME(OutputIntent));
                    pdf_dict_put_name(c, intent, PDF_NAME(S), "GTS_PDFA1");
                    pdf_dict_put_text_string(c, intent, PDF_NAME(OutputConditionIdentifier), "sRGB IEC61966-2.1");
                    pdf_obj* profile = pdf_add_stream(c, doc, fz_device_rgb(c)->u.icc.buffer, nullptr, 0);
                    pdf_dict_put_int(c, profile, PDF_NAME(N), 3);
                    pdf_dict_put_drop(c, intent, PDF_NAME(DestOutputProfile), profile);
                    if (pdf_obj* form = pdf_dict_get(c, root, PDF_NAME(AcroForm))) {
                        pdf_dict_dels(c, form, "NeedAppearances");
                        pdf_dict_dels(c, form, "XFA");
                    }
                });
            });
            SaveOptions options;
            options.security = SaveOptions::Security::Remove;
            work.exportTo(output, options);
        }
        fs::remove(temp, ec);
        problems = checkArchive(Document(document.context(), output));
    } catch (...) {
        fs::remove(temp, ec);
        throw;
    }
    return problems;
}

} // namespace pagiseal::pdf
