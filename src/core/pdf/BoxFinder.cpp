#include "core/pdf/BoxFinder.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace pagiseal::pdf {

namespace {

constexpr float kScale = 4;       // 1 pt あたりの画素
constexpr int kSide = 300;        // 調べる範囲の 1 辺（画素）
constexpr float kSmallest = 4;    // 枠の 1 辺（pt）
constexpr float kLargest = 60;
constexpr int kContrast = 40;     // 地の色と枠の線の、明るさの差
constexpr double kFilled = 0.7;   // 枠の範囲のうち、地の色が占める割合（丸い枠は 0.79）

struct Found {
    int left, top, right, bottom;
};

// start とつながっている地の部分を調べ、範囲の端に届かなければ、枠で囲まれている
std::optional<Found> enclosed(const std::vector<unsigned char>& light, int sx, int sy)
{
    const auto at = [&](int x, int y) { return int(light[size_t(y) * kSide + size_t(x)]); };
    const int ground = at(sx, sy);
    std::vector<char> seen(light.size());
    std::vector<std::pair<int, int>> open{{sx, sy}};
    seen[size_t(sy) * kSide + size_t(sx)] = 1;
    Found f{sx, sy, sx, sy};
    size_t count = 0;
    while (!open.empty()) {
        const auto [x, y] = open.back();
        open.pop_back();
        ++count;
        if (x == 0 || y == 0 || x == kSide - 1 || y == kSide - 1)
            return std::nullopt;
        f = {std::min(f.left, x), std::min(f.top, y), std::max(f.right, x), std::max(f.bottom, y)};
        for (const auto& [nx, ny] : {std::pair(x - 1, y), std::pair(x + 1, y), std::pair(x, y - 1), std::pair(x, y + 1)}) {
            char& s = seen[size_t(ny) * kSide + size_t(nx)];
            if (!s && std::abs(at(nx, ny) - ground) < kContrast) {
                s = 1;
                open.emplace_back(nx, ny);
            }
        }
    }
    const double w = f.right - f.left + 1, h = f.bottom - f.top + 1;
    const double small = std::min(w, h) / kScale, large = std::max(w, h) / kScale;
    if (small < kSmallest || large > kLargest || large > small * 4 || double(count) < w * h * kFilled)
        return std::nullopt;
    return f;
}

} // namespace

std::optional<fz_rect> findBox(const Document& document, int page, fz_point at)
{
    const int left = int(std::lround(at.x * kScale)) - kSide / 2, top = int(std::lround(at.y * kScale)) - kSide / 2;
    std::vector<unsigned char> rgb(size_t(kSide) * kSide * 3, 255), light(size_t(kSide) * kSide);
    if (!document.renderArea(page, {kScale, 0, left, top, kSide, kSide}, rgb.data(), kSide * 3))
        return std::nullopt;
    for (size_t i = 0; i < light.size(); ++i)
        light[i] = (unsigned char)((rgb[i * 3] * 30 + rgb[i * 3 + 1] * 59 + rgb[i * 3 + 2] * 11) / 100);
    // 線の上や、枠のすぐ外を押したときのために、まわりも試す
    constexpr int c = kSide / 2, d = int(2.5f * kScale);
    for (const auto& [dx, dy] : {std::pair(0, 0), std::pair(-d, 0), std::pair(d, 0), std::pair(0, -d), std::pair(0, d), std::pair(-d, -d), std::pair(d, -d), std::pair(-d, d), std::pair(d, d)})
        if (const auto f = enclosed(light, c + dx, c + dy))
            return fz_rect{float(left + f->left) / kScale, float(top + f->top) / kScale, float(left + f->right + 1) / kScale, float(top + f->bottom + 1) / kScale};
    return std::nullopt;
}

} // namespace pagiseal::pdf
