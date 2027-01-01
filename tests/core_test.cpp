#include "core/pdf/Attachments.h"
#include "core/pdf/Compare.h"
#include "core/pdf/Convert.h"
#include "core/pdf/Marks.h"
#include "core/pdf/Form.h"
#include "core/pdf/Guard.h"
#include "core/pdf/Images.h"
#include "core/pdf/HandReader.h"
#include "core/pdf/Ocr.h"
#include "core/pdf/Pages.h"
#include "core/pdf/Redact.h"
#include "core/pdf/Signature.h"
#include "core/pdf/TextEditor.h"
#include "core/pdf/TextSearch.h"

#include <algorithm>
#include <openssl/pem.h>
#include <openssl/pkcs12.h>
#include <openssl/ts.h>
#include <openssl/x509v3.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <fstream>
#include <iterator>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#endif

using namespace pagiseal::pdf;
namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(x)                                                                                     \
    do {                                                                                             \
        if (!(x)) {                                                                                  \
            std::printf("  失敗 %s:%d  %s\n", __FILE__, __LINE__, #x);                               \
            ++failures;                                                                              \
        }                                                                                            \
    } while (0)

static bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

static bool throws(const std::function<void()>& f)
{
    try {
        f();
    } catch (const std::exception& e) {
        std::printf("  （想定どおりのエラー: %s）\n", e.what());
        return true;
    }
    return false;
}

constexpr float kDpi = 144;

// area の外で、色が目立って変わった画素の数
static int changedOutside(const Image& a, const Image& b, const fz_rect& area)
{
    if (a.width != b.width || a.height != b.height)
        return -1;
    const float s = kDpi / 72;
    int count = 0;
    for (int y = 0; y < a.height; ++y)
        for (int x = 0; x < a.width; ++x) {
            if (x >= area.x0 * s - 1 && x <= area.x1 * s + 1 && y >= area.y0 * s - 1 && y <= area.y1 * s + 1)
                continue;
            const size_t i = (size_t(y) * a.width + x) * 3;
            for (int k = 0; k < 3; ++k)
                if (std::abs(a.rgb[i + k] - b.rgb[i + k]) > 8) {
                    ++count;
                    break;
                }
        }
    return count;
}

static const fs::path kGothic = fs::path(FONT_DIR) / "BIZUDGothic-Regular.ttf";

static void editAndCheck(Context& context, const char* file, int page, const char* find, const char* to,
                         const char* kept)
{
    std::printf("%s p%d: %s → %s\n", file, page + 1, find, to);
    const fs::path source = fs::path(SAMPLE_DIR) / file;
    const fs::path out = fs::temp_directory_path() / (std::string("pagiseal-test-") + file);
    Document doc(context, source);
    const int last = doc.pageCount() - 1;
    const Image before = doc.render(page, kDpi);
    const Image otherBefore = doc.render(last, kDpi);
    const auto r = replaceText(doc, page, find, to, {0, kGothic});
    const Image after = doc.render(page, kDpi);
    CHECK(after.rgb != before.rgb);
    CHECK(changedOutside(before, after, r.changedArea) == 0);
    CHECK(has(doc.pageText(page), to));
    CHECK(has(doc.pageText(page), kept));
    // 文字の順番が変わっていないこと
    std::string expected = doc.pageText(page), original;
    {
        Document untouched(context, source);
        original = untouched.pageText(page);
    }
    original.replace(original.find(find), std::string(find).size(), to);
    CHECK(expected == original);
    if (last != page)
        CHECK(doc.render(last, kDpi).rgb == otherBefore.rgb);

    doc.saveAs(out);
    {
        Document saved(context, out);
        CHECK(has(saved.pageText(page), to));
        CHECK(saved.render(page, kDpi).rgb == after.rgb);
    }
    std::printf("  移動 %.2f pt、代わりの文字「%s」、サイズ %ju → %ju バイト\n", double(r.shift),
                r.substituted.c_str(), uintmax_t(fs::file_size(source)), uintmax_t(fs::file_size(out)));
    fs::remove(out);

    CHECK(doc.canUndo());
    doc.undo();
    CHECK(doc.render(page, kDpi).rgb == before.rgb);
    CHECK(has(doc.pageText(page), find));
    CHECK(doc.canRedo());
    doc.redo();
    CHECK(doc.render(page, kDpi).rgb == after.rgb);
}

static std::u32string fold(const std::u32string& s) { return foldForSearch(s).text; }

static void testSearch(Context& context)
{
    std::puts("検索：全角・半角、大文字・小文字、空白の違いを無視する");
    CHECK(fold(U"ＰＤＦ　１２３") == U"pdf123");
    CHECK(fold(U"ｶﾞｷﾞﾊﾟﾎﾟ") == U"ガギパポ");
    CHECK(fold(U"が") == U"が");
    CHECK(fold(U"か\u3099") == U"が");
    CHECK(fold(U"\u2F00") == U"一"); // 部首用の文字
    CHECK(fold(U"①㈱ﬁ") == U"1(株)fi");
    CHECK(fold(U"契 約\n書") == U"契約書");
    const FoldedText text = foldForSearch(std::u32string(U"x ｶﾞス ガス"));
    const auto found = findText(text, foldForSearch(std::u32string(U"ガス")));
    CHECK(found.size() == 2 && found[0].first == 2 && found[0].last == 4 && found[1].first == 6 && found[1].last == 7);
    CHECK(findText(text, foldForSearch(std::u32string(U" "))).empty());

    Document doc(context, fs::path(SAMPLE_DIR) / "contract.pdf");
    const auto chars = doc.textChars(0);
    const auto hits = findText(foldForSearch(chars), foldForSearch(std::u32string(U"博多商事")));
    CHECK(hits.size() == 1);
    for (const TextMatch& m : hits)
        CHECK(chars[size_t(m.first)].code == U'博' && chars[size_t(m.last)].code == U'事');
}

static void testTiles(Context& context)
{
    std::puts("一部ずつ描いた画像が、全体を描いた画像と同じになる");
    for (const char* file : {"contract.pdf", "contract-rotated.pdf"}) {
        Document doc(context, fs::path(SAMPLE_DIR) / file);
        const Image whole = doc.render(0, kDpi);
        const auto size = doc.pageSizes().at(0);
        CHECK(std::abs(size.width * kDpi / 72 - whole.width) <= 1 && std::abs(size.height * kDpi / 72 - whole.height) <= 1);
        std::vector<unsigned char> part(300 * 3 * 200);
        CHECK(doc.renderArea(0, {kDpi / 72, 0, 400, 300, 300, 200}, part.data(), 900));
        int different = 0;
        for (int y = 0; y < 200; ++y)
            for (int x = 0; x < 900; ++x)
                different += std::abs(part[size_t(y) * 900 + x] - whole.rgb[(size_t(y + 300) * whole.width + 400) * 3 + x]) > 8;
        CHECK(different == 0);

        // 180 度回すと、反対側の角が同じ画素になる
        const int w = int(std::lround(size.width * 2)), h = int(std::lround(size.height * 2));
        std::vector<unsigned char> a(size_t(w) * h * 3), b(a.size());
        doc.renderArea(0, {2, 90, 0, 0, h, w}, b.data(), h * 3);
        doc.renderArea(0, {2, 0, 0, 0, w, h}, a.data(), w * 3);
        long inkA = 0, inkB = 0, matched = 0;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const bool p = a[(size_t(y) * w + x) * 3] < 128;
                const bool q = b[(size_t(x) * h + (h - 1 - y)) * 3] < 128;
                inkA += p;
                inkB += q;
                matched += p && q;
            }
        CHECK(inkA > 1000 && matched > inkA * 8 / 10 && matched > inkB * 8 / 10);

        Cancel cancel;
        cancel.request();
        CHECK(!doc.renderArea(0, {2, 0, 0, 0, 100, 100}, a.data(), 300, &cancel));
    }
}

// パスワード「0000」を付けた見本を作る
static void makeEncrypted(Context& context, const fs::path& out)
{
    Document doc(context, fs::path(SAMPLE_DIR) / "contract.pdf");
    const std::string name = toUtf8(out);
    fz_context* c = context.get();
    guard(c, [&] {
        pdf_write_options opts = pdf_default_write_options;
        opts.do_encrypt = PDF_ENCRYPT_AES_256;
        fz_strlcpy(opts.upwd_utf8, "0000", sizeof opts.upwd_utf8);
        fz_strlcpy(opts.opwd_utf8, "owner", sizeof opts.opwd_utf8);
        pdf_save_document(c, doc.pdf(), name.c_str(), &opts);
    });
}

static void testPassword(Context& context)
{
    std::puts("パスワード付きの PDF");
    const fs::path file = fs::path(SAMPLE_DIR) / "encrypted.pdf";
    if (!fs::exists(file))
        makeEncrypted(context, file);
    int refused = 0;
    for (const char* wrong : {"", "1111"})
        try {
            Document doc(context, file, wrong);
        } catch (const PasswordError&) {
            ++refused;
        }
    CHECK(refused == 2);
    const fs::path out = fs::temp_directory_path() / "pagiseal-test-encrypted.pdf";
    {
        Document doc(context, file, "0000");
        CHECK(has(doc.pageText(0), "博多商事"));
        replaceText(doc, 0, "博多商事", "天神商事", {0, kGothic});
        doc.saveAs(out);
    }
    CHECK(throws([&] { Document doc(context, out); })); // 保存しても、パスワードは外れない
    CHECK(has(Document(context, out, "0000").pageText(0), "天神商事"));
    fs::remove(out);
}

static void testJapaneseFont(Context& context)
{
    std::puts("埋め込まれていない日本語フォントの代わりに、BIZ UD フォントを使う");
    Document doc(context, fs::path(SAMPLE_DIR) / "not-embedded.pdf");
    StextHandle text(context.get());
    guard(context.get(), [&] { text.ref() = fz_new_stext_page_from_page_number(context.get(), &doc.pdf()->super, 0, nullptr); });
    int checked = 0;
    for (fz_stext_block* b = text->first_block; b; b = b->next)
        for (fz_stext_line* l = b->type == FZ_STEXT_BLOCK_TEXT ? b->u.t.first_line : nullptr; l; l = l->next)
            if (l->first_char && l->first_char->c > 0x3000) {
                int gid = 0;
                guard(context.get(), [&] { gid = fz_encode_character(context.get(), l->first_char->font, l->first_char->c); });
                CHECK(gid > 0);
                ++checked;
            }
    CHECK(checked > 0);
}

static Mark square(float x, float y, float angle)
{
    Mark mark;
    mark.type = MarkType::Stamp;
    mark.center = {x, y};
    mark.angle = angle;
    // 左半分が赤、右半分が青
    mark.look = {60, 30, "/G0 gs 1 0 0 rg 0 0 30 30 re f 0 0 1 rg 30 0 30 30 re f", 1, false, {}};
    mark.contents = "受領 2026.12.13";
    mark.data = "{\"a\":1}";
    return mark;
}

static void testMarks(Context& context)
{
    std::puts("注釈：追加・移動・変更・削除・焼き付け");
    for (const char* file : {"contract.pdf", "contract-rotated.pdf"}) {
        Document doc(context, fs::path(SAMPLE_DIR) / file);
        const Image before = doc.render(0, 72);
        const auto color = [](const Image& i, int x, int y) {
            const unsigned char* p = &i.rgb[(size_t(y) * i.width + x) * 3];
            return p[0] > 200 && p[2] < 60 ? 'R' : p[2] > 200 && p[0] < 60 ? 'B' : '-';
        };
        const int id = addMark(doc, 0, square(200, 300, 0));
        CHECK(id > 0);
        Image image = doc.render(0, 72);
        // ページが回っていても、画面で見た向きのまま置かれる
        CHECK(color(image, 180, 300) == 'R' && color(image, 220, 300) == 'B' && color(image, 200, 320) == '-');
        updateMark(doc, 0, id, square(200, 300, 90));
        image = doc.render(0, 72);
        CHECK(color(image, 200, 280) == 'R' && color(image, 200, 320) == 'B' && color(image, 180, 300) == '-');
        moveMark(doc, 0, id, 50, 100);
        image = doc.render(0, 72);
        CHECK(color(image, 250, 380) == 'R' && color(image, 250, 420) == 'B' && color(image, 200, 280) == '-');
        auto marks = listMarks(doc, 0);
        CHECK(marks.size() == 1 && marks[0].id == id && marks[0].type == MarkType::Stamp);
        CHECK(!marks.empty() && marks[0].contents == "受領 2026.12.13" && marks[0].data == "{\"a\":1}");
        CHECK(!marks.empty() && std::abs(marks[0].area.x0 - 235) < 1 && std::abs(marks[0].area.y1 - 430) < 1);
        CHECK(doc.historyPosition() == 3);

        // 保存して開き直しても同じ
        const fs::path out = fs::temp_directory_path() / "pagiseal-test-marks.pdf";
        doc.saveAs(out);
        {
            Document again(context, out);
            CHECK(again.render(0, 72).rgb == image.rgb);
            CHECK(listMarks(again, 0).size() == 1);
            flattenMarks(again, -1);
            CHECK(listMarks(again, 0).empty());
            const Image flat = again.render(0, 72);
            CHECK(color(flat, 250, 380) == 'R' && color(flat, 250, 420) == 'B');
            CHECK(again.pageText(0) == doc.pageText(0));
            again.saveAs(out);
            CHECK(color(Document(context, out).render(0, 72), 250, 380) == 'R');
            again.undo();
            CHECK(listMarks(again, 0).size() == 1);
        }
        fs::remove(out);

        deleteMark(doc, 0, id);
        CHECK(listMarks(doc, 0).empty());
        CHECK(doc.render(0, 72).rgb == before.rgb);
        doc.undo();
        CHECK(doc.render(0, 72).rgb == image.rgb);
        doc.undo();
        doc.undo();
        doc.undo();
        CHECK(doc.render(0, 72).rgb == before.rgb && doc.historyPosition() == 0);
        doc.redo();
        CHECK(color(doc.render(0, 72), 180, 300) == 'R');
        CHECK(throws([&] { moveMark(doc, 0, 99999, 1, 1); }));
    }
}

static std::vector<float> widths(const Document& doc)
{
    std::vector<float> list;
    for (const PageSize& s : doc.pageSizes())
        list.push_back(s.width);
    return list;
}

static void testPages(Context& context)
{
    std::puts("ページ：並べ替え・削除・複製・回転・挿入・結合・分割・しおり");
    using W = std::vector<float>;
    const fs::path sample = fs::path(SAMPLE_DIR) / "contract.pdf";
    const fs::path out = fs::temp_directory_path() / "pagiseal-test-pages.pdf";
    Document doc(context, sample);
    const std::string first = doc.pageText(0), second = doc.pageText(1);
    const Image firstImage = doc.render(0, 50);
    for (int i = 0; i < 4; ++i)
        insertBlankPage(doc, 2 + i, {float(100 + i), 200});
    CHECK(doc.pageCount() == 6);
    addMark(doc, 1, square(100, 100, 0));
    setOutline(doc, {{"表紙", 0, 0, 0, true, {}}, {"二", 1, 1, 50, false, {}}, {"空", 0, 2, 0, false, {}}, {"外", 0, -1, 0, false, "https://example.com/"}});
    auto outline = doc.outline();
    CHECK(outline.size() == 4 && outline[1].level == 1 && outline[1].page == 1 && std::abs(outline[1].y - 50) < 1);
    CHECK(outline.size() == 4 && outline[0].open && outline[3].uri == "https://example.com/" && outline[3].page == -1);

    const int before = doc.historyPosition();
    arrangePages(doc, {5, 1, 0, 1, 2}); // 並べ替え・複製・削除（3 と 4）
    CHECK(doc.historyPosition() == before + 1);
    CHECK(doc.pageCount() == 5 && widths(doc)[0] == 103 && widths(doc)[4] == 100);
    CHECK(doc.pageText(1) == second && doc.pageText(2) == first && doc.pageText(3) == second);
    CHECK(doc.render(2, 50).rgb == firstImage.rgb);
    CHECK(listMarks(doc, 1).size() == 1 && listMarks(doc, 3).size() == 1 && listMarks(doc, 1)[0].id != listMarks(doc, 3)[0].id);
    outline = doc.outline();
    CHECK(outline.size() == 4 && outline[0].page == 2 && outline[1].page == 1 && outline[2].page == 4);
    doc.saveAs(out);
    {
        Document again(context, out);
        CHECK(again.pageCount() == 5 && again.pageText(2) == first && again.outline().size() == 4);
    }
    doc.undo();
    CHECK(doc.pageCount() == 6 && doc.pageText(0) == first && widths(doc)[5] == 103);
    doc.redo();
    CHECK(doc.pageCount() == 5 && doc.pageText(2) == first);

    // 消したページの内容は、しおりから参照があってもファイルに残らない
    {
        Document secret(context, sample);
        const auto plainSize = [&] {
            secret.saveAs(out);
            return fs::file_size(out);
        };
        const auto full = plainSize();
        setOutline(secret, {{"一", 0, 0, 0, false, {}}, {"二", 0, 1, 0, false, {}}});
        deletePages(secret, {0});
        CHECK(secret.outline().size() == 1 && secret.outline()[0].page == 0);
        CHECK(plainSize() < full);
        Document again(context, out);
        CHECK(again.pageCount() == 1 && again.pageText(0) == second);
        CHECK(throws([&] { deletePages(secret, {0}); }));
        CHECK(throws([&] { arrangePages(secret, {7}); }));
    }

    // 回転とトリミング。回したページでも、見た目の向きで切り取る
    {
        Document page(context, sample);
        const PageSize a4 = page.pageSizes()[0];
        rotatePages(page, {0}, 90);
        CHECK(std::abs(page.pageSizes()[0].width - a4.height) < 1);
        cropPages(page, {0}, {50, 20, 30, 10});
        const PageSize cut = page.pageSizes()[0];
        CHECK(std::abs(cut.width - (a4.height - 80)) < 1 && std::abs(cut.height - (a4.width - 30)) < 1);
        CHECK(throws([&] { cropPages(page, {0}, {500, 0, 500, 0}); }));
        uncropPages(page, {0});
        rotatePages(page, {0}, -90);
        CHECK(page.render(0, 50).rgb == firstImage.rgb);
    }

    // 結合：注釈・リンク・しおりがつながり、元の文書は見た目が変わらない
    {
        Document target(context, sample), source(context, sample);
        addMark(source, 1, square(100, 200, 0));
        setOutline(source, {{"章", 0, 1, 10, false, {}}});
        setOutline(target, {{"元", 0, 0, 0, false, {}}, {"後", 0, 1, 0, false, {}}});
        const Image marked = source.render(1, 50);
        insertPages(target, 1, source, {1, 0}, "追加した資料");
        CHECK(target.pageCount() == 4 && target.pageText(1) == second && target.pageText(2) == first && target.pageText(3) == second);
        CHECK(target.render(1, 50).rgb == marked.rgb && listMarks(target, 1).size() == 1);
        const auto o = target.outline();
        CHECK(o.size() == 4 && o[1].title == "追加した資料" && o[1].page == 1 && o[2].level == 1 && o[2].page == 1 && o[3].page == 3);
        target.saveAs(out);
        CHECK(Document(context, out).render(1, 50).rgb == marked.rgb);
        target.undo();
        CHECK(target.pageCount() == 2 && target.outline().size() == 2);
    }

    // 分割と、保護・圧縮した書き出し
    {
        const Document source(context, sample);
        const fs::path a = fs::temp_directory_path() / "pagiseal-test-a.pdf", b = fs::temp_directory_path() / "pagiseal-test-b.pdf";
        splitDocument(source, {{0}, {1, 0}}, {a, b}, [](int) { return true; });
        CHECK(Document(context, a).pageCount() == 1 && Document(context, b).pageCount() == 2);
        CHECK(Document(context, b).pageText(0) == second);
        SaveOptions lock;
        lock.security = SaveOptions::Security::Protect;
        lock.userPassword = "ひらく";
        lock.ownerPassword = "owner";
        lock.allowCopy = false;
        source.exportTo(a, lock);
        CHECK(throws([&] { Document closed(context, a); }));
        {
            const Document opened(context, a, "ひらく");
            CHECK(opened.isEncrypted() && opened.pageText(0) == first);
            SaveOptions open;
            open.security = SaveOptions::Security::Remove;
            opened.exportTo(b, open);
            CHECK(!Document(context, b).isEncrypted());
        }
        SaveOptions small;
        small.imageDpi = 100;
        small.imageQuality = 60;
        small.subsetFonts = true;
        source.exportTo(b, small);
        CHECK(Document(context, b).pageText(0) == first && fs::file_size(b) <= fs::file_size(sample));
        // 高圧縮。文字は変わらない
        small.strong = true;
        small.imageDpi = 96;
        small.imageQuality = 45;
        source.exportTo(b, small);
        CHECK(Document(context, b).pageText(0) == first);
        // Web 用の最適化。先頭に印があり、直さずに開け、中身は変わらない
        for (const char* name : {"contract.pdf", "vertical.pdf", "contract-gothic.pdf", "contract-rotated.pdf"}) {
            const Document original(context, fs::path(SAMPLE_DIR) / name);
            for (const bool both : {false, true}) {
                SaveOptions web;
                web.web = true;
                if (both) {
                    web = small;
                    web.web = true;
                }
                const fs::path to = (std::getenv("PAGISEAL_SHOTS") ? fs::path(std::getenv("PAGISEAL_SHOTS")) : fs::temp_directory_path()) / (std::string("web-") + (both ? "small-" : "") + name);
                original.exportTo(to, web);
                const Document made(context, to);
                CHECK(!made.wasRepaired() && made.pageCount() == original.pageCount());
                std::ifstream in(to, std::ios::binary);
                std::string head(1024, ' ');
                in.read(head.data(), 1024);
                CHECK(head.find("/Linearized 1/L " + std::to_string(fs::file_size(to)) + "/") != std::string::npos);
                for (int p = 0; p < made.pageCount(); ++p) {
                    CHECK(made.pageText(p) == original.pageText(p));
                    if (!both)
                        CHECK(made.render(p, 50).rgb == original.render(p, 50).rgb);
                }
            }
        }
        {
            SaveOptions web;
            web.web = true;
            lock.web = true;
            CHECK(throws([&] { source.exportTo(b, lock); }));
            CHECK(throws([&] { Document(context, a, "ひらく").exportTo(b, web); }));
        }
        fs::remove(a);
        fs::remove(b);
    }

    // 透かし：紙面の下と上
    {
        Document page(context, sample);
        Mark mark = square(200, 300, 0);
        drawOnPage(page, 0, mark, true);
        CHECK(listMarks(page, 0).empty() && page.pageText(0) == first);
        const Image image = page.render(0, 72);
        CHECK(image.rgb[(size_t(300) * image.width + 180) * 3] > 200 && image.rgb[(size_t(300) * image.width + 180) * 3 + 1] < 60);
        Properties p = properties(page);
        p.title = "題名";
        setProperties(page, p);
        page.saveAs(out);
        CHECK(properties(Document(context, out)).title == "題名");
    }
    // 画像のページ
    {
        Document page(context, sample);
        page.renderToPng(0, 72, out);
        std::ifstream in(out, std::ios::binary);
        const std::vector<unsigned char> png((std::istreambuf_iterator<char>(in)), {});
        in.close();
        insertImagePage(page, 2, png, {595, 842});
        insertImagePage(page, 3, png, {});
        CHECK(page.pageCount() == 4 && std::abs(page.pageSizes()[2].width - 595) < 1);
        const Image image = page.render(2, 72);
        size_t dark = 0;
        for (size_t i = 0; i < image.rgb.size(); i += 3)
            dark += image.rgb[i] < 100;
        CHECK(dark > 500);
    }
    fs::remove(out);
}

// ファイルの中のすべてのストリーム（圧縮を解いたもの）
static std::vector<std::string> allStreams(const Document& doc)
{
    fz_context* c = doc.ctx();
    std::vector<std::string> streams;
    int count = 0;
    guard(c, [&] { count = pdf_count_objects(c, doc.pdf()); });
    for (int i = 1; i < count; ++i) {
        BufferHandle data(c);
        try {
            guard(c, [&] {
                if (pdf_obj_num_is_stream(c, doc.pdf(), i))
                    data.ref() = pdf_load_stream_number(c, doc.pdf(), i);
            });
        } catch (const PdfError&) {
        }
        if (data)
            streams.emplace_back(reinterpret_cast<const char*>(data->data), data->len);
    }
    return streams;
}

static void testRedaction(Context& context)
{
    std::puts("墨消し：範囲の文字をデータごと消す");
    for (const char* file : {"contract.pdf", "contract-rotated.pdf"}) {
        Document doc(context, fs::path(SAMPLE_DIR) / file);
        const auto chars = doc.textChars(0);
        std::vector<fz_rect> area;
        fz_rect r = fz_empty_rect;
        // 「福岡株式会社」を消す
        const std::u32string word = U"福岡株式会社";
        for (size_t i = 0; i + word.size() < chars.size() && area.empty(); ++i) {
            bool same = true;
            for (size_t k = 0; k < word.size(); ++k)
                same = same && chars[i + k].code == word[k];
            if (same) {
                for (size_t k = 0; k < word.size(); ++k)
                    r = fz_union_rect(r, fz_rect_from_quad(chars[i + k].quad));
                area.push_back(fz_expand_rect(r, -0.5f));
            }
        }
        CHECK(area.size() == 1);
        Mark note;
        note.type = MarkType::Stamp;
        note.center = {r.x1, r.y0};
        note.look = {40, 40, "1 0 0 rg 0 0 40 40 re f", 1, false, {}};
        note.contents = "重なる印";
        addMark(doc, 0, note);
        const Image before = doc.render(0, 72);
        markForRedaction(doc, 0, area);
        CHECK(countRedactions(doc) == 1);
        CHECK(doc.pageText(0).find("福岡株式会社") != std::string::npos); // 印だけでは消えない
        applyRedactions(doc, {});
        CHECK(countRedactions(doc) == 0 && listMarks(doc, 0).empty());
        CHECK(doc.pageText(0).find("福岡") == std::string::npos);
        CHECK(doc.pageText(0).find("（以下「甲」") != std::string::npos);
        const Image after = doc.render(0, 72);
        const size_t at = (size_t(r.y0 + 4) * after.width + size_t(r.x0 + 10)) * 3;
        CHECK(after.rgb[at] < 40 && after.rgb[at + 1] < 40);

        const auto old = allStreams(Document(context, fs::path(SAMPLE_DIR) / file));
        const fs::path out = fs::temp_directory_path() / "pagiseal-test-redact.pdf";
        doc.saveAs(out);
        {
            const Document again(context, out);
            CHECK(again.pageText(0).find("福岡") == std::string::npos);
            // 元のページの命令が、使われないまま残っていない
            for (const std::string& s : allStreams(again))
                for (const std::string& o : old)
                    CHECK(!(s == o && s.find("BT") != std::string::npos && s.find("Tf") != std::string::npos && s.size() > 600));
        }
        fs::remove(out);
        doc.undo();
        doc.undo();
        CHECK(doc.render(0, 72).rgb == before.rgb);
    }
    Document doc(context, fs::path(SAMPLE_DIR) / "contract.pdf");
    CHECK(findHidden(doc).properties);
    CleanOptions all{true, true, true, true, true, true};
    removeHidden(doc, all);
    const HiddenInfo rest = findHidden(doc);
    CHECK(!rest.properties && !rest.outline && rest.marks == 0 && !rest.scripts && rest.hiddenTextPages == 0);
    CHECK(doc.pageText(0).find("業務委託契約書") != std::string::npos);
}

static void testForm(Context& context)
{
    std::puts("フォーム：作成・入力・計算・保存");
    for (const char* file : {"contract.pdf", "contract-rotated.pdf"}) {
        Document doc(context, fs::path(SAMPLE_DIR) / file);
        const FieldPainter painter = [](const Field& f) {
            Appearance a;
            a.width = f.area.x1 - f.area.x0;
            a.height = f.area.y1 - f.area.y0;
            if (!f.value.empty() && f.value != "Off" && (f.type == FieldType::Text || f.checked))
                a.content = "0 0 1 rg 0 0 10 10 re f";
            return a;
        };
        const auto make = [&](const char* name, FieldType type, float x, float y) {
            Field f;
            f.name = name;
            f.type = type;
            f.area = {x, y, x + (type == FieldType::Text || type == FieldType::Combo ? 120.f : 14.f), y + 18};
            if (type == FieldType::Combo)
                f.options = {{"a", "東京"}, {"b", "福岡"}};
            f.calculate = std::string(name) == "合計" ? "AFSimple_Calculate(\"SUM\", new Array(\"単価\", \"送料\"));" : "";
            return addField(doc, 0, f, painter);
        };
        const int name = make("氏名", FieldType::Text, 100, 400), price = make("単価", FieldType::Text, 100, 430);
        const int ship = make("送料", FieldType::Text, 100, 460);
        make("合計", FieldType::Text, 100, 490);
        const int agree = make("同意", FieldType::Check, 300, 400);
        const int first = make("区分", FieldType::Radio, 300, 430), second = make("区分", FieldType::Radio, 340, 430);
        const int city = make("都市", FieldType::Combo, 300, 460);
        make("氏名", FieldType::Text, 100, 520); // 同じ名前は、別の名前にする
        const auto field = [&](const Document& d, const std::string& n, int id = 0) {
            for (const Field& f : listFields(d, 0))
                if (f.name == n && (id == 0 || f.id == id))
                    return f;
            CHECK(!"欄がない");
            return Field{};
        };
        CHECK(listFields(doc, 0).size() == 9 && field(doc, "氏名_2").id > 0);
        CHECK(std::fabs(field(doc, "氏名").area.x0 - 100) < 1 && std::fabs(field(doc, "氏名").area.y1 - 418) < 1);
        CHECK(setFieldValue(doc, 0, name, "井上 太郎", painter));
        CHECK(setFieldValue(doc, 0, price, "1200", painter) && setFieldValue(doc, 0, ship, "300", painter));
        CHECK(field(doc, "氏名").value == "井上 太郎");
        CHECK(field(doc, "合計").value == "1500");
        toggleField(doc, 0, agree);
        CHECK(field(doc, "同意").checked);
        toggleField(doc, 0, first);
        toggleField(doc, 0, second);
        CHECK(!field(doc, "区分", first).checked && field(doc, "区分", second).checked);
        CHECK(setFieldValue(doc, 0, city, "b", painter));
        CHECK(field(doc, "都市").value == "b" || field(doc, "都市").value == "福岡");
        const Image image = doc.render(0, 72);
        const auto blue = [&](const Image& i, int x, int y) {
            const unsigned char* p = &i.rgb[(size_t(y) * i.width + x) * 3];
            return p[2] > 200 && p[0] < 60;
        };
        CHECK(blue(image, 105, 413)); // 日本語の値は、渡した見た目で描かれる
        CHECK(blue(image, 345, 443) && !blue(image, 305, 443));

        const fs::path out = fs::temp_directory_path() / "pagiseal-test-form.pdf";
        doc.saveAs(out);
        {
            Document again(context, out);
            CHECK(listFields(again, 0).size() == 9 && field(again, "氏名").value == "井上 太郎" && field(again, "同意").checked);
            CHECK(again.render(0, 72).rgb == image.rgb);
            CHECK(fillForm(again, {{"氏名", "山田"}, {"単価", "10"}, {"区分", "1"}, {"ない欄", "x"}}, painter) == 3);
            CHECK(field(again, "氏名").value == "山田" && field(again, "合計").value == "310" && field(again, "区分", 0).checked);
            resetForm(again);
            CHECK(field(again, "氏名").value.empty());
            flattenWidgets(again, 0);
            CHECK(listFields(again, 0).empty());
        }
        fs::remove(out);
        Field changed = field(doc, "氏名");
        changed.name = "代表者";
        changed.required = true;
        changed.area.x0 += 20;
        updateField(doc, 0, changed, painter);
        CHECK(field(doc, "代表者").required && field(doc, "代表者").value == "井上 太郎" && std::fabs(field(doc, "代表者").area.x0 - 120) < 1);
        deleteField(doc, 0, price);
        CHECK(listFields(doc, 0).size() == 8);
        doc.undo();
        doc.undo();
        CHECK(listFields(doc, 0).size() == 9 && field(doc, "氏名").value == "井上 太郎");
    }
    // 記入欄の候補
    Document doc(context, fs::path(SAMPLE_DIR) / "contract.pdf");
    Mark frame;
    frame.type = MarkType::Stamp;
    frame.center = {300, 500};
    frame.look = {200, 60, "1 w 1 1 198 58 re S 100 1 m 100 59 l S", 1, false, {}};
    drawOnPage(doc, 0, frame, false);
    Mark line = frame;
    line.center = {200, 650};
    line.look = {120, 4, "1 w 0 2 m 120 2 l S", 1, false, {}};
    drawOnPage(doc, 0, line, false);
    const auto places = findFieldPlaces(doc, 0);
    CHECK(places.size() == 3);
    CHECK(places.size() == 3 && places[0].area.x1 < places[1].area.x0 && places[2].area.y1 > 640);
}

static std::vector<unsigned char> solidPng(Context& context, int w, int h, unsigned char r, unsigned char g, unsigned char b)
{
    fz_context* c = context.get();
    PixmapHandle pix(c);
    BufferHandle out(c);
    guard(c, [&] {
        pix.ref() = fz_new_pixmap(c, fz_device_rgb(c), w, h, nullptr, 0);
        for (int i = 0; i < w * h; ++i) {
            pix->samples[i * 3] = r;
            pix->samples[i * 3 + 1] = g;
            pix->samples[i * 3 + 2] = b;
        }
        out.ref() = fz_new_buffer_from_pixmap_as_png(c, pix.get(), fz_default_color_params);
    });
    return {out->data, out->data + out->len};
}

static void testContent(Context& context)
{
    std::puts("本文：段落・書式・文字の追加・画像");
    const fs::path gothic = fs::path(FONT_DIR) / "BIZUDGothic-Regular.ttf";
    for (const char* file : {"contract.pdf", "contract-rotated.pdf"}) {
        Document doc(context, fs::path(SAMPLE_DIR) / file);
        const Image original = doc.render(0, 72);
        auto lines = listLines(doc, 0);
        int at = -1;
        for (size_t i = 0; i < lines.size() && at < 0; ++i)
            if (lines[i].text.find("福岡株式会社") != std::string::npos)
                at = int(i);
        CHECK(at >= 0 && lines[size_t(at)].size > 8 && lines[size_t(at)].serif);
        // 段落を長い文章に書き換えると、元の幅で折り返す
        TextEditOptions o;
        o.line = at;
        o.paragraph = true;
        o.fallbackFont = gothic;
        std::string text;
        for (int i = 0; i < 6; ++i)
            text += "甲は、乙に対して次の業務を委託し、乙はこれを受託する。";
        const float right = lines[size_t(at)].area.x1, left = lines[size_t(at)].area.x0;
        replaceText(doc, 0, {}, text, o);
        lines = listLines(doc, 0);
        int count = 0;
        std::string joined;
        for (const TextLine& l : lines)
            if (l.text.find("甲") != std::string::npos || l.text.find("乙") != std::string::npos || l.text.find("受託") != std::string::npos) {
                ++count;
                joined += l.text;
                CHECK(std::string(file) != "contract.pdf" || (l.area.x1 <= right + 3 && l.area.x0 >= left - 3));
                CHECK(l.text.rfind("、", 0) != 0 && l.text.rfind("。", 0) != 0); // 行の先頭に句読点が来ない
            }
        CHECK(count >= 3 && joined == text);
        CHECK(doc.pageText(0).find("福岡株式会社") == std::string::npos && doc.pageText(0).find("延長ケーブル") != std::string::npos);
        doc.undo();
        CHECK(doc.render(0, 72).rgb == original.rgb);

        // 元に戻したあとで同じ書体を使っても、文字が欠けない
        TextEditOptions again;
        again.line = at;
        again.fallbackFont = gothic;
        for (const char* word : {"髙島屋", "薔薇", "髙島屋"}) {
            replaceText(doc, 0, "福岡株式会社", word, again);
            CHECK(doc.pageText(0).find(word) != std::string::npos);
            doc.undo();
        }

        // 書式：色と大きさと書体
        TextEditOptions style;
        style.line = at;
        style.color = 0xFF0000;
        style.size = 8;
        style.font = gothic;
        const std::string whole = listLines(doc, 0)[size_t(at)].text;
        replaceText(doc, 0, whole, whole, style);
        const TextLine changed = listLines(doc, 0)[size_t(at)];
        CHECK(changed.text == whole && changed.color == 0xFF0000 && std::fabs(changed.size - 8) < 0.1f && !changed.serif);
        doc.undo();

        // 段落の字間・行間・そろえ方
        if (std::string(file) == "contract.pdf") {
            TextEditOptions plain;
            plain.line = at;
            plain.paragraph = true;
            plain.fallbackFont = gothic;
            const std::string passage = "甲は、乙に対して次の業務を委託し、乙はこれを受託する。甲は、乙に対して次の業務を委託し、乙はこれを受託する。以上";
            using Align = TextEditOptions::Align;
            for (const Align align : {Align::Left, Align::Center, Align::Right}) {
                TextEditOptions o2 = plain;
                o2.align = align;
                o2.pitch = 2;
                o2.spacing = 1.f;
                replaceText(doc, 0, {}, passage, o2);
                std::vector<TextLine> made;
                std::string all;
                for (const TextLine& l : listLines(doc, 0))
                    if (passage.find(l.text) != std::string::npos && l.text.size() > 3) {
                        made.push_back(l);
                        all += l.text;
                    }
                CHECK(made.size() >= 2 && all == passage);
                const TextLine &first = made.front(), &end = made.back();
                CHECK(std::fabs(first.spacing - 1) < 0.15f);
                CHECK(std::fabs(made[1].area.y1 - first.area.y1 - 2 * first.size) < 0.3f);
                CHECK(end.area.x1 - end.area.x0 < first.area.x1 - first.area.x0 - 5);
                const float l0 = end.area.x0 - left, r0 = right - end.area.x1;
                CHECK(align == Align::Left ? std::fabs(l0) < 2 : align == Align::Right ? std::fabs(r0) < 3 : std::fabs(l0 - r0) < 4);
                doc.undo();
            }
        }

        // 縦書きは、上から下へ 1 行として選べる
        addText(doc, {{0, {{"縦書きの文章", {400, 500}, 14, 0, 0, 0, true}}}}, gothic, false);
        {
            std::u32string vertical;
            float below = 0;
            for (const TextChar& t : doc.textChars(0)) {
                const fz_rect q = fz_rect_from_quad(t.quad);
                if (q.x0 < 380 || q.x1 > 420 || q.y0 < 495)
                    continue;
                CHECK(q.y0 > below - 1);
                below = q.y0;
                vertical.push_back(t.code);
                CHECK(t.lineEnd == (vertical.size() == 6));
            }
            CHECK(vertical == U"縦書きの文章");
        }
        doc.undo();

        // 文字の追加（見える文字と、見えない文字）
        addText(doc, {{0, {{"追加した文字 ABC", {100, 600}, 14, 0, 0, 0x0000FF, false}}}}, gothic, false);
        CHECK(doc.pageText(0).find("追加した文字 ABC") != std::string::npos);
        CHECK(doc.render(0, 72).rgb != original.rgb);
        bool right2 = false;
        for (const TextLine& l : listLines(doc, 0))
            right2 = right2 || (l.text == "追加した文字 ABC" && std::fabs(l.area.x0 - 100) < 2 && l.area.y0 < 600 && l.area.y1 > 598);
        CHECK(right2);
        doc.undo();
        addText(doc, {{0, {{"見えない文字", {100, 600}, 14, 200, 0, 0, false}, {"縦の文字", {400, 500}, 14, 80, 0, 0, true}}}}, gothic, true);
        CHECK(doc.render(0, 72).rgb == original.rgb);
        CHECK(doc.pageText(0).find("見えない文字") != std::string::npos);
        doc.undo();

        // 画像
        CHECK(listImages(doc, 0).empty());
        addImage(doc, 0, solidPng(context, 40, 20, 255, 0, 0), fz_make_matrix(80, 0, 0, 40, 100, 400));
        auto images = listImages(doc, 0);
        CHECK(images.size() == 1 && images[0].width == 40 && std::fabs(images[0].area.x0 - 100) < 1 && std::fabs(images[0].area.y1 - 440) < 1);
        const auto color = [&](int x, int y) {
            const Image i = doc.render(0, 72);
            const unsigned char* p = &i.rgb[(size_t(y) * i.width + x) * 3];
            return p[0] > 200 && p[2] < 60 ? 'R' : p[2] > 200 && p[0] < 60 ? 'B' : '-';
        };
        CHECK(color(140, 420) == 'R');
        ImageChange move;
        move.matrix = fz_make_matrix(40, 0, 0, 40, 300, 500);
        changeImage(doc, 0, 0, move);
        CHECK(color(140, 420) == '-' && color(320, 520) == 'R' && listImages(doc, 0).size() == 1);
        ImageChange replace;
        replace.replacement = solidPng(context, 10, 10, 0, 0, 255);
        changeImage(doc, 0, 0, replace);
        CHECK(color(320, 520) == 'B');
        std::string extension;
        CHECK(exportImage(doc, 0, 0, &extension).size() > 50 && extension == ".png");
        ImageChange gone;
        gone.remove = true;
        changeImage(doc, 0, 0, gone);
        CHECK(color(320, 520) == '-' && listImages(doc, 0).empty());
        CHECK(doc.pageText(0).find("延長ケーブル") != std::string::npos);
        for (int i = 0; i < 4; ++i)
            doc.undo();
        CHECK(doc.render(0, 72).rgb == original.rgb);
    }
}

static void testSignature(Context& context)
{
    std::puts("電子署名：作成・検証・署名後の変更・改ざん");
    const Bytes identity = createIdentity("井上 太郎", "試験株式会社", "", "秘密1234", 5);
    const IdentityInfo who = readIdentity(identity, "秘密1234");
    CHECK(who.name == "井上 太郎" && who.organization == "試験株式会社" && who.selfSigned && who.until > who.from);
    CHECK(throws([&] { readIdentity(identity, "違う"); }));
    const fs::path out = fs::temp_directory_path() / "pagiseal-test-signed.pdf", later = fs::temp_directory_path() / "pagiseal-test-signed2.pdf";
    for (const char* file : {"contract.pdf", "contract-rotated.pdf"}) {
        Document doc(context, fs::path(SAMPLE_DIR) / file);
        addMark(doc, 0, square(200, 300, 0)); // 保存していない変更も、署名に含まれる
        SignRequest request;
        request.area = {300, 400, 400, 440};
        request.look = {100, 40, "0 0 1 rg 0 0 100 40 re f", 1, false, {}};
        request.reason = "承認";
        request.identity = identity;
        request.password = "秘密1234";
        signDocument(doc, out, request);
        std::string pem;
        {
            Document signedDoc(context, out);
            CHECK(signedDoc.hasSignature() && listMarks(signedDoc, 0).size() == 1);
            const Image image = signedDoc.render(0, 72);
            const unsigned char* p = &image.rgb[(size_t(420) * image.width + 350) * 3];
            CHECK(p[2] > 200 && p[0] < 60);
            auto all = verifySignatures(signedDoc, {});
            CHECK(all.size() == 1);
            CHECK(all[0].checked && all[0].intact && all[0].coversAll && all[0].trust == Trust::SelfSigned);
            CHECK(all[0].signer.name == "井上 太郎" && all[0].reason == "承認" && all[0].time > 1700000000);
            pem = all[0].certificate;
            CHECK(verifySignatures(signedDoc, {pem})[0].trust == Trust::Trusted);

            // 署名後に注釈を足して保存しても、署名は有効なまま
            addMark(signedDoc, 0, square(100, 500, 0));
            signedDoc.saveAs(later);
        }
        {
            const Document changed(context, later);
            CHECK(listMarks(changed, 0).size() == 2);
            const auto all = verifySignatures(changed, {});
            CHECK(all.size() == 1 && all[0].intact && !all[0].coversAll);
            // 二人目の署名
            SignRequest second = request;
            second.area = {300, 460, 400, 500};
            signDocument(changed, out, second);
        }
        {
            const Document both(context, out);
            const auto all = verifySignatures(both, {});
            CHECK(all.size() == 2 && all[0].intact && all[1].intact && all[0].coversAll != all[1].coversAll);
        }
        // 1 バイトでも変えると、改ざんとして見つかる
        std::ifstream in(later, std::ios::binary);
        std::string bytes((std::istreambuf_iterator<char>(in)), {});
        in.close();
        const size_t at = bytes.find("Creator");
        if (at != std::string::npos) {
            bytes[at + 10] ^= 1;
            std::ofstream(later, std::ios::binary).write(bytes.data(), std::streamsize(bytes.size()));
            const auto all = verifySignatures(Document(context, later), {});
            CHECK(all.size() == 1 && all[0].checked && !all[0].intact);
        } else {
            CHECK(!"Creator がない");
        }
    }
    fs::remove(out);
    fs::remove(later);
}

static void testConvert(Context& context)
{
    std::puts("変換：Word・Excel・PowerPoint・CSV・テキスト");
    const fs::path folder = fs::temp_directory_path() / "pagiseal-convert";
    fs::create_directories(folder);
    const Document doc(context, fs::path(SAMPLE_DIR) / "contract.pdf");
    const PageContent page = analyzePage(doc, 0, true, false);
    CHECK(page.tables.size() == 1);
    const ContentTable& t = page.tables.at(0);
    CHECK(t.xs.size() == 5 && t.ys.size() == 4 && t.cells.size() == 12);
    CHECK(t.cells[0].text() == "品名" && t.cells[4].text() == "会議用マイク" && t.cells[11].text() == "6000");
    CHECK(page.paragraphs.size() == 2 && page.paragraphs[1].lines.size() == 3);
    std::vector<int> all;
    for (int i = 0; i < doc.pageCount(); ++i)
        all.push_back(i);
    for (const auto& [format, name] : {std::pair{ConvertFormat::Word, "a.docx"}, {ConvertFormat::Excel, "a.xlsx"}, {ConvertFormat::PowerPoint, "a.pptx"}, {ConvertFormat::Csv, "a.csv"}, {ConvertFormat::Text, "a.txt"}}) {
        CHECK(convertDocument(doc, all, format, folder / name));
        CHECK(fs::file_size(folder / name) > 100);
    }
    std::ifstream in(folder / "a.csv", std::ios::binary);
    const std::string csv((std::istreambuf_iterator<char>(in)), {});
    CHECK(csv.find("会議用マイク,2,15000,30000\r\n") != std::string::npos);
    CHECK(!convertDocument(doc, all, ConvertFormat::Word, folder / "b.docx", [](int) { return false; }) && !fs::exists(folder / "b.docx"));
}

static void testExtras(Context& context)
{
    std::puts("比較・PDF/A・添付・用紙サイズ・返信・注釈の取り込み");
    const fs::path out = fs::temp_directory_path() / "pagiseal-test-extra.pdf", sample = fs::path(SAMPLE_DIR) / "contract.pdf", font = fs::path(FONT_DIR) / "BIZUDGothic-Regular.ttf";
    const Document original(context, sample);
    {
        Document changed(context, sample);
        CHECK(compareDocuments(original, changed).empty());
        addMark(changed, 1, square(200, 600, 0));
        auto list = compareDocuments(original, changed);
        CHECK(list.size() == 1 && list[0].kind == ChangeKind::Look && list[0].newPage == 1 && fz_is_point_inside_rect({200, 600}, list[0].newAreas.at(0)));
        TextEditOptions options;
        options.fallbackFont = font;
        replaceText(changed, 0, "福岡", "北九州", options);
        list = compareDocuments(original, changed);
        CHECK(list.size() == 2 && list[0].kind == ChangeKind::Replaced && list[0].oldText == "福岡" && list[0].newText == "北九州" && list[0].oldAreas.size() == 1);
        insertBlankPage(changed, 1, {595, 842});
        list = compareDocuments(original, changed);
        CHECK(list.size() == 2 && list[1].newPage == 2 && list[1].oldPage == 1);
        CHECK(compareDocuments(original, changed, [](int) { return false; }).empty());
    }
    {
        Document doc(context, sample);
        addAttachment(doc, "見積.txt", "text/plain", {'a', 'b', 'c'});
        addAttachment(doc, "b.bin", "", {1, 2});
        CHECK(throws([&] { addAttachment(doc, "b.bin", "", {1}); }));
        auto list = listAttachments(doc);
        CHECK(list.size() == 2 && list[0].name == "見積.txt" && list[0].size == 3 && attachmentData(doc, 0) == std::vector<unsigned char>({'a', 'b', 'c'}));
        doc.saveAs(out);
        const Document reopened(context, out);
        CHECK(listAttachments(reopened).size() == 2);
        CHECK(!checkArchive(reopened).empty());
        const auto problems = writeArchive(doc, out);
        for (const auto& p : problems)
            std::printf("  %s\n", p.c_str());
        CHECK(problems.empty() && checkArchive(Document(context, out)).empty());
        CHECK(listAttachments(doc).size() == 2); // 元の文書は変わらない
        removeAttachment(doc, 0);
        list = listAttachments(doc);
        CHECK(list.size() == 1 && list[0].name == "b.bin");
        CHECK(!writeArchive(Document(context, fs::path(SAMPLE_DIR) / "not-embedded.pdf"), out).empty());
    }
    for (const char* file : {"contract.pdf", "contract-rotated.pdf"}) {
        Document doc(context, fs::path(SAMPLE_DIR) / file);
        addMark(doc, 0, square(100, 100, 0));
        const PageSize old = doc.pageSizes()[0];
        const auto place = [&] {
            for (const TextChar& t : doc.textChars(0))
                if (t.code == U'業')
                    return fz_rect_from_quad(t.quad);
            return fz_rect{};
        };
        const fz_rect before = place(), mark = listMarks(doc, 0)[0].area;
        resizePages(doc, {0}, {old.width * 2, old.height * 2}, true);
        CHECK(std::fabs(doc.pageSizes()[0].width - old.width * 2) < 1);
        CHECK(std::fabs(place().x0 - before.x0 * 2) < 1 && std::fabs(place().y0 - before.y0 * 2) < 1);
        CHECK(std::fabs(listMarks(doc, 0)[0].area.x0 - mark.x0 * 2) < 3 && std::fabs(listMarks(doc, 0)[0].area.y1 - mark.y1 * 2) < 3);
        doc.undo();
        resizePages(doc, {0}, {old.width + 100, old.height}, false);
        CHECK(std::fabs(place().x0 - before.x0 - 50) < 1 && std::fabs(place().y0 - before.y0) < 1);
    }
    {
        Document doc(context, sample);
        Mark mark = square(200, 300, 0);
        const int id = addMark(doc, 0, mark);
        const Image plain = doc.render(0, 72);
        const int reply = addReply(doc, 0, id, "確認しました", "花子");
        addReply(doc, 0, reply, "ありがとう", "太郎");
        CHECK(doc.render(0, 72).rgb == plain.rgb);
        const auto list = listMarks(doc, 0);
        CHECK(list.size() == 3 && list[1].replyTo == id && list[2].replyTo == reply && list[1].author == "花子");
        exportMarks(doc, out);
        Document other(context, sample);
        CHECK(importMarks(other, Document(context, out)) == 3);
        CHECK(importMarks(other, Document(context, out)) == 0);
        const auto got = listMarks(other, 0);
        CHECK(got.size() == 3 && got[1].replyTo == got[0].id && got[2].replyTo == got[1].id && other.render(0, 72).rgb == plain.rgb);
        deleteMark(doc, 0, id);
        CHECK(listMarks(doc, 0).empty());
        Mark polygon = square(200, 300, 0);
        polygon.type = MarkType::Polygon;
        polygon.strokes = {{{190, 290}, {210, 290}, {200, 310}}};
        polygon.dimension = true;
        addMark(doc, 0, polygon);
        CHECK(listMarks(doc, 0).at(0).type == MarkType::Polygon);
    }
    fs::remove(out);
}

static void testVertical(Context& context)
{
    {
        // 文の前の四角は、変換すると □ になる
        Document form(context, fs::path(SAMPLE_DIR) / "contract.pdf");
        Mark box = square(100, 600, 0);
        box.look = {12, 12, "0 0 0 RG 1 w 0.5 0.5 11 11 re S", 1, false, {}};
        box.center = {106, 606};
        drawOnPage(form, 0, box, false);
        addText(form, {{0, {{"同意します", {116, 611}, 12, 0, 0, 0, false}}}}, fs::path(FONT_DIR) / "BIZUDGothic-Regular.ttf", false);
        std::string all;
        const PageContent content = analyzePage(form, 0, false, false);
        for (const ContentParagraph& p : content.paragraphs)
            all += p.text() + "\n";
        CHECK(content.tables.size() == 1 && all.find("□ 同意します") != std::string::npos);
    }
    std::puts("縦書きの文書");
    const Document doc(context, fs::path(SAMPLE_DIR) / "vertical.pdf");
    CHECK(doc.pageText(0).find("縦書きの文書です。「かっこ」と、長音ー、数字") != std::string::npos);
    std::u32string text;
    for (const TextChar& t : doc.textChars(0)) {
        text.push_back(t.code);
        if (t.lineEnd)
            text.push_back('\n');
    }
    CHECK(text.find(U"途中で折り返すと、左\nの行へ続きます。") != std::u32string::npos);
}

// 試験用の認証局。署名者の証明書、時刻の証明、失効情報を出す
struct Authority {
    EVP_PKEY* key = EVP_EC_gen("P-256");
    X509* cert = nullptr;
    long serial = 100;

    X509* issue(const char* name, EVP_PKEY* subject, const std::vector<std::pair<int, const char*>>& extensions)
    {
        X509* x = X509_new();
        X509_set_version(x, X509_VERSION_3);
        ASN1_INTEGER_set(X509_get_serialNumber(x), ++serial);
        X509_gmtime_adj(X509_getm_notBefore(x), -86400);
        X509_gmtime_adj(X509_getm_notAfter(x), 86400L * 365);
        X509_set_pubkey(x, subject);
        X509_NAME* owner = X509_NAME_new(); // OpenSSL 4 では、証明書の中の名前を直接書き換えられない
        X509_NAME_add_entry_by_NID(owner, NID_commonName, MBSTRING_UTF8, reinterpret_cast<const unsigned char*>(name), -1, -1, 0);
        X509_set_subject_name(x, owner);
        X509_NAME_free(owner);
        X509_set_issuer_name(x, X509_get_subject_name(cert ? cert : x));
        X509V3_CTX v3;
        X509V3_set_ctx_nodb(&v3);
        X509V3_set_ctx(&v3, cert ? cert : x, x, nullptr, nullptr, 0);
        for (const auto& [nid, value] : extensions) {
            X509_EXTENSION* e = X509V3_EXT_conf_nid(nullptr, &v3, nid, value);
            X509_add_ext(x, e, -1);
            X509_EXTENSION_free(e);
        }
        X509_sign(x, key, EVP_sha256());
        return x;
    }
    Authority() { cert = issue("試験認証局", key, {{NID_basic_constraints, "critical,CA:TRUE"}, {NID_key_usage, "critical,keyCertSign,cRLSign"}}); }
    ~Authority()
    {
        X509_free(cert);
        EVP_PKEY_free(key);
    }
    std::string pem() const
    {
        BIO* bio = BIO_new(BIO_s_mem());
        PEM_write_bio_X509(bio, cert);
        char* p = nullptr;
        const long n = BIO_get_mem_data(bio, &p);
        const std::string text(p, size_t(n));
        BIO_free(bio);
        return text;
    }
    Bytes crl(const X509* revoked) const
    {
        X509_CRL* list = X509_CRL_new();
        X509_CRL_set_version(list, X509_CRL_VERSION_2);
        X509_CRL_set_issuer_name(list, X509_get_subject_name(cert));
        ASN1_TIME* now = X509_gmtime_adj(nullptr, -3600);
        X509_CRL_set1_lastUpdate(list, now);
        if (revoked) {
            X509_REVOKED* entry = X509_REVOKED_new();
            X509_REVOKED_set_serialNumber(entry, const_cast<ASN1_INTEGER*>(X509_get0_serialNumber(revoked)));
            X509_REVOKED_set_revocationDate(entry, now);
            X509_CRL_add0_revoked(list, entry);
        }
        ASN1_TIME* next = X509_gmtime_adj(nullptr, 86400);
        X509_CRL_set1_nextUpdate(list, next);
        X509_CRL_sign(list, key, EVP_sha256());
        unsigned char* der = nullptr;
        const int n = i2d_X509_CRL(list, &der);
        const Bytes bytes(der, der + n);
        OPENSSL_free(der);
        ASN1_TIME_free(now);
        ASN1_TIME_free(next);
        X509_CRL_free(list);
        return bytes;
    }
};

static void testLongTermSignature(Context& context)
{
    std::puts("電子署名：時刻の証明と失効情報");
    Authority authority;
    EVP_PKEY *key = EVP_EC_gen("P-256"), *clockKey = EVP_EC_gen("P-256");
    X509* signer = authority.issue("署名 花子", key, {{NID_key_usage, "critical,digitalSignature"}, {NID_crl_distribution_points, "URI:http://test/crl"}});
    X509* clock = authority.issue("試験時刻認証局", clockKey, {{NID_key_usage, "critical,digitalSignature"}, {NID_ext_key_usage, "critical,timeStamping"}, {NID_crl_distribution_points, "URI:http://test/crl"}});
    STACK_OF(X509)* chain = sk_X509_new_null();
    sk_X509_push(chain, authority.cert);
    PKCS12* p12 = PKCS12_create("himitsu99", "x", key, signer, chain, 0, 0, 2048, 2048, 0);
    unsigned char* der = nullptr;
    const int size = i2d_PKCS12(p12, &der);

    bool revoke = false;
    SignRequest request;
    request.area = {300, 400, 400, 440};
    request.look = {100, 40, "0 0 1 rg 0 0 100 40 re f", 1, false, {}};
    request.identity.assign(der, der + size);
    request.password = "himitsu99";
    request.timestampUrl = "http://test/tsa";
    request.validationData = true;
    request.http = [&](const std::string& url, const std::string& type, const Bytes& body) -> Bytes {
        if (url == "http://test/crl")
            return authority.crl(revoke ? signer : nullptr);
        CHECK(url == "http://test/tsa" && type == "application/timestamp-query");
        TS_RESP_CTX* ts = TS_RESP_CTX_new();
        TS_RESP_CTX_set_signer_cert(ts, clock);
        TS_RESP_CTX_set_signer_key(ts, clockKey);
        TS_RESP_CTX_set_signer_digest(ts, EVP_sha256());
        TS_RESP_CTX_set_certs(ts, chain);
        TS_RESP_CTX_add_md(ts, EVP_sha256());
        ASN1_OBJECT* policy = OBJ_txt2obj("1.2.3.4.1", 1);
        TS_RESP_CTX_set_def_policy(ts, policy);
        TS_RESP_CTX_set_serial_cb(ts, [](TS_RESP_CTX*, void*) { ASN1_INTEGER* n = ASN1_INTEGER_new(); ASN1_INTEGER_set(n, 7); return n; }, nullptr);
        BIO* in = BIO_new_mem_buf(body.data(), int(body.size()));
        TS_RESP* response = TS_RESP_create_response(ts, in);
        unsigned char* out = nullptr;
        const int n = i2d_TS_RESP(response, &out);
        const Bytes bytes(out, out + std::max(0, n));
        OPENSSL_free(out);
        TS_RESP_free(response);
        BIO_free(in);
        ASN1_OBJECT_free(policy);
        TS_RESP_CTX_free(ts);
        return bytes;
    };
    const fs::path out = fs::temp_directory_path() / "pagiseal-test-lt.pdf";
    for (const bool revoked : {false, true}) {
        revoke = revoked;
        signDocument(Document(context, fs::path(SAMPLE_DIR) / "contract.pdf"), out, request);
        const Document done(context, out);
        auto all = verifySignatures(done, {authority.pem()});
        CHECK(all.size() == 1 && all[0].intact && all[0].signer.name == "署名 花子");
        CHECK(all[0].timestamp > 1700000000 && all[0].timestampName == "試験時刻認証局" && all[0].timestampTrusted);
        CHECK(all[0].trust == (revoked ? Trust::Revoked : Trust::Trusted));
        all = verifySignatures(done, {}); // 認証局を知らない PC
        CHECK(!all[0].timestampTrusted && all[0].trust == (revoked ? Trust::Revoked : Trust::UnknownIssuer));
    }
    // 通信に失敗したら、署名したファイルを作らない
    fs::remove(out);
    request.http = [](const std::string&, const std::string&, const Bytes&) -> Bytes { throw PdfError(FZ_ERROR_SYSTEM, "つながりません"); };
    CHECK(throws([&] { signDocument(Document(context, fs::path(SAMPLE_DIR) / "contract.pdf"), out, request); }));
    CHECK(!fs::exists(out));
    OPENSSL_free(der);
    PKCS12_free(p12);
    sk_X509_free(chain);
    X509_free(signer);
    X509_free(clock);
    EVP_PKEY_free(key);
    EVP_PKEY_free(clockKey);
}

static void testHandReader(Context& context)
{
    std::puts("手書きの文字を読む部品");
    // 読む順番：見出しのあとに 2 段組み。縦書きは右から
    const auto at = [](float x0, float y0, float x1, float y1) { return TextBox{(x0 + x1) / 2, (y0 + y1) / 2, x1 - x0, y1 - y0, 0}; };
    const std::vector<TextBox> columns = {at(300, 100, 500, 120), at(0, 160, 200, 180), at(300, 130, 500, 150), at(0, 100, 200, 120), at(300, 160, 500, 180), at(0, 0, 500, 40), at(0, 130, 200, 150)};
    CHECK((readingOrder(columns, false) == std::vector<size_t>{5, 3, 6, 1, 0, 2, 4}));
    const std::vector<TextBox> row = {at(200, 2, 300, 22), at(0, 0, 90, 20), at(0, 18, 300, 38)}; // 少し重なる 2 行
    CHECK((readingOrder(row, false) == std::vector<size_t>{1, 0, 2}));
    const std::vector<TextBox> tall = {at(0, 0, 20, 300), at(40, 0, 60, 300), at(80, 0, 100, 300)};
    CHECK((readingOrder(tall, true) == std::vector<size_t>{2, 1, 0}));
    CHECK(readingOrder({}, false).empty());

    const auto reader = std::make_shared<HandReader>(HANDWRITING_DIR, ONNXRUNTIME_LIBRARY);
    const auto scanOf = [&](const char* name, double turn) {
        const Document original(context, fs::path(SAMPLE_DIR) / name);
        const Image page = original.render(0, 200);
        fz_context* c = context.get();
        PixmapHandle pix(c);
        BufferHandle png(c);
        guard(c, [&] {
            pix.ref() = fz_new_pixmap(c, fz_device_rgb(c), page.width, page.height, nullptr, 0);
            std::copy(page.rgb.begin(), page.rgb.end(), pix->samples);
            if (turn != 0) {
                fz_pixmap* turned = fz_deskew_pixmap(c, pix.get(), turn, FZ_DESKEW_BORDER_MAINTAIN);
                fz_drop_pixmap(c, pix.get());
                pix.ref() = turned;
            }
            png.ref() = fz_new_buffer_from_pixmap_as_png(c, pix.get(), fz_default_color_params);
        });
        auto scan = std::make_unique<Document>(context);
        const float k = 72.f / 200;
        insertImagePage(*scan, 0, {png->data, png->data + png->len}, {float(page.width) * k, float(page.height) * k});
        return scan;
    };
    OcrOptions options;
    options.data = TESSDATA_DIR;
    options.hand = reader;
    options.style = OcrStyle::Handwritten;
    for (const double turn : {0.0, 2.0}) {
        const auto scan = scanOf("contract.pdf", turn);
        int last = 0;
        const OcrPage page = recognize(*scan, 0, options, [&](int p) { last = std::max(last, p); return true; });
        CHECK(page.confidence() > 80 && last > 50);
        addRecognizedText(*scan, {{0, page}}, fs::path(FONT_DIR) / "BIZUDGothic-Regular.ttf");
        CHECK(scan->pageText(0).find("業務委託契約書") != std::string::npos);
        CHECK(recognize(*scan, 0, options, [](int) { return false; }).words.empty()); // 中止
    }
    {
        const auto scan = scanOf("vertical.pdf", 0);
        const OcrPage page = recognize(*scan, 0, options);
        const auto upright = std::count_if(page.words.begin(), page.words.end(), [](const OcrWord& w) { return w.vertical; });
        CHECK(!page.words.empty() && size_t(upright) * 2 > page.words.size());
        for (size_t i = 1; i < page.words.size(); ++i)
            CHECK(page.words[i].line >= page.words[i - 1].line);
    }
    {
        // きれいな印刷は、自動でも印刷の文字として読む
        const auto scan = scanOf("contract.pdf", 0);
        options.style = OcrStyle::Printed;
        const OcrPage printed = recognize(*scan, 0, options);
        options.style = OcrStyle::Automatic;
        const OcrPage both = recognize(*scan, 0, options);
        std::string a, b;
        for (const OcrWord& w : printed.words)
            a += w.text;
        for (const OcrWord& w : both.words)
            b += w.text;
        CHECK(b.find("業務委託契約書") != std::string::npos && b.size() * 10 > a.size() * 9);
        options.japanese = false; // 英語だけ
        options.style = OcrStyle::Handwritten;
        for (const OcrWord& w : recognize(*scan, 0, options).words)
            CHECK(std::all_of(w.text.begin(), w.text.end(), [](char ch) { return static_cast<unsigned char>(ch) < 0x80; }));
    }
    const std::vector<unsigned char> white(200 * 300, 255);
    CHECK(reader->find({white.data(), 200, 300, 200}).empty());
    bool failed = false;
    try {
        HandReader(SAMPLE_DIR, ONNXRUNTIME_LIBRARY);
    } catch (const std::exception&) {
        failed = true;
    }
    CHECK(failed);
}

static void testOcr(Context& context)
{
    std::puts("文字認識：画像のページを検索できるようにする");
    const Document original(context, fs::path(SAMPLE_DIR) / "contract.pdf");
    const Image page = original.render(0, 200);
    fz_context* c = context.get();
    PixmapHandle pix(c);
    BufferHandle png(c);
    for (const double tilt : {0.0, 2.0}) {
        guard(c, [&] {
            pix.reset();
            png.reset();
            pix.ref() = fz_new_pixmap(c, fz_device_rgb(c), page.width, page.height, nullptr, 0);
            std::copy(page.rgb.begin(), page.rgb.end(), pix->samples);
            if (tilt != 0) {
                fz_pixmap* turned = fz_deskew_pixmap(c, pix.get(), tilt, FZ_DESKEW_BORDER_MAINTAIN);
                fz_drop_pixmap(c, pix.get());
                pix.ref() = turned;
            }
            png.ref() = fz_new_buffer_from_pixmap_as_png(c, pix.get(), fz_default_color_params);
        });
        Document scan(context);
        insertImagePage(scan, 0, {png->data, png->data + png->len}, {595, 842});
        CHECK(scan.pageText(0).find("契約") == std::string::npos);
        OcrOptions options;
        options.data = TESSDATA_DIR;
        int last = 0;
        const OcrPage result = recognize(scan, 0, options, [&](int p) { last = std::max(last, p); return true; });
        CHECK(result.words.size() > 10 && result.confidence() > 60 && last > 50);
        if (tilt != 0)
            CHECK(std::fabs(std::fabs(result.angle) - tilt) < 0.4);
        const Image before = scan.render(0, 72);
        addRecognizedText(scan, {{0, result}}, fs::path(FONT_DIR) / "BIZUDGothic-Regular.ttf");
        CHECK(scan.render(0, 72).rgb == before.rgb);
        const std::string text = scan.pageText(0);
        std::printf("  傾き %.1f 度、確からしさ %.0f\n%s\n", double(result.angle), double(result.confidence()), text.substr(0, 400).c_str());
        CHECK(text.find("業務委託契約書") != std::string::npos);
        // 見つかる場所も、元の文字の場所と合っている
        const auto find = [](const Document& d, const char32_t ch) {
            for (const TextChar& t : d.textChars(0))
                if (t.code == ch)
                    return fz_rect_from_quad(t.quad);
            return fz_rect{};
        };
        if (tilt == 0) {
            const fz_rect a = find(original, U'業'), b = find(scan, U'業');
            CHECK(std::fabs(a.x0 - b.x0) < 4 && std::fabs(a.y0 - b.y0) < 8);
        }
    }
    // 影があり、薄く、小さな点の汚れがある紙
    {
        guard(c, [&] {
            pix.reset();
            png.reset();
            pix.ref() = fz_new_pixmap(c, fz_device_rgb(c), page.width, page.height, nullptr, 0);
        });
        for (int y = 0; y < page.height; ++y)
            for (int x = 0; x < page.width * 3; ++x) {
                const size_t i = size_t(y) * size_t(page.width) * 3 + size_t(x);
                const double paper = 250 - 110.0 * x / (page.width * 3);
                pix->samples[i] = static_cast<unsigned char>(paper * (0.55 + 0.45 * page.rgb[i] / 255));
            }
        for (int k = 0; k < 1500; ++k) {
            const size_t i = (size_t(k * 7919 % page.height) * size_t(page.width) + size_t(k * 104729LL % page.width)) * 3;
            std::fill(pix->samples + i, pix->samples + i + 3, static_cast<unsigned char>(40));
        }
        guard(c, [&] { png.ref() = fz_new_buffer_from_pixmap_as_png(c, pix.get(), fz_default_color_params); });
        Document scan(context);
        insertImagePage(scan, 0, {png->data, png->data + png->len}, {595, 842});
        OcrOptions options;
        options.data = TESSDATA_DIR;
        const OcrPage good = recognize(scan, 0, options);
        options.clean = false;
        const OcrPage raw = recognize(scan, 0, options);
        std::printf("  汚れた紙：補正あり %.0f、なし %.0f\n", double(good.confidence()), double(raw.confidence()));
        CHECK(good.confidence() > 60);
        std::string text;
        for (const OcrWord& w : good.words)
            text += w.text;
        CHECK(text.find("業務委託契約書") != std::string::npos);

        // 回して表示するページでも、読んだ文字が元の場所に入る
        options.clean = true;
        Document turned(context);
        insertImagePage(turned, 0, {png->data, png->data + png->len}, {595, 842});
        rotatePages(turned, {0}, 180);
        const OcrPage wrong = recognize(turned, 0, options);
        CHECK(wrong.confidence() < 60);
        rotatePages(turned, {0}, 180);
        for (const int degrees : {90, 270}) {
            Document side(context);
            const Image r = [&] { Document t(context, fs::path(SAMPLE_DIR) / "contract.pdf"); rotatePages(t, {0}, degrees); return t.render(0, 200); }();
            guard(c, [&] {
                pix.reset();
                png.reset();
                pix.ref() = fz_new_pixmap(c, fz_device_rgb(c), r.width, r.height, nullptr, 0);
                std::copy(r.rgb.begin(), r.rgb.end(), pix->samples);
                png.ref() = fz_new_buffer_from_pixmap_as_png(c, pix.get(), fz_default_color_params);
            });
            insertImagePage(side, 0, {png->data, png->data + png->len}, {842, 595});
            rotatePages(side, {0}, 360 - degrees);
            const OcrPage read = recognize(side, 0, options);
            addRecognizedText(side, {{0, read}}, fs::path(FONT_DIR) / "BIZUDGothic-Regular.ttf");
            CHECK(side.pageText(0).find("業務委託契約書") != std::string::npos);
            for (const TextChar& t : side.textChars(0))
                if (t.code == U'業') {
                    const fz_rect q = fz_rect_from_quad(t.quad);
                    CHECK(q.x0 > 40 && q.x0 < 120 && q.y0 > 30 && q.y0 < 110);
                    break;
                }
        }
    }
    OcrOptions missing;
    missing.data = fs::path(SAMPLE_DIR);
    CHECK(throws([&] { recognize(original, 0, missing); }));
}

// 見た目を確かめるための画像を残す（環境変数で場所を指定したときだけ）
static void shoot(const Document& doc, int page, const char* name)
{
    if (const char* folder = std::getenv("PAGISEAL_SHOTS"); folder && *folder) {
        const Image image = doc.render(page, kDpi);
        std::ofstream out(fs::path(folder) / (std::string(name) + ".ppm"), std::ios::binary);
        out << "P6\n" << image.width << ' ' << image.height << "\n255\n";
        out.write(reinterpret_cast<const char*>(image.rgb.data()), std::streamsize(image.rgb.size()));
    }
}

static int darkPixels(const Image& image)
{
    int count = 0;
    for (size_t i = 0; i < image.rgb.size(); i += 3)
        count += image.rgb[i] < 128;
    return count;
}

// PC に入っている書体で書く。ないものは飛ばす
static void testInstalledFonts(Context& context)
{
#ifdef _WIN32
    const fs::path folder = "C:/Windows/Fonts";
    const auto present = [&](const FontFile& f) { return fs::exists(f.path); };
    std::puts("書体のファイル（.ttc、可変、OTF）で書き、あとから同じ書体で直す");
    {
        Document doc(context, fs::path(SAMPLE_DIR) / "contract.pdf");
        const std::pair<const char*, FontFile> fonts[] = {
            {"游ゴシック", {folder / "YuGothR.ttc", 0}}, {"Yu Gothic UI", {folder / "YuGothR.ttc", 1}}, {"メイリオ", {folder / "meiryo.ttc", 0}}, {"Meiryo UI", {folder / "meiryo.ttc", 2}},
            {"ＭＳ 明朝", {folder / "msmincho.ttc", 0}}, {"ＭＳ Ｐゴシック", {folder / "msgothic.ttc", 2}}, {"游明朝", {folder / "yumin.ttf", 0}},
            {"Noto 400", {folder / "NotoSansJP-VF.ttf", 0, 400}}, {"Noto 700", {folder / "NotoSansJP-VF.ttf", 0, 700}}, {"Noto Serif", {folder / "NotoSerifJP-VF.ttf", 0, 400}},
            {"源ノ角", {folder / "SourceHanSansJP-Normal.otf", 0}}};
        float y = 60;
        std::map<std::string, int> ink;
        for (const auto& [name, font] : fonts) {
            if (!present(font)) {
                std::printf("  （ありません: %s）\n", name);
                continue;
            }
            const std::string text = std::string(name) + "：永あア漢字、薔薇と檸檬（髙﨑）Ag 123〜";
            const int before = darkPixels(doc.render(1, kDpi));
            addText(doc, {{1, {{text, {60, y}, 16, 0, 0, 0, false}}}}, font, false);
            ink[name] = darkPixels(doc.render(1, kDpi)) - before;
            CHECK(has(doc.pageText(1), text));
            // 先に入れた書体にない文字を、同じ書体でもう一度足しても欠けない
            const auto r = replaceText(doc, 1, std::string(name) + "：永", std::string(name) + "：麒麟", {.fallbackFont = kGothic, .font = font});
            CHECK(r.substituted.empty());
            CHECK(has(doc.pageText(1), std::string(name) + "：麒麟あア漢字"));
            y += 34;
        }
        if (ink.count("Noto 400"))
            CHECK(ink["Noto 700"] > ink["Noto 400"] * 1.2); // 太さが変わっている
        shoot(doc, 1, "fonts");
        const fs::path out = fs::temp_directory_path() / "pagiseal-test-fonts.pdf";
        doc.saveAs(out);
        CHECK(fs::file_size(out) < 900 * 1024); // 使った文字だけが入っている
        Document again(context, out);
        CHECK(again.render(1, kDpi).rgb == doc.render(1, kDpi).rgb);
    }
    std::puts("選んだ書体にない文字だけ、代わりの書体で書く");
    if (present(folder / "arial.ttf")) {
        Document doc(context, fs::path(SAMPLE_DIR) / "contract.pdf");
        const auto r = replaceText(doc, 0, "博多商事株式会社", "ABC商事", {.fallbackFont = kGothic, .font = folder / "arial.ttf"});
        CHECK(has(doc.pageText(0), "ABC商事（以下「乙」"));
        CHECK(!has(r.substituted, "A"));
    }
    std::puts("PDF に入れることが許されていない書体は使わない");
    if (present(folder / "BIZ-UDGothicR.ttc")) {
        Document doc(context, fs::path(SAMPLE_DIR) / "contract.pdf");
        CHECK(throws([&] { addText(doc, {{0, {{"あ", {60, 60}, 16, 0, 0, 0, false}}}}, FontFile(folder / "BIZ-UDGothicR.ttc", 1), false); }));
        CHECK(!doc.canUndo());
    }
#else
    (void)context;
#endif
}

// 縦書きの文字を書き、直す
static void testVerticalEditing(Context& context)
{
    std::puts("縦書きの文字を直す");
    FontFile mincho(fs::path(FONT_DIR) / "BIZUDMincho-Regular.ttf");
    Document doc(context, fs::path(SAMPLE_DIR) / "contract.pdf");
    std::vector<TextPiece> pieces;
    const char* columns[] = {"吾輩は猫である。名前はまだ無い。どこで生れたかとんと見当が", "つかぬ。何でも薄暗い「じめじめ」した所で、ニャーニャー泣い", "ていた事だけは記憶している。"};
    float x = 300;
    for (const char* c : columns) {
        pieces.push_back({c, {x, 300}, 12, 0, 0, 0, true});
        x -= 20;
    }
    addText(doc, {{1, pieces}}, mincho, false);
    const Image before = doc.render(1, kDpi);
    const auto find = [&](const char* part) {
        const auto lines = listLines(doc, 1);
        for (size_t i = 0; i < lines.size(); ++i)
            if (lines[i].vertical && has(lines[i].text, part))
                return int(i);
        return -1;
    };
    CHECK(find("吾輩") >= 0);
    const auto r = replaceText(doc, 1, "猫である。名前", "柴犬である。名", {.fallbackFont = mincho, .line = find("吾輩")});
    CHECK(has(doc.pageText(1), "吾輩は柴犬である。名はまだ無い。どこで"));
    CHECK(changedOutside(before, doc.render(1, kDpi), r.changedArea) == 0);
    CHECK(std::abs(r.shift) < 0.1f);
    const auto longer = replaceText(doc, 1, "犬", "犬、その名は「ポチー」", {.fallbackFont = mincho, .line = find("吾輩")});
    CHECK(std::abs(longer.shift - 12 * 10) < 0.5f);
    CHECK(has(doc.pageText(1), "吾輩は柴犬、その名は「ポチー」である。名"));
    CHECK(listLines(doc, 1)[size_t(find("吾輩"))].vertical);
    shoot(doc, 1, "vertical-line");
    doc.undo();
    // 段落を書き直すと、列が左へ折り返す
    const auto lines = listLines(doc, 1);
    CHECK(lines[size_t(find("吾輩"))].block == lines[size_t(find("記憶"))].block);
    TextEditOptions options{.fallbackFont = mincho, .line = find("吾輩"), .paragraph = true};
    replaceText(doc, 1, "", "吾輩は犬である。名前は「太郎」という。ここで生れたことは、よく覚えている。何でも明るい所で、ワンワンと元気に鳴いていた事だけは、今でもはっきりと記憶している。（おわり）", options);
    CHECK(find("吾輩は犬") >= 0 && find("（おわり）") >= 0 && find("吾輩は犬") != find("（おわり）"));
    for (const TextLine& l : listLines(doc, 1))
        if (l.vertical)
            CHECK(l.area.y0 > 295 && l.area.y1 < 300 + 12 * 31);
    shoot(doc, 1, "vertical-paragraph");
    doc.undo();

    std::puts("縦書きの文字を、黒く塗りつぶして消す");
    const std::u32string word = U"薄暗い";
    const auto chars = doc.textChars(1);
    fz_rect area = fz_empty_rect;
    for (size_t i = 0; i + word.size() < chars.size(); ++i)
        if (chars[i].code == word[0] && chars[i + 1].code == word[1] && chars[i + 2].code == word[2])
            for (size_t k = 0; k < word.size(); ++k)
                area = fz_union_rect(area, fz_rect_from_quad(chars[i + k].quad));
    CHECK(std::abs(area.y1 - area.y0 - 36) < 0.5f && std::abs(area.x1 - area.x0 - 12) < 0.5f);
    markForRedaction(doc, 1, {area});
    applyRedactions(doc, {});
    const std::string left = doc.pageText(1);
    CHECK(!has(left, "薄") && !has(left, "暗"));
    CHECK(has(left, "何でも") && has(left, "「じめじめ」") && has(left, "犬である。名はまだ無い。どこで生れたか") && has(left, "ていた事だけは記憶している"));
    shoot(doc, 1, "vertical-redact");

    std::puts("ほかのアプリが作った縦書きの文書も直せる");
    Document other(context, fs::path(SAMPLE_DIR) / "vertical.pdf");
    const auto changed = replaceText(other, 0, "縦書きの文書", "たて書きの資料", {.fallbackFont = mincho});
    CHECK(has(other.pageText(0), "たて書きの資料です。「かっこ」と、長音ー"));
    CHECK(std::abs(changed.shift) > 1 && changed.overlapsNext); // 後ろの横倒しの数字に重なることを知らせる
    shoot(other, 0, "vertical-other");
}

int main()
{
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    Context context;

    // 表の中の短い文字、段落の途中、元のフォントにない文字、短くする・長くする
    editAndCheck(context, "contract-gothic.pdf", 0, "博多商事株式会社", "天神商事株式会社", "延長ケーブル");
    editAndCheck(context, "contract.pdf", 0, "業務委託", "業務", "会議用マイク");
    editAndCheck(context, "contract.pdf", 0, "15000", "18500", "30000");
    editAndCheck(context, "contract.pdf", 0, "契約を", "売買契約を", "会議用マイク");
    editAndCheck(context, "contract.pdf", 0, "博多商事", "髙島屋薔薇", "延長ケーブル");
    editAndCheck(context, "contract-rotated.pdf", 0, "会議用マイク", "会議用カメラ", "延長ケーブル");

    // 1 つの BT〜ET にページ全体が入り、CMYK の色・切り抜き・拡大が付いた PDF
    editAndCheck(context, "single-bt.pdf", 0, "二行目", "第二の行", "三行目の文章です。");
    editAndCheck(context, "single-bt.pdf", 0, "ABC", "XYZW", "三行目の文章です。");
    // フォントが埋め込まれていない日本語の PDF
    editAndCheck(context, "not-embedded.pdf", 0, "東京都", "福岡県", "電話番号");

    testSearch(context);
    testTiles(context);
    testPassword(context);
    testMarks(context);
    testPages(context);
    testRedaction(context);
    testForm(context);
    testContent(context);
    testSignature(context);
    testConvert(context);
    testExtras(context);
    testLongTermSignature(context);
    testVertical(context);
    testOcr(context);
    testHandReader(context);
    context.setJapaneseFontFolder(FONT_DIR);
    testJapaneseFont(context);
    editAndCheck(context, "not-embedded.pdf", 0, "東京都", "福岡県", "電話番号");

    std::puts("隣の文字との重なり・壊れた PDF・保存後の取り消し");
    {
        Document doc(context, fs::path(SAMPLE_DIR) / "not-embedded.pdf");
        CHECK(!replaceText(doc, 0, "東京都", "福岡県", {0, kGothic}).overlapsNext);
        CHECK(replaceText(doc, 0, "福岡県", "東京都東京都東京都東京都東京都", {0, kGothic}).overlapsNext);
        CHECK(has(doc.pageText(0), "右の列"));

        const fs::path broken = fs::temp_directory_path() / "pagiseal-test-broken.pdf";
        fs::copy_file(fs::path(SAMPLE_DIR) / "contract.pdf", broken, fs::copy_options::overwrite_existing);
        fs::resize_file(broken, fs::file_size(broken) - 400);
        {
            Document damaged(context, broken);
            CHECK(damaged.wasRepaired());
            const Image before = damaged.render(0, kDpi);
            replaceText(damaged, 0, "博多商事", "天神商事", {0, kGothic});
            damaged.saveAs(broken); // 開いているファイルへの上書き
            CHECK(has(Document(context, broken).pageText(0), "天神商事"));
            CHECK(!Document(context, broken).wasRepaired());
            damaged.undo();
            CHECK(damaged.render(0, kDpi).rgb == before.rgb);
            damaged.saveAs(broken);
            CHECK(has(Document(context, broken).pageText(0), "博多商事"));
        }
        fs::remove(broken);
    }

    std::puts("表の隣のセルを変えない・枠に隠れる編集を取り消す");
    {
        Document doc(context, fs::path(SAMPLE_DIR) / "contract.pdf");
        const Image before = doc.render(0, kDpi);
        CHECK(throws([&] { replaceText(doc, 0, "15000", "1234567890123456789012345", {0, kGothic}); }));
        CHECK(doc.render(0, kDpi).rgb == before.rgb);
        const auto r = replaceText(doc, 0, "15000", "1500", {0, kGothic});
        CHECK(changedOutside(before, doc.render(0, kDpi), r.changedArea) == 0);
        CHECK(r.changedArea.x1 - r.changedArea.x0 < 40);
    }

    testInstalledFonts(context);
    try {
        testVerticalEditing(context);
    } catch (const std::exception& e) {
        std::printf("  失敗 %s\n", e.what());
        ++failures;
    }

    std::puts("エラーのとき、文書を変えない");
    {
        Document doc(context, fs::path(SAMPLE_DIR) / "contract.pdf");
        const Image before = doc.render(0, kDpi);
        CHECK(throws([&] { replaceText(doc, 0, "存在しない文字列", "x"); }));
        CHECK(throws([&] { replaceText(doc, 0, "博多", "薔薇"); }));
        CHECK(throws([&] { replaceText(doc, 99, "博多", "x"); }));
        CHECK(doc.render(0, kDpi).rgb == before.rgb);
        CHECK(!doc.canUndo());
        CHECK(throws([&] { doc.saveAs(fs::path(SAMPLE_DIR) / "no-such-dir" / "a.pdf"); }));
        CHECK(throws([&] { Document broken(context, __FILE__); }));
    }

    std::puts("同じ行を続けて編集する");
    {
        Document doc(context, fs::path(SAMPLE_DIR) / "contract.pdf");
        replaceText(doc, 0, "福岡株式会社", "薔薇株式会社", {0, kGothic});
        replaceText(doc, 0, "薔薇", "檸檬", {0, kGothic});
        replaceText(doc, 0, "博多商事", "博多", {0, kGothic});
        CHECK(has(doc.pageText(0), "檸檬株式会社（以下「甲」という。）と博多株式会社"));
        doc.undo();
        doc.undo();
        doc.undo();
        CHECK(has(doc.pageText(0), "福岡株式会社"));
        CHECK(!doc.canUndo());
    }

    std::puts("複数のスレッドで別々の文書を描画する");
    {
        std::vector<std::unique_ptr<Context>> contexts;
        std::vector<std::thread> threads;
        int ok[4] = {};
        for (int i = 0; i < 4; ++i)
            contexts.push_back(context.clone());
        for (int i = 0; i < 4; ++i)
            threads.emplace_back([&, i] {
                Document doc(*contexts[i], fs::path(SAMPLE_DIR) / "contract.pdf");
                for (int k = 0; k < 10; ++k)
                    ok[i] += doc.render(k % doc.pageCount(), 72).width > 0;
            });
        for (auto& t : threads)
            t.join();
        for (int n : ok)
            CHECK(n == 10);
    }

    std::printf(failures ? "%d 件失敗\n" : "すべて成功\n", failures);
    return failures ? 1 : 0;
}
