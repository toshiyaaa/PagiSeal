#include "core/pdf/Ocr.h"

#include "core/pdf/Guard.h"
#include "core/pdf/HandReader.h"
#include "core/pdf/TextEditor.h"

#include <tesseract/baseapi.h>
#include <tesseract/ocrclass.h>
#include <tesseract/resultiterator.h>

#include <algorithm>
#include <cmath>
#include <mutex>
#include <numbers>

// MuPDF の中の関数。画像処理の部品（leptonica）が使うメモリーの出どころを決める。全体で 1 つしか持てない
extern "C" void fz_set_leptonica_mem(fz_context* ctx);
extern "C" void fz_clear_leptonica_mem(fz_context* ctx);

namespace pagiseal::pdf {

namespace {

std::mutex g_engine; // 文字認識は、同時に 1 つだけ

bool isCjk(const std::string& utf8)
{
    return !utf8.empty() && static_cast<unsigned char>(utf8[0]) >= 0xE3 && static_cast<unsigned char>(utf8[0]) <= 0xEF;
}

class Engine {
public:
    Engine(fz_context* c, const std::string& data, const std::string& languages) : m_ctx(c), m_lock(g_engine)
    {
        guard(c, [&] { fz_set_leptonica_mem(c); });
        if (m_api.Init(data.c_str(), languages.c_str(), tesseract::OEM_LSTM_ONLY)) {
            m_api.End();
            fz_clear_leptonica_mem(c);
            throw PdfError(FZ_ERROR_LIBRARY, "文字認識の学習データを読み込めません: " + languages);
        }
    }
    ~Engine()
    {
        m_api.End();
        fz_clear_leptonica_mem(m_ctx);
    }
    tesseract::TessBaseAPI& api() { return m_api; }

private:
    fz_context* m_ctx;
    std::lock_guard<std::mutex> m_lock;
    tesseract::TessBaseAPI m_api;
};

std::vector<OcrWord> run(fz_context* c, fz_pixmap* pix, const std::string& data, const std::string& languages, int dpi,
                         const std::function<bool(int)>& progress, bool* stopped)
{
    Engine engine(c, data, languages);
    tesseract::TessBaseAPI& api = engine.api();
    api.SetPageSegMode(tesseract::PSM_AUTO);
    // 日本語の文字の間に、余計な空白を入れない
    api.SetVariable("preserve_interword_spaces", "1");
    api.SetImage(pix->samples, pix->w, pix->h, pix->n, int(pix->stride));
    api.SetSourceResolution(dpi);
    struct Watch {
        const std::function<bool(int)>& progress;
        bool stopped = false;
    } watch{progress};
    tesseract::ETEXT_DESC monitor;
    monitor.cancel_this = &watch;
    monitor.cancel = [](void* w, int) { return static_cast<Watch*>(w)->stopped; };
    monitor.progress_callback2 = [](tesseract::ETEXT_DESC* m, int, int, int, int) {
        auto* w = static_cast<Watch*>(m->cancel_this);
        if (w->progress && !w->progress(m->progress))
            w->stopped = true;
        return false;
    };
    std::vector<OcrWord> words;
    if (api.Recognize(&monitor) != 0 || watch.stopped) {
        *stopped = watch.stopped;
        return words;
    }
    std::unique_ptr<tesseract::ResultIterator> it(api.GetIterator());
    const float k = 72.f / float(dpi);
    int line = -1;
    if (it)
        do {
            if (it->IsAtBeginningOf(tesseract::RIL_TEXTLINE))
                ++line;
            int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
            const std::unique_ptr<char[]> text(it->GetUTF8Text(tesseract::RIL_WORD));
            if (!text || !*text.get() || !it->BoundingBox(tesseract::RIL_WORD, &x0, &y0, &x1, &y1))
                continue;
            OcrWord w;
            w.text = text.get();
            w.text.erase(std::remove(w.text.begin(), w.text.end(), '\n'), w.text.end());
            const size_t first = w.text.find_first_not_of(' ');
            if (first == std::string::npos)
                continue;
            w.text = w.text.substr(first, w.text.find_last_not_of(' ') - first + 1);
            w.area = {float(x0) * k, float(y0) * k, float(x1) * k, float(y1) * k};
            w.confidence = it->Confidence(tesseract::RIL_WORD);
            tesseract::Orientation orientation;
            tesseract::WritingDirection direction;
            tesseract::TextlineOrder order;
            float angle = 0;
            it->Orientation(&orientation, &direction, &order, &angle);
            w.vertical = direction == tesseract::WRITING_DIRECTION_TOP_TO_BOTTOM;
            w.line = line;
            if (!words.empty() && words.back().line == line)
                words.back().spaceAfter = !isCjk(words.back().text) && !isCjk(w.text);
            words.push_back(std::move(w));
        } while (it->Next(tesseract::RIL_WORD));
    return words;
}

// 中心の周りに angle 度回した画像を作る。MuPDF の fz_deskew_pixmap は、白黒の画像で縦じまが入るため使わない
void turn(const fz_pixmap& from, fz_pixmap& to, double angle)
{
    const double r = angle * std::numbers::pi / 180, cs = std::cos(r), sn = std::sin(r);
    const double cx = from.w / 2., cy = from.h / 2.;
    const auto at = [&](int x, int y) -> double {
        return x < 0 || y < 0 || x >= from.w || y >= from.h ? 255 : from.samples[size_t(y) * size_t(from.stride) + size_t(x)];
    };
    for (int y = 0; y < to.h; ++y) {
        unsigned char* row = to.samples + size_t(y) * size_t(to.stride);
        for (int x = 0; x < to.w; ++x) {
            const double dx = x - cx, dy = y - cy;
            const double sx = cx + dx * cs - dy * sn, sy = cy + dx * sn + dy * cs;
            const int ix = int(std::floor(sx)), iy = int(std::floor(sy));
            const double fx = sx - ix, fy = sy - iy;
            row[x] = static_cast<unsigned char>((at(ix, iy) * (1 - fx) + at(ix + 1, iy) * fx) * (1 - fy)
                                                + (at(ix, iy + 1) * (1 - fx) + at(ix + 1, iy + 1) * fx) * fy + 0.5);
        }
    }
}

// 紙の地の色を場所ごとに調べて白にそろえ、小さな汚れを消す
void clean(fz_pixmap& pix, int dpi)
{
    const int tile = std::max(16, dpi / 5), columns = (pix.w + tile - 1) / tile, rows = (pix.h + tile - 1) / tile;
    const auto row = [&](int y) { return pix.samples + size_t(y) * size_t(pix.stride); };
    std::vector<float> paper(size_t(columns) * size_t(rows), 255);
    for (int ty = 0; ty < rows; ++ty)
        for (int tx = 0; tx < columns; ++tx) {
            int counts[256] = {}, total = 0;
            for (int y = ty * tile; y < std::min(pix.h, (ty + 1) * tile); ++y)
                for (int x = tx * tile; x < std::min(pix.w, (tx + 1) * tile); ++x, ++total)
                    ++counts[row(y)[x]];
            int level = 255;
            for (int left = total / 5; level > 0 && (left -= counts[level]) > 0;) // 明るい方から 2 割のところを、紙の色とみなす
                --level;
            // 暗すぎる場所は、写真や色の付いた帯なので触らない
            paper[size_t(ty * columns + tx)] = level < 130 ? 255.f : float(level);
        }
    for (int y = 0; y < pix.h; ++y) {
        const float fy = std::clamp((float(y) + 0.5f) / float(tile) - 0.5f, 0.f, float(rows - 1));
        const int y0 = int(fy), y1 = std::min(rows - 1, y0 + 1);
        unsigned char* line = row(y);
        for (int x = 0; x < pix.w; ++x) {
            const float fx = std::clamp((float(x) + 0.5f) / float(tile) - 0.5f, 0.f, float(columns - 1));
            const int x0 = int(fx), x1 = std::min(columns - 1, x0 + 1);
            const float u = fx - float(x0), v = fy - float(y0);
            const float white = (paper[size_t(y0 * columns + x0)] * (1 - u) + paper[size_t(y0 * columns + x1)] * u) * (1 - v)
                              + (paper[size_t(y1 * columns + x0)] * (1 - u) + paper[size_t(y1 * columns + x1)] * u) * v;
            line[x] = static_cast<unsigned char>(std::min(255.f, float(line[x]) * 255.f / white));
        }
    }
    // 薄い文字を濃くする。最も暗い 0.2% を黒に近づける
    size_t counts[256] = {};
    for (int y = 0; y < pix.h; ++y)
        for (int x = 0; x < pix.w; ++x)
            ++counts[row(y)[x]];
    int dark = 0;
    for (size_t left = size_t(pix.w) * size_t(pix.h) / 500, sum = 0; dark < 255 && (sum += counts[dark]) < left;)
        ++dark;
    if (dark > 60 && dark < 215)
        for (int y = 0; y < pix.h; ++y)
            for (int x = 0; x < pix.w; ++x)
                row(y)[x] = static_cast<unsigned char>(std::clamp((int(row(y)[x]) - dark) * 255 / (255 - dark), 0, 255));
    // 周りが白い、ごく小さな点を消す。「。」や濁点は、これより大きい
    const int reach = dpi >= 280 ? 2 : 1;
    for (int y = reach + 1; y < pix.h - reach - 1; ++y)
        for (int x = reach + 1; x < pix.w - reach - 1; ++x) {
            if (row(y)[x] > 170)
                continue;
            bool alone = true;
            for (int d = -reach - 1; d <= reach + 1 && alone; ++d)
                alone = row(y - reach - 1)[x + d] > 200 && row(y + reach + 1)[x + d] > 200 && row(y + d)[x - reach - 1] > 200 && row(y + d)[x + reach + 1] > 200;
            if (alone)
                for (int dy = -reach; dy <= reach; ++dy)
                    for (int dx = -reach; dx <= reach; ++dx)
                        row(y + dy)[x + dx] = 255;
        }
}

float average(const std::vector<OcrWord>& words)
{
    double sum = 0, weight = 0;
    for (const OcrWord& w : words) {
        sum += double(w.confidence) * double(w.text.size());
        weight += double(w.text.size());
    }
    return weight > 0 ? float(sum / weight) : 0;
}

// 手書きの文字を読み、words に入れる。自動のときは、印刷の文字として自信を持って読めたところは、そのまま残す。入れ替えた割合（0〜1）を返す
float readHandwriting(const fz_pixmap& pix, const OcrOptions& options, std::vector<OcrWord>& words, const std::function<bool(int)>& progress, bool* stopped)
{
    const GrayImage image{pix.samples, pix.w, pix.h, pix.stride};
    const std::vector<TextBox> boxes = options.hand->find(image);
    if (boxes.empty())
        return 0;
    const float k = 72.f / float(options.dpi);
    // 縦長の範囲が多ければ、縦書きのページ
    float tall = 0, wide = 0;
    for (const TextBox& b : boxes)
        (b.height > b.width * 1.5f ? tall : b.width > b.height * 1.5f ? wide : wide) += b.width * b.height;
    const bool page = options.direction == OcrDirection::Automatic ? tall > wide : options.direction == OcrDirection::Vertical;

    struct Line {
        TextBox box;
        std::vector<OcrWord> words;
    };
    std::vector<Line> lines;
    std::vector<char> gone(words.size());
    size_t letters = 0;
    for (size_t i = 0; i < boxes.size(); ++i) {
        if (progress && !progress(int(i * 100 / boxes.size()))) {
            *stopped = true;
            return 0;
        }
        const TextBox& b = boxes[i];
        std::vector<OcrWord> covered;
        std::vector<size_t> indexes;
        for (size_t n = 0; n < words.size(); ++n) {
            const float dx = (words[n].area.x0 + words[n].area.x1) / 2 / k - b.cx, dy = (words[n].area.y0 + words[n].area.y1) / 2 / k - b.cy;
            const float u = dx * std::cos(b.angle) + dy * std::sin(b.angle), v = dy * std::cos(b.angle) - dx * std::sin(b.angle);
            if (!gone[n] && std::fabs(u) < b.width / 2 && std::fabs(v) < b.height / 2) {
                covered.push_back(words[n]);
                indexes.push_back(n);
            }
        }
        const float printed = average(covered);
        if (printed >= 75)
            continue;
        const bool vertical = b.height > b.width * 1.5f || (page && b.width < b.height * 1.5f);
        Line line{b, {}};
        for (HandPiece& p : options.hand->read(image, b, vertical, !options.japanese)) {
            OcrWord w;
            w.text = std::move(p.text);
            w.area = {p.x0 * k, p.y0 * k, p.x1 * k, p.y1 * k};
            w.confidence = p.confidence;
            w.vertical = vertical;
            w.spaceAfter = p.spaceAfter;
            line.words.push_back(std::move(w));
        }
        // 図や汚れを文字と間違えたものは、自信が低い
        if (average(line.words) < std::max(45.f, printed))
            continue;
        for (const size_t n : indexes)
            gone[n] = 1;
        for (const OcrWord& w : line.words)
            letters += w.text.size();
        lines.push_back(std::move(line));
    }
    if (lines.empty())
        return 0;
    // 残した文字と合わせて、読む順に並べ直す
    size_t kept = 0;
    for (size_t n = 0, last = size_t(-1); n < words.size(); ++n) {
        if (gone[n])
            continue;
        if (last == size_t(-1) || words[last].line != words[n].line)
            lines.push_back({});
        lines.back().words.push_back(words[n]);
        kept += words[n].text.size();
        last = n;
    }
    const float share = float(letters) / float(letters + kept);
    for (Line& line : lines) {
        if (line.box.width > 0)
            continue;
        fz_rect area = line.words[0].area;
        for (const OcrWord& w : line.words)
            area = fz_union_rect(area, w.area);
        line.box = {(area.x0 + area.x1) / 2 / k, (area.y0 + area.y1) / 2 / k, (area.x1 - area.x0) / k, (area.y1 - area.y0) / k, 0};
        if (share > 0.5f && average(line.words) < 40) // 手書きのページで、印刷の文字として読んだ残りかす
            line.words.clear();
    }
    std::vector<TextBox> places;
    for (const Line& line : lines)
        places.push_back(line.box);
    words.clear();
    int number = 0;
    for (const size_t i : readingOrder(places, page)) {
        for (OcrWord& w : lines[i].words) {
            w.line = number;
            words.push_back(std::move(w));
        }
        ++number;
    }
    return share;
}

} // namespace

float OcrPage::confidence() const { return average(words); }

OcrPage recognize(const Document& document, int number, const OcrOptions& wanted, const std::function<bool(int)>& progress)
{
    OcrOptions options = wanted;
    if (options.dpi <= 0) {
        // 読み取りは、文字の高さが 20〜40 画素のときに最も正確。細かすぎると、見出しのような大きな文字を間違える
        options.dpi = 200;
        OcrPage page = recognize(document, number, options, progress);
        std::vector<float> sizes;
        for (const OcrWord& w : page.words)
            sizes.push_back(w.vertical ? w.area.x1 - w.area.x0 : w.area.y1 - w.area.y0);
        if (sizes.empty())
            return page;
        std::nth_element(sizes.begin(), sizes.begin() + std::ptrdiff_t(sizes.size() / 2), sizes.end());
        if (options.style == OcrStyle::Handwritten || (sizes[sizes.size() / 2] > 6.5f && page.confidence() > 70))
            return page;
        options.dpi = 300;
        OcrPage finer = recognize(document, number, options, progress);
        return finer.confidence() > page.confidence() ? finer : page;
    }
    fz_context* c = document.ctx();
    OcrPage result;
    PixmapHandle pix(c);
    const Image image = document.render(number, float(options.dpi));
    guard(c, [&] {
        pix.ref() = fz_new_pixmap(c, fz_device_gray(c), image.width, image.height, nullptr, 0);
        for (int y = 0; y < image.height; ++y) {
            const unsigned char* from = image.rgb.data() + size_t(y) * size_t(image.width) * 3;
            unsigned char* to = pix->samples + size_t(y) * size_t(pix->stride);
            for (int x = 0; x < image.width; ++x, from += 3)
                to[x] = static_cast<unsigned char>((from[0] * 77 + from[1] * 151 + from[2] * 28) >> 8);
        }
    });
    if (options.clean)
        clean(*pix.get(), options.dpi);
    if (options.deskew) {
        double skew = 0;
        guard(c, [&] { skew = fz_detect_skew(c, pix.get()); });
        if (std::fabs(skew) > 0.2 && std::fabs(skew) < 20) {
            PixmapHandle straight(c);
            guard(c, [&] { straight.ref() = fz_new_pixmap(c, fz_device_gray(c), pix->w, pix->h, nullptr, 0); });
            turn(*pix.get(), *straight.get(), skew);
            std::swap(pix.ref(), straight.ref());
            result.angle = float(skew);
        }
    }
    bool stopped = false;
    const bool handOnly = options.hand && options.style == OcrStyle::Handwritten, both = options.hand && options.style == OcrStyle::Automatic;
    if (handOnly) {
        readHandwriting(*pix.get(), options, result.words, progress, &stopped);
        if (stopped)
            result.words.clear();
        return result;
    }
    const std::string data = toUtf8(options.data);
    // 日本語の学習データは英数字も読める。英語のデータを混ぜると、漢字を英字と間違えることが増える
    const bool onlyVertical = options.japanese && options.direction == OcrDirection::Vertical;
    result.words = run(c, pix.get(), data, !options.japanese ? "eng" : onlyVertical ? "jpn_vert" : "jpn", options.dpi, progress, &stopped);
    // 横書きとしてうまく読めないときは、縦書きとして読み直し、良い方を使う
    if (!stopped && options.japanese && options.direction == OcrDirection::Automatic) {
        const auto upright = std::count_if(result.words.begin(), result.words.end(), [](const OcrWord& w) { return w.vertical; });
        if (average(result.words) < 75 || size_t(upright) * 2 > result.words.size()) {
            std::vector<OcrWord> other = run(c, pix.get(), data, "jpn_vert", options.dpi, progress, &stopped);
            if (average(other) > average(result.words) && other.size() * 3 > result.words.size())
                result.words = std::move(other);
        }
    }
    if (!stopped && both)
        readHandwriting(*pix.get(), options, result.words, progress, &stopped);
    if (stopped)
        result.words.clear();
    return result;
}

void addRecognizedText(Document& document, const std::map<int, OcrPage>& pages, const std::filesystem::path& font)
{
    const std::vector<PageSize> sizes = document.pageSizes();
    std::map<int, std::vector<TextPiece>> pieces;
    for (const auto& [number, page] : pages) {
        auto& out = pieces[number];
        const float cx = sizes[size_t(number)].width / 2, cy = sizes[size_t(number)].height / 2;
        const double r = double(page.angle) * std::numbers::pi / 180;
        const auto back = [&](fz_point p) { // 傾きを直す前の場所
            const float dx = p.x - cx, dy = p.y - cy;
            return fz_point{cx + float(dx * std::cos(r) - dy * std::sin(r)), cy + float(dx * std::sin(r) + dy * std::cos(r))};
        };
        for (size_t i = 0; i < page.words.size(); ++i) {
            const OcrWord& w = page.words[i];
            // 同じ行の高さをそろえる（単語ごとに大きさが変わると、選択がそろわない）
            fz_rect line = w.area;
            for (size_t k = i; k-- > 0 && page.words[k].line == w.line;)
                line = fz_union_rect(line, page.words[k].area);
            for (size_t k = i + 1; k < page.words.size() && page.words[k].line == w.line; ++k)
                line = fz_union_rect(line, page.words[k].area);
            TextPiece piece;
            piece.text = w.text + (w.spaceAfter ? " " : "");
            piece.vertical = w.vertical;
            piece.angle = w.vertical ? 0 : page.angle;
            const bool joined = i + 1 < page.words.size() && page.words[i + 1].line == w.line;
            if (w.vertical) {
                piece.size = std::max(2.f, line.x1 - line.x0);
                const float end = joined && page.words[i + 1].area.y0 > w.area.y0 && page.words[i + 1].area.y0 - w.area.y1 < piece.size * 1.5f
                                      ? page.words[i + 1].area.y0 : w.area.y1;
                piece.width = end - w.area.y0;
                piece.origin = back({line.x0, w.area.y0});
            } else {
                piece.size = std::max(2.f, (line.y1 - line.y0) * 0.95f);
                // 次の単語まで伸ばし、コピーしたときに余計な空白が入らないようにする
                const float end = joined && page.words[i + 1].area.x0 > w.area.x0 && page.words[i + 1].area.x0 - w.area.x1 < piece.size * 1.5f
                                      ? page.words[i + 1].area.x0 : w.area.x1;
                piece.width = end - w.area.x0;
                piece.origin = back({w.area.x0, line.y1 - (line.y1 - line.y0) * 0.12f});
            }
            if (piece.width > 0.5f)
                out.push_back(std::move(piece));
        }
    }
    std::erase_if(pieces, [](const auto& p) { return p.second.empty(); });
    if (!pieces.empty())
        addText(document, pieces, font, true);
}

} // namespace pagiseal::pdf
