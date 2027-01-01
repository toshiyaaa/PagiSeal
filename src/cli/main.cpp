// 中核部分を画面なしで試すためのコマンド
#include "core/pdf/Convert.h"
#include "core/pdf/HandReader.h"
#include "core/pdf/Ocr.h"
#include "core/pdf/TextEditor.h"

#include <cstdio>
#include <cstdlib>
#include <numeric>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif

using namespace pagiseal::pdf;

namespace {

std::filesystem::path pathOf(const std::string& utf8)
{
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

int usage()
{
    std::fputs("使い方（ページは 1 から）:\n"
               "  pagiseal-cli info    入力.pdf\n"
               "  pagiseal-cli text    入力.pdf ページ\n"
               "  pagiseal-cli render  入力.pdf ページ 出力.png [dpi]\n"
               "  pagiseal-cli replace 入力.pdf ページ 元の文字 新しい文字 出力.pdf [代わりのフォント.ttf]\n"
               "  pagiseal-cli convert 入力.pdf 出力.docx（.xlsx・.pptx・.csv・.txt）\n"
               "  pagiseal-cli ocr     入力.pdf ページ 学習データのフォルダ [手書きのデータのフォルダ onnxruntime のファイル [0=自動 1=印刷 2=手書き]]\n",
               stderr);
    return 2;
}

int run(const std::vector<std::string>& a)
{
    if (a.size() < 3)
        return usage();
    Context context;
    Document doc(context, pathOf(a[2]));
    const int page = a.size() > 3 ? std::atoi(a[3].c_str()) - 1 : 0;
    if (a[1] == "info") {
        std::printf("ページ数: %d\n電子署名: %s\n修復: %s\n", doc.pageCount(), doc.hasSignature() ? "あり" : "なし",
                    doc.wasRepaired() ? "壊れていたため直して開きました" : "なし");
    } else if (a[1] == "text" && a.size() == 4) {
        std::fputs(doc.pageText(page).c_str(), stdout);
    } else if (a[1] == "ocr" && a.size() >= 5) {
        OcrOptions options;
        options.data = pathOf(a[4]);
        if (a.size() > 6)
            options.hand = std::make_shared<HandReader>(pathOf(a[5]), pathOf(a[6]));
        if (a.size() > 7)
            options.style = OcrStyle(std::atoi(a[7].c_str()));
        int line = -1;
        const OcrPage result = recognize(doc, page, options);
        std::fprintf(stderr, "確かさ %.1f\n", double(result.confidence()));
        for (const OcrWord& w : result.words) {
            if (line >= 0 && w.line != line)
                std::puts("");
            line = w.line;
            std::fputs((w.text + (w.spaceAfter ? " " : "")).c_str(), stdout);
        }
        std::puts("");
    } else if (a[1] == "render" && a.size() >= 5) {
        doc.renderToPng(page, a.size() > 5 ? float(std::atof(a[5].c_str())) : 96.0f, pathOf(a[4]));
    } else if (a[1] == "replace" && a.size() >= 7) {
        TextEditOptions options;
        if (a.size() > 7)
            options.fallbackFont = pathOf(a[7]);
        const TextEditResult r = replaceText(doc, page, a[4], a[5], options);
        doc.saveAs(pathOf(a[6]));
        std::printf("元の行: %s\n後ろの文字の移動: %.2f pt\n", r.lineBefore.c_str(), double(r.shift));
        if (!r.substituted.empty())
            std::printf("代わりのフォントで書いた文字: %s\n", r.substituted.c_str());
        if (r.overlapsNext)
            std::puts("注意: 右にある文字と重なっています");
        if (r.outsidePage)
            std::puts("注意: 行が用紙からはみ出しています");
    } else if (a[1] == "convert" && a.size() == 4) {
        const std::filesystem::path out = pathOf(a[3]);
        const std::string ext = toUtf8(out.extension());
        const std::pair<const char*, ConvertFormat> formats[] = {{".docx", ConvertFormat::Word}, {".xlsx", ConvertFormat::Excel}, {".pptx", ConvertFormat::PowerPoint},
                                                                 {".csv", ConvertFormat::Csv}, {".txt", ConvertFormat::Text}};
        std::vector<int> pages(size_t(doc.pageCount()));
        std::iota(pages.begin(), pages.end(), 0);
        for (const auto& [name, format] : formats)
            if (ext == name) {
                convertDocument(doc, pages, format, out);
                return 0;
            }
        return usage();
    } else {
        return usage();
    }
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    std::vector<std::string> args;
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    (void)argv;
    LPWSTR* wide = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 0; i < argc; ++i)
        args.push_back(toUtf8(std::filesystem::path(wide[i])));
    LocalFree(wide);
#else
    args.assign(argv, argv + argc);
#endif
    try {
        return run(args);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "エラー: %s\n", e.what());
        return 1;
    }
}
