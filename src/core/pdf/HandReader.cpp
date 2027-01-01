#include "core/pdf/HandReader.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <numbers>
#include <numeric>
#include <stdexcept>
#include <thread>

// 部品（ONNX Runtime）は、使うときに初めて読み込む。アプリの起動は遅くならない
#define ORT_API_MANUAL_INIT
#include <onnxruntime_cxx_api.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace pagiseal::pdf {

namespace {

// Windows には別の版の onnxruntime.dll が入っていることがあるため、必ず場所を指定して読み込む。読み込んだあとは、終わるまで残す
void loadRuntime(const std::filesystem::path& file)
{
    static const OrtApi* api = nullptr;
    if (api)
        return;
    // 部品に、使い方の記録を送る機能が入っていても動かさない（同梱するものは、その機能を外してビルドしている）
#ifdef _WIN32
    _wputenv_s(L"ORT_DISABLE_TELEMETRY", L"1");
#else
    setenv("ORT_DISABLE_TELEMETRY", "1", 1);
#endif
    using GetBase = const OrtApiBase*(ORT_API_CALL*)();
#ifdef _WIN32
    const HMODULE library = LoadLibraryExW(file.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    const auto base = library ? reinterpret_cast<GetBase>(reinterpret_cast<void*>(GetProcAddress(library, "OrtGetApiBase"))) : nullptr;
#else
    void* library = dlopen(file.c_str(), RTLD_NOW | RTLD_LOCAL);
    const auto base = library ? reinterpret_cast<GetBase>(dlsym(library, "OrtGetApiBase")) : nullptr;
#endif
    const OrtApi* found = base ? base()->GetApi(ORT_API_VERSION) : nullptr;
    if (!found)
        throw std::runtime_error("手書きの文字を読む部品を読み込めません");
    Ort::InitApi(found);
    api = found;
}

Ort::SessionOptions sessionOptions()
{
    Ort::SessionOptions options;
    // ほかの作業のじゃまをしないように、使う CPU を控えめにする
    options.SetIntraOpNumThreads(int(std::clamp(std::thread::hardware_concurrency() / 2, 1u, 4u)));
    options.SetInterOpNumThreads(1);
    options.AddConfigEntry("session.intra_op.allow_spinning", "0");
    options.SetGraphOptimizationLevel(ORT_ENABLE_ALL);
    options.SetLogSeverityLevel(ORT_LOGGING_LEVEL_ERROR);
    return options;
}

float sample(const GrayImage& image, float x, float y)
{
    x = std::clamp(x, 0.f, float(image.width - 1));
    y = std::clamp(y, 0.f, float(image.height - 1));
    const int x0 = int(x), y0 = int(y), x1 = std::min(x0 + 1, image.width - 1), y1 = std::min(y0 + 1, image.height - 1);
    const float u = x - float(x0), v = y - float(y0);
    const unsigned char *a = image.data + y0 * image.stride, *b = image.data + y1 * image.stride;
    return (float(a[x0]) * (1 - u) + float(a[x1]) * u) * (1 - v) + (float(b[x0]) * (1 - u) + float(b[x1]) * u) * v;
}

struct Point {
    float x, y;
};

// 点の集まりを囲む、面積が最小の長方形
TextBox smallestBox(std::vector<Point> points)
{
    std::sort(points.begin(), points.end(), [](Point a, Point b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
    std::vector<Point> hull;
    for (int pass = 0; pass < 2; ++pass) {
        const size_t start = hull.size();
        for (const Point p : points) {
            while (hull.size() >= start + 2) {
                const Point a = hull[hull.size() - 2], b = hull.back();
                if ((b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x) > 0)
                    break;
                hull.pop_back();
            }
            hull.push_back(p);
        }
        hull.pop_back();
        std::reverse(points.begin(), points.end());
    }
    TextBox best;
    float area = -1;
    for (size_t i = 0; i < hull.size(); ++i) {
        const Point a = hull[i], b = hull[(i + 1) % hull.size()];
        float angle = std::atan2(b.y - a.y, b.x - a.x);
        constexpr float quarter = std::numbers::pi_v<float> / 2;
        angle -= quarter * std::round(angle / quarter);
        const float cs = std::cos(angle), sn = std::sin(angle);
        float u0 = 1e9f, u1 = -1e9f, v0 = 1e9f, v1 = -1e9f;
        for (const Point p : hull) {
            const float u = p.x * cs + p.y * sn, v = p.y * cs - p.x * sn;
            u0 = std::min(u0, u), u1 = std::max(u1, u), v0 = std::min(v0, v), v1 = std::max(v1, v);
        }
        if (area < 0 || (u1 - u0) * (v1 - v0) < area) {
            area = (u1 - u0) * (v1 - v0);
            const float u = (u0 + u1) / 2, v = (v0 + v1) / 2;
            best = {u * cs - v * sn, u * sn + v * cs, u1 - u0, v1 - v0, angle};
        }
    }
    return best;
}

// 文字の一覧にある文字を、1 文字ずつに分ける
std::vector<std::string> charactersOf(const std::filesystem::path& file)
{
    std::ifstream in(file, std::ios::binary);
    const std::string all{std::istreambuf_iterator<char>(in), {}};
    std::vector<std::string> out;
    for (const char ch : all)
        if ((static_cast<unsigned char>(ch) & 0xC0) == 0x80 && !out.empty())
            out.back() += ch;
        else
            out.emplace_back(1, ch);
    return out;
}

constexpr int kStrip = 48;           // 行を切り出すときの高さ
constexpr int kInputWidth = 384, kInputHeight = 24; // 読み取るモデルに渡す大きさ
constexpr float kLongest = 12;       // 1 度に読む長さ（高さの何倍か）。長すぎると、読み落とす

} // namespace

struct HandReader::Impl {
    Ort::Env env{nullptr};
    Ort::Session finder{nullptr}, reader{nullptr};
    std::vector<std::string> characters;
    Ort::MemoryInfo memory{nullptr};

    std::vector<Ort::Value> run(Ort::Session& session, std::vector<float>& input, const std::array<int64_t, 4>& shape)
    {
        Ort::AllocatorWithDefaultOptions allocator;
        const auto in = session.GetInputNameAllocated(0, allocator), out = session.GetOutputNameAllocated(0, allocator);
        const char *inputs[] = {in.get()}, *outputs[] = {out.get()};
        const Ort::Value value = Ort::Value::CreateTensor<float>(memory, input.data(), input.size(), shape.data(), shape.size());
        return session.Run(Ort::RunOptions{nullptr}, inputs, &value, 1, outputs, 1);
    }
};

HandReader::HandReader(const std::filesystem::path& folder, const std::filesystem::path& runtime)
{
    loadRuntime(runtime);
    m = std::make_unique<Impl>();
    m->characters = charactersOf(folder / "chars.txt");
    m->env = Ort::Env(ORT_LOGGING_LEVEL_ERROR, "PagiSeal");
    m->env.DisableTelemetryEvents(); // 使い方の記録を残さない
    m->finder = Ort::Session(m->env, (folder / "find.ort").c_str(), sessionOptions());
    m->reader = Ort::Session(m->env, (folder / "read.ort").c_str(), sessionOptions());
    m->memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
}

HandReader::~HandReader() = default;

std::vector<TextBox> HandReader::find(const GrayImage& image)
{
    const float longer = float(std::max(image.width, image.height));
    const float scale = std::min(1.f, std::clamp(longer * 0.68f, 1600.f, 2400.f) / longer);
    const auto fit = [&](int size) { return std::max(1, int(std::lround(float(size) * scale / 32))) * 32; }; // 32 の倍数で渡す決まり
    const int w = fit(image.width), h = fit(image.height);
    const float kx = float(image.width) / float(w), ky = float(image.height) / float(h);
    std::vector<float> input(size_t(w) * size_t(h) * 3);
    constexpr float mean[] = {0.485f, 0.456f, 0.406f}, deviation[] = {0.229f, 0.224f, 0.225f};
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const float v = sample(image, (float(x) + 0.5f) * kx - 0.5f, (float(y) + 0.5f) * ky - 0.5f) / 255;
            for (size_t c = 0; c < 3; ++c)
                input[(c * size_t(h) + size_t(y)) * size_t(w) + size_t(x)] = (v - mean[c]) / deviation[c];
        }
    const std::vector<Ort::Value> result = m->run(m->finder, input, {1, 3, h, w});
    const float* map = result[0].GetTensorData<float>(); // 場所ごとの、文字らしさ

    std::vector<TextBox> boxes;
    std::vector<char> seen(size_t(w) * size_t(h));
    std::vector<int> stack;
    for (int start = 0; start < w * h; ++start) {
        if (seen[size_t(start)] || map[start] <= 0.2f)
            continue;
        std::vector<Point> edge;
        double sum = 0;
        size_t count = 0;
        seen[size_t(start)] = 1;
        stack.assign(1, start);
        while (!stack.empty()) {
            const int at = stack.back(), x = at % w, y = at / w;
            stack.pop_back();
            sum += double(map[at]);
            ++count;
            bool border = false;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int nx = x + dx, ny = y + dy, next = ny * w + nx;
                    if (nx < 0 || ny < 0 || nx >= w || ny >= h || map[next] <= 0.2f) {
                        border = true;
                    } else if (!seen[size_t(next)]) {
                        seen[size_t(next)] = 1;
                        stack.push_back(next);
                    }
                }
            if (border)
                edge.push_back({float(x), float(y)});
        }
        if (count < 12 || sum / double(count) < 0.45)
            continue;
        TextBox b = smallestBox(std::move(edge));
        if (std::min(b.width, b.height) < 3)
            continue;
        // モデルは文字の芯の部分だけを示すので、文字の全体が入るように広げる
        const float grow = b.width * b.height * 1.4f / (b.width + b.height);
        b.width = (b.width + grow) * kx;
        b.height = (b.height + grow) * ky;
        b.cx *= kx;
        b.cy *= ky;
        boxes.push_back(b);
    }
    return boxes;
}

std::vector<HandPiece> HandReader::read(const GrayImage& image, const TextBox& box, bool vertical, bool latinOnly)
{
    // 読む方向に沿って、まっすぐな帯を切り出す。縦書きは、左に倒した形にする
    const float cs = std::cos(box.angle), sn = std::sin(box.angle);
    const Point along = vertical ? Point{-sn, cs} : Point{cs, sn}, down = vertical ? Point{-cs, -sn} : Point{-sn, cs};
    const float length = vertical ? box.height : box.width, thickness = std::max(1.f, vertical ? box.width : box.height);
    const float step = thickness / kStrip;
    const int w = std::clamp(int(length / step), 8, 20000), fine = std::clamp(int(std::ceil(step)), 1, 4);
    std::vector<float> strip(size_t(w) * kStrip);
    for (int y = 0; y < kStrip; ++y)
        for (int x = 0; x < w; ++x) {
            float sum = 0;
            for (int j = 0; j < fine; ++j)
                for (int i = 0; i < fine; ++i) {
                    const float u = (float(x) + (float(i) + 0.5f) / float(fine)) * step - length / 2;
                    const float v = (float(y) + (float(j) + 0.5f) / float(fine)) * step - thickness / 2;
                    sum += sample(image, box.cx + along.x * u + down.x * v - 0.5f, box.cy + along.y * u + down.y * v - 0.5f);
                }
            strip[size_t(y) * size_t(w) + size_t(x)] = sum / float(fine * fine);
        }

    // 長い行は、文字のすき間で区切る
    std::vector<int> cuts{0};
    std::vector<bool> spaces;
    const int parts = int(std::ceil(float(w) / (kStrip * kLongest)));
    if (parts > 1) {
        std::vector<float> ink(size_t(w), 0);
        const float white = *std::max_element(strip.begin(), strip.end());
        for (int x = 0; x < w; ++x)
            for (int y = 0; y < kStrip; ++y)
                ink[size_t(x)] = std::max(ink[size_t(x)], white - strip[size_t(y) * size_t(w) + size_t(x)]);
        const float most = std::max(1.f, *std::max_element(ink.begin(), ink.end()));
        for (int i = 1; i < parts; ++i) {
            const int target = int(int64_t(w) * i / parts), reach = kStrip * 6 / 5;
            const int from = std::max(cuts.back() + kStrip, target - reach), to = std::min(w - kStrip / 2, target + reach);
            int best = target;
            float least = 1e9f;
            for (int x = from; x < to; ++x) {
                float cost = 0;
                for (int d = -4; d < 4; ++d)
                    cost += ink[size_t(std::clamp(x + d, 0, w - 1))] / 8;
                cost += float(std::abs(x - target)) * most * 0.05f / float(reach);
                if (cost < least)
                    least = cost, best = x;
            }
            int left = best, right = best;
            while (left > 0 && ink[size_t(left - 1)] < most * 0.25f)
                --left;
            while (right < w && ink[size_t(right)] < most * 0.25f)
                ++right;
            cuts.push_back(best);
            spaces.push_back(right - left >= kStrip / 5);
        }
    }
    cuts.push_back(w);
    spaces.push_back(false);

    std::vector<HandPiece> out;
    std::vector<float> input(size_t(3) * kInputHeight * kInputWidth);
    for (size_t part = 0; part + 1 < cuts.size(); ++part) {
        const int from = cuts[part], size = cuts[part + 1] - from;
        if (size < 2)
            continue;
        const float ratio = float(size) / kInputWidth;
        for (int y = 0; y < kInputHeight; ++y)
            for (int x = 0; x < kInputWidth; ++x) {
                // 横に縮めるときは平均、伸ばすときは間を補う
                const float a = (float(x) + 0.5f) * ratio - 0.5f;
                const int n = std::max(1, int(std::ceil(ratio)));
                float sum = 0;
                for (int i = 0; i < n; ++i) {
                    const float at = std::clamp(a + ((float(i) + 0.5f) / float(n) - 0.5f) * (n > 1 ? ratio : 0.f), 0.f, float(size - 1));
                    const int x0 = int(at), x1 = std::min(x0 + 1, size - 1);
                    for (int row = y * 2; row < y * 2 + 2; ++row) {
                        const float* line = strip.data() + size_t(row) * size_t(w) + from;
                        sum += line[x0] + (line[x1] - line[x0]) * (at - float(x0));
                    }
                }
                const float value = sum / float(n * 2) / 127.5f - 1;
                for (size_t c = 0; c < 3; ++c)
                    input[(c * kInputHeight + size_t(y)) * kInputWidth + size_t(x)] = value;
            }
        const std::vector<Ort::Value> result = m->run(m->reader, input, {1, 3, kInputHeight, kInputWidth});
        const auto shape = result[0].GetTensorTypeAndShapeInfo().GetShape();
        if (shape.size() != 3 || size_t(shape[2]) != m->characters.size() + 1)
            throw std::runtime_error("手書きの文字を読むデータが壊れています");
        const float* scores = result[0].GetTensorData<float>();
        HandPiece piece;
        double sure = 0;
        int letters = 0;
        for (int64_t i = 0; i < shape[1]; ++i, scores += shape[2]) {
            size_t best = 0; // 0 は、終わりの印
            for (size_t k = 1; k < size_t(shape[2]); ++k)
                if (scores[k] > scores[best] && (!latinOnly || m->characters[k - 1].size() == 1))
                    best = k;
            if (best == 0)
                break;
            double total = 0;
            for (size_t k = 0; k < size_t(shape[2]); ++k)
                total += std::exp(double(scores[k] - scores[best]));
            sure += 100 / total;
            ++letters;
            piece.text += m->characters[best - 1];
        }
        const size_t first = piece.text.find_first_not_of(' ');
        if (first == std::string::npos)
            continue;
        piece.text = piece.text.substr(first, piece.text.find_last_not_of(' ') - first + 1);
        piece.confidence = float(sure / letters);
        piece.spaceAfter = spaces[part];
        const float middle = (float(from) + float(size) / 2) * step - length / 2, half = float(size) * step / 2;
        const float x = box.cx + along.x * middle, y = box.cy + along.y * middle;
        const float rx = vertical ? thickness / 2 : half, ry = vertical ? half : thickness / 2;
        piece.x0 = x - rx, piece.y0 = y - ry, piece.x1 = x + rx, piece.y1 = y + ry;
        out.push_back(std::move(piece));
    }
    return out;
}

namespace {

struct Span { // 横書きに置きかえたときの範囲
    size_t index;
    float x0, y0, x1, y1;
    float height() const { return y1 - y0; }
};

void sortSpans(std::vector<Span> spans, std::vector<size_t>& out, int depth = 0)
{
    if (spans.size() < 2 || depth > 200) {
        for (const Span& s : spans)
            out.push_back(s.index);
        return;
    }
    std::vector<float> heights;
    for (const Span& s : spans)
        heights.push_back(s.height());
    std::nth_element(heights.begin(), heights.begin() + std::ptrdiff_t(heights.size() / 2), heights.end());
    const float typical = heights[heights.size() / 2];
    const auto split = [&](size_t at) {
        std::vector<Span> rest(spans.begin() + std::ptrdiff_t(at), spans.end());
        spans.resize(at);
        sortSpans(std::move(spans), out, depth + 1);
        sortSpans(std::move(rest), out, depth + 1);
    };
    // 上から下まで通る広いすき間があり、両側に何行かあれば、段組みとみなす
    std::sort(spans.begin(), spans.end(), [](const Span& a, const Span& b) { return a.x0 < b.x0; });
    float end = spans[0].x1;
    for (size_t i = 1; i < spans.size(); ++i) {
        if (spans[i].x0 - end > typical && i >= 3 && spans.size() - i >= 3)
            return split(i);
        end = std::max(end, spans[i].x1);
    }
    // 次に、いちばん広い横のすき間で、上下に分ける
    std::sort(spans.begin(), spans.end(), [](const Span& a, const Span& b) { return a.y0 < b.y0; });
    end = spans[0].y1;
    size_t at = 0;
    float widest = 0;
    for (size_t i = 1; i < spans.size(); ++i) {
        if (spans[i].y0 - end > widest)
            widest = spans[i].y0 - end, at = i;
        end = std::max(end, spans[i].y1);
    }
    if (at)
        return split(at);
    // 分けられないところは、高さが重なるものを同じ行として、左から並べる
    std::sort(spans.begin(), spans.end(), [](const Span& a, const Span& b) { return a.y0 + a.y1 < b.y0 + b.y1; });
    for (size_t i = 0; i < spans.size();) {
        const float middle = (spans[i].y0 + spans[i].y1) / 2, reach = spans[i].height() / 2;
        size_t n = i + 1;
        while (n < spans.size() && (spans[n].y0 + spans[n].y1) / 2 - middle < reach)
            ++n;
        std::sort(spans.begin() + std::ptrdiff_t(i), spans.begin() + std::ptrdiff_t(n), [](const Span& a, const Span& b) { return a.x0 < b.x0; });
        for (; i < n; ++i)
            out.push_back(spans[i].index);
    }
}

} // namespace

std::vector<size_t> readingOrder(const std::vector<TextBox>& boxes, bool vertical)
{
    std::vector<Span> spans;
    for (size_t i = 0; i < boxes.size(); ++i) {
        const TextBox& b = boxes[i];
        // となりの行とのわずかな重なりで、分けられなくならないように、少し細くする
        const float w = b.width / 2 * (vertical ? 0.7f : 1.f), h = b.height / 2 * (vertical ? 1.f : 0.7f);
        if (vertical)
            spans.push_back({i, b.cy - h, -b.cx - w, b.cy + h, -b.cx + w});
        else
            spans.push_back({i, b.cx - w, b.cy - h, b.cx + w, b.cy + h});
    }
    std::vector<size_t> out;
    sortSpans(std::move(spans), out);
    return out;
}

} // namespace pagiseal::pdf
