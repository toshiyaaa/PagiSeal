#include "core/stamp/StampTemplate.h"

#include "core/stamp/MarkSpec.h"
#include "core/stamp/DateText.h"
#include "core/stamp/GlyphPath.h"

#include <QBuffer>
#include <QFont>
#include <QJsonArray>
#include <QRandomGenerator>
#include <QRegularExpression>

#include <algorithm>
#include <mutex>
#include <cmath>
#include <functional>

namespace pagiseal::stamp {

namespace {

constexpr int kVersion = 1;

const char* const kShapes[] = {"circle", "oval", "square", "rectangle", "round-rectangle", "circle-date", "plain", "image"};
const char* const kBorders[] = {"single", "double", "none"};

template <size_t N>
int indexOf(const char* const (&names)[N], const QString& name, int fallback)
{
    for (size_t i = 0; i < N; ++i)
        if (name == QLatin1String(names[i]))
            return int(i);
    return fallback;
}

QFont fontOf(const StampTemplate& s)
{
    QFont f(s.font);
    f.setPixelSize(int(kEm));
    f.setBold(s.bold);
    f.setHintingPreference(QFont::PreferNoHinting);
    return f;
}

// 1 行の横書きを cell に収める（中央ぞろえ。長いときだけ横を縮める）
void addLine(QPainterPath& out, const QString& text, const QFont& font, const QRectF& cell, bool spread)
{
    double advance = 0;
    const QPainterPath p = outline(text, font, &advance);
    const double scale = cell.height() / kEm;
    double width = advance * scale;
    double sx = scale;
    if (width > cell.width()) {
        sx = cell.width() / advance;
        width = cell.width();
    }
    // 2〜4 文字の短い語は、文字の間を空けて枠に合わせる
    const QStringList letters = [&] {
        QStringList l;
        for (const char32_t c : text.toStdU32String())
            l << QString::fromUcs4(&c, 1);
        return l;
    }();
    if (spread && letters.size() >= 2 && letters.size() <= 4 && width < cell.width() * 0.8) {
        const double size = cell.height();
        const double gap = std::min((cell.width() * 0.9 - size * letters.size()) / (letters.size() - 1), size * 0.6);
        if (gap > 0) {
            double x = cell.center().x() - (size * letters.size() + gap * (letters.size() - 1)) / 2;
            for (const QString& l : letters) {
                addGlyph(out, l, font, {x, cell.y(), size, size}, false);
                x += size + gap;
            }
            return;
        }
    }
    QTransform t;
    t.translate(cell.center().x() - width / 2, cell.y());
    t.scale(sx, scale);
    out.addPath(t.map(p));
}

QStringList split(const QString& text)
{
    QStringList letters;
    for (const char32_t c : text.toStdU32String())
        if (c > 0x20 && c != 0x3000)
            letters << QString::fromUcs4(&c, 1);
    return letters;
}

// 縦書きで右の列から並べる。columns は各列の文字数、cellsOf は列ごとの枠
void addColumns(QPainterPath& out, const QStringList& letters, const QFont& font, const std::vector<int>& columns,
                const std::function<QRectF(int)>& columnArea)
{
    int index = 0;
    for (int c = 0; c < int(columns.size()); ++c) {
        const QRectF area = columnArea(c);
        const int n = columns[size_t(c)];
        for (int i = 0; i < n && index < letters.size(); ++i, ++index) {
            const double h = area.height() / n;
            QRectF cell(area.x(), area.y() + h * i, area.width(), h);
            // 文字どうしが付かないよう、わずかに縮める
            cell = QRectF(cell.x() + cell.width() * 0.02, cell.y() + cell.height() * 0.02, cell.width() * 0.96, cell.height() * 0.96);
            addGlyph(out, letters[index], font, cell, true);
        }
    }
}

// 丸印・小判印の名前
void addName(QPainterPath& out, const QString& text, const QFont& font, const QRectF& inner)
{
    const QStringList letters = split(text);
    const int n = int(letters.size());
    if (n == 0)
        return;
    const double w = inner.width(), h = inner.height();
    if (n <= 3) {
        static constexpr double kWidth[] = {0.74, 0.6, 0.5};
        const double cw = w * kWidth[n - 1];
        const double ch = h * std::sqrt(std::max(0.2, 1 - std::pow(cw / w, 2))) * 1.04;
        // 文字が縦長になりすぎないようにする
        const double height = std::min(ch, cw * n * 1.25);
        addColumns(out, letters, font, {n}, [&](int) {
            return QRectF(inner.center().x() - cw / 2, inner.center().y() - height / 2, cw, height);
        });
        return;
    }
    const int right = (n + 1) / 2;
    const double cw = w * (n <= 4 ? 0.41 : 0.37);
    const double full = h * std::sqrt(std::max(0.2, 1 - std::pow(2 * cw / w, 2))) * 1.04;
    const double height = std::min(full, cw * right * 1.25);
    addColumns(out, letters, font, {right, n - right}, [&](int c) {
        return QRectF(inner.center().x() - (c == 0 ? 0 : cw), inner.center().y() - height / 2, cw, height);
    });
}

// 角印：右の列から縦書き
void addSeal(QPainterPath& out, const QString& text, const QFont& font, const QRectF& inner)
{
    const QStringList letters = split(text);
    const int n = int(letters.size());
    if (n == 0)
        return;
    const int columns = std::max(1, int(std::lround(std::sqrt(double(n)) + 0.2)));
    std::vector<int> counts;
    const int most = (n + columns - 1) / columns;
    for (int left = n; left > 0; left -= most)
        counts.push_back(std::min(most, left));
    const double cw = inner.width() / double(counts.size());
    addColumns(out, letters, font, counts, [&](int c) {
        return QRectF(inner.right() - cw * (c + 1), inner.y(), cw, inner.height());
    });
}

void addRing(Drawing& d, const StampTemplate& s, const QRectF& outer, double width)
{
    QPainterPath ring;
    ring.setFillRule(Qt::OddEvenFill);
    const auto add = [&](double inset) {
        const QRectF r = outer.adjusted(inset, inset, -inset, -inset);
        switch (s.shape) {
        case Shape::Circle:
        case Shape::DateCircle:
        case Shape::Oval: ring.addEllipse(r); break;
        case Shape::RoundRectangle: {
            const double radius = std::max(0.0, std::min(outer.width(), outer.height()) * 0.16 - inset);
            ring.addRoundedRect(r, radius, radius);
            break;
        }
        case Shape::Square: {
            const double radius = std::max(0.0, outer.width() * 0.04 - inset);
            ring.addRoundedRect(r, radius, radius);
            break;
        }
        default: ring.addRect(r); break;
        }
    };
    add(0);
    add(width);
    if (s.border == Border::Double) {
        add(width * 2);
        add(width * 2.6);
    }
    d.shapes.push_back({ring, s.color, {}, 0});
}

// 丸の中を横線で分けた日付印
void addDateCircle(Drawing& d, const StampTemplate& s, const QStringList& rows, const QFont& font, const QRectF& inner,
                   double line)
{
    const double r = inner.width() / 2;
    const QPointF c = inner.center();
    const auto halfWidth = [&](double y) { return std::sqrt(std::max(0.0, r * r - y * y)); };
    const auto text = [&](QPainterPath& out, const QString& t, double y, double height) {
        const double edge = std::max(std::abs(y - height / 2), std::abs(y + height / 2));
        const double w = halfWidth(edge) * 2 * 0.95;
        addLine(out, t, font, {c.x() - w / 2, c.y() + y - height / 2, w, height}, false);
    };
    QPainterPath letters;
    letters.setFillRule(Qt::WindingFill);
    std::vector<double> chords;
    if (rows.size() >= 3) {
        chords = {-0.33 * r, 0.33 * r};
        text(letters, rows[0], -0.62 * r, 0.44 * r);
        text(letters, rows[1], 0, 0.46 * r);
        text(letters, rows[2], 0.62 * r, 0.42 * r);
    } else if (rows.size() == 2) {
        chords = {0.12 * r};
        text(letters, rows[0], -0.38 * r, 0.66 * r);
        text(letters, rows[1], 0.46 * r, 0.44 * r);
    } else if (rows.size() == 1) {
        text(letters, rows[0], 0, 0.7 * r);
    }
    QPainterPath lines;
    lines.setFillRule(Qt::WindingFill);
    for (const double y : chords)
        lines.addRect(QRectF(c.x() - halfWidth(y) - line * 0.3, c.y() + y - line * 0.35, (halfWidth(y) + line * 0.3) * 2, line * 0.7));
    d.shapes.push_back({lines, s.color, {}, 0});
    d.shapes.push_back({letters, s.color, {}, 0});
}

// 横書きの行を、上から並べる
void addRows(QPainterPath& out, const std::vector<std::pair<QString, double>>& rows, const QFont& font, const QRectF& inner)
{
    double total = 0;
    for (const auto& [text, scale] : rows)
        total += scale;
    if (total <= 0)
        return;
    double y = inner.y();
    for (const auto& [text, scale] : rows) {
        const double h = inner.height() * scale / total;
        const double gap = rows.size() > 1 ? h * 0.08 : 0;
        addLine(out, text, font, {inner.x(), y + gap, inner.width(), h - gap * 2}, rows.size() == 1 || scale > 1.2);
        y += h;
    }
}

// 縦書きの行を、右から並べる。長いときだけ縦を縮める
void addTallRows(QPainterPath& out, const std::vector<std::pair<QString, double>>& rows, const QFont& font, const QRectF& inner)
{
    double total = 0;
    for (const auto& [text, scale] : rows)
        total += scale;
    double x = inner.right();
    for (const auto& [text, scale] : rows) {
        const double w = inner.width() * scale / total, side = w * (rows.size() > 1 ? 0.84 : 1);
        x -= w;
        const VerticalLayout layout = layoutVertical(text, 0, true);
        // 短い語は、文字の間を空けて枠に合わせる
        const double step = std::min(inner.height() / layout.rows, side * (layout.rows <= 4 ? 1.6 : 1));
        const double high = std::min(side, step), top = inner.center().y() - step * layout.rows / 2 + (step - high) / 2;
        for (const VerticalLayout::Cell& cell : layout.cells)
            addGlyph(out, text.mid(cell.index, cell.length), font, {x + (w - side) / 2, top + step * cell.row, side, high}, true);
    }
}

QPainterPath wornHoles(const StampTemplate& s, const QSizeF& size)
{
    QPainterPath holes;
    if (s.worn <= 0)
        return holes;
    holes.setFillRule(Qt::WindingFill);
    QRandomGenerator random(quint32(qHash(s.id + s.name, size_t(7))));
    const double unit = std::min(size.width(), size.height());
    const int count = int(s.worn * 260);
    for (int i = 0; i < count; ++i) {
        const double w = unit * (0.004 + 0.022 * std::pow(random.generateDouble(), 2));
        holes.addEllipse(QPointF(random.generateDouble() * size.width(), random.generateDouble() * size.height()), w,
                         w * (0.5 + random.generateDouble()));
    }
    return holes.simplified();
}

} // namespace

bool StampTemplate::uses(const QString& item) const
{
    for (const Row& r : rows)
        if (r.text.contains(u'{' + item))
            return true;
    return false;
}

QJsonObject StampTemplate::toJson() const
{
    QJsonArray lines;
    for (const Row& r : rows)
        lines.append(QJsonObject{{"text", r.text}, {"scale", r.scale}});
    QJsonObject o{{"format", "stamp-template"},
                  {"version", kVersion},
                  {"id", id},
                  {"name", name},
                  {"category", category},
                  {"shape", kShapes[int(shape)]},
                  {"size_mm", QJsonObject{{"w", width}, {"h", height}}},
                  {"color", color.name()},
                  {"opacity", opacity},
                  {"border", QJsonObject{{"style", kBorders[int(border)]}, {"width_mm", borderWidth}}},
                  {"font", font},
                  {"bold", bold},
                  {"vertical", vertical},
                  {"worn", worn},
                  {"rows", lines}};
    if (!image.isEmpty())
        o.insert("image_png", QString::fromLatin1(image.toBase64()));
    return o;
}

// 動かしている間は同じ画像を何度も描くので、直前に復号したものを覚えておく
static QImage decoded(const QByteArray& file)
{
    static std::mutex mutex;
    static std::vector<std::pair<QByteArray, QImage>> kept; // 新しく使った順
    std::lock_guard lock(mutex);
    const auto it = std::ranges::find(kept, file, &std::pair<QByteArray, QImage>::first);
    if (it != kept.end()) {
        std::rotate(kept.begin(), it, it + 1);
        return kept.front().second;
    }
    kept.insert(kept.begin(), {file, QImage::fromData(file)});
    if (kept.size() > 6)
        kept.pop_back();
    return kept.front().second;
}

std::optional<StampTemplate> StampTemplate::fromJson(const QJsonObject& o)
{
    if (o["format"].toString() != "stamp-template" || o["version"].toInt() < 1 || o["version"].toInt() > kVersion)
        return std::nullopt;
    StampTemplate s;
    s.id = o["id"].toString();
    s.name = o["name"].toString();
    s.category = o["category"].toString("mine");
    s.shape = Shape(indexOf(kShapes, o["shape"].toString(), int(Shape::RoundRectangle)));
    s.width = std::clamp(o["size_mm"]["w"].toDouble(20), 3.0, 300.0);
    s.height = std::clamp(o["size_mm"]["h"].toDouble(10), 3.0, 300.0);
    s.color = QColor(o["color"].toString("#D2301F"));
    if (!s.color.isValid())
        s.color = QColor(0xD2, 0x30, 0x1F);
    s.opacity = std::clamp(o["opacity"].toDouble(1), 0.05, 1.0);
    s.border = Border(indexOf(kBorders, o["border"]["style"].toString(), 0));
    s.borderWidth = std::clamp(o["border"]["width_mm"].toDouble(0.45), 0.0, 10.0);
    s.font = o["font"].toString(s.font);
    s.bold = o["bold"].toBool(true);
    s.vertical = o["vertical"].toBool();
    s.worn = std::clamp(o["worn"].toDouble(), 0.0, 1.0);
    for (const QJsonValue& r : o["rows"].toArray())
        s.rows.push_back({r["text"].toString(), std::clamp(r["scale"].toDouble(1), 0.1, 10.0)});
    s.image = QByteArray::fromBase64(o["image_png"].toString().toLatin1());
    if (s.shape == Shape::Image && decoded(s.image).isNull())
        return std::nullopt;
    return s;
}

QString expand(const QString& text, const StampValues& v)
{
    static const QRegularExpression item(QStringLiteral(R"(\{(\w+)(?::([^}]*))?\})"));
    QString out;
    qsizetype at = 0;
    for (auto it = item.globalMatch(text); it.hasNext();) {
        const auto m = it.next();
        out += text.mid(at, m.capturedStart() - at);
        at = m.capturedEnd();
        const QString key = m.captured(1), format = m.captured(2);
        if (key == "date")
            out += formatDateTime(v.when, format.isEmpty() ? QStringLiteral("yyyy.MM.dd") : format);
        else if (key == "time")
            out += formatDateTime(v.when, format.isEmpty() ? QStringLiteral("HH:mm") : format);
        else if (key == "name")
            out += v.name;
        else if (key == "department")
            out += v.department;
        else if (key == "company")
            out += v.company;
        else if (key == "filename")
            out += v.fileName;
        else if (key == "serial")
            out += QStringLiteral("%1").arg(v.serial, std::clamp(format.toInt(), 1, 12), 10, QChar(u'0'));
        else
            out += m.captured(0);
    }
    return out + text.mid(at);
}

QString plainText(const StampTemplate& s, const StampValues& values)
{
    QStringList parts;
    for (const Row& r : s.rows)
        if (const QString t = expand(r.text, values).trimmed(); !t.isEmpty())
            parts << t;
    return parts.isEmpty() ? s.name : parts.join(u' ');
}

Drawing render(const StampTemplate& s, const StampValues& values)
{
    Drawing d;
    d.size = QSizeF(s.width, s.height) * kPointsPerMm;
    d.opacity = s.opacity;
    const QRectF outer({0, 0}, d.size);
    if (s.shape == Shape::Image) {
        d.pictures.push_back({outer, s.image, decoded(s.image)});
        return d;
    }
    const bool bordered = s.border != Border::None && s.shape != Shape::Plain;
    const double line = bordered ? s.borderWidth * kPointsPerMm : 0;
    if (bordered)
        addRing(d, s, outer, line);
    const double used = s.border == Border::Double ? line * 2.6 : line;
    const QRectF inside = outer.adjusted(used, used, -used, -used);

    const QFont font = fontOf(s);
    std::vector<std::pair<QString, double>> rows;
    QStringList texts;
    for (const Row& r : s.rows)
        if (const QString t = expand(r.text, values).trimmed(); !t.isEmpty()) {
            rows.emplace_back(t, r.scale);
            texts << t;
        }

    if (s.shape == Shape::DateCircle) {
        addDateCircle(d, s, texts, font, inside, line > 0 ? line : 0.4 * kPointsPerMm);
    } else {
        QPainterPath letters;
        letters.setFillRule(Qt::WindingFill);
        const double pad = std::min(outer.width(), outer.height());
        if (s.shape == Shape::Circle || s.shape == Shape::Oval)
            addName(letters, texts.join(QString()), font, inside.adjusted(pad * 0.04, pad * 0.04, -pad * 0.04, -pad * 0.04));
        else if (s.shape == Shape::Square)
            addSeal(letters, texts.join(QString()), font, inside.adjusted(pad * 0.045, pad * 0.045, -pad * 0.045, -pad * 0.045));
        else
            (s.vertical ? addTallRows : addRows)(letters, rows, font, bordered ? inside.adjusted(pad * 0.12, pad * 0.1, -pad * 0.12, -pad * 0.1) : inside);
        d.shapes.push_back({letters, s.color, {}, 0});
    }
    d.holes = wornHoles(s, d.size);
    return d;
}

StampTemplate stampFromText(const QString& text, Shape shape)
{
    StampTemplate s;
    s.category = "mine";
    s.name = text;
    s.shape = shape;
    s.rows = {{text, 1}};
    switch (shape) {
    case Shape::Circle: s.width = s.height = 10.5; s.borderWidth = 0.45; break;
    case Shape::Oval: s.width = 8; s.height = 11; s.borderWidth = 0.4; break;
    case Shape::Square: s.width = s.height = 21; s.borderWidth = 0.9; break;
    case Shape::DateCircle:
        s.width = s.height = 15;
        s.borderWidth = 0.35;
        s.font = "BIZ UDGothic";
        s.rows = {{"{department}", 1}, {"{date:yy.M.d}", 1}, {text, 1}};
        break;
    default:
        s.height = 10;
        s.width = std::clamp(6.0 + 8.0 * double(split(text).size()), 14.0, 60.0);
        s.font = "BIZ UDGothic";
        s.borderWidth = 0.6;
        break;
    }
    return s;
}

const std::vector<StampTemplate>& builtInStamps()
{
    static const std::vector<StampTemplate> stamps = [] {
        std::vector<StampTemplate> list;
        const auto add = [&](const char* id, const QString& name, const char* category) -> StampTemplate& {
            StampTemplate s;
            s.id = QStringLiteral("builtin-") + id;
            s.name = name;
            s.category = category;
            s.font = "BIZ UDGothic";
            list.push_back(s);
            return list.back();
        };
        // 受領など：日付と時刻を自動で入れる
        for (const auto& [id, name] : {std::pair{"received", "受領"}, {"accepted", "受付"}, {"collected", "収受"},
                                       {"inspected", "検収"}, {"paid", "領収"}, {"delivered", "納品済"}}) {
            StampTemplate& s = add(id, QString::fromUtf8(name), "receipt");
            s.shape = Shape::DateCircle;
            s.width = s.height = 22;
            s.borderWidth = 0.55;
            s.rows = {{s.name, 1}, {"{date:yyyy.MM.dd}", 1}, {"{time:HH:mm}", 1}};
        }
        // 確認・承認：日付と氏名
        for (const auto& [id, name] : {std::pair{"checked", "確認済"}, {"approved", "承認"}, {"decided", "決裁"},
                                       {"rejected", "却下"}, {"returned", "差戻し"}, {"circulated", "回覧済"}}) {
            StampTemplate& s = add(id, QString::fromUtf8(name), "approval");
            s.shape = Shape::DateCircle;
            s.width = s.height = 18;
            s.borderWidth = 0.45;
            s.rows = {{s.name, 1}, {"{date:yy.M.d}", 1}, {"{name}", 1}};
        }
        // 処理：日付
        for (const auto& [id, name] : {std::pair{"done", "済"}, {"processed", "処理済"}, {"payment-done", "支払済"},
                                       {"deposited", "入金済"}, {"billed", "請求済"}, {"shipped", "発送済"}, {"entered", "入力済"}}) {
            StampTemplate& s = add(id, QString::fromUtf8(name), "process");
            s.width = 26;
            s.height = 14;
            s.borderWidth = 0.6;
            s.rows = {{s.name, 1.7}, {"{date:yyyy.MM.dd}", 1}};
        }
        for (const auto& [id, name] : {std::pair{"confidential", "社外秘"}, {"top-secret", "極秘"}, {"handle-with-care", "取扱注意"},
                                       {"urgent", "至急"}, {"important", "重要"}, {"personal", "親展"}}) {
            StampTemplate& s = add(id, QString::fromUtf8(name), "handling");
            s.shape = Shape::Rectangle;
            s.border = Border::Double;
            s.height = 11;
            s.width = 12 + 8 * double(s.name.size());
            s.borderWidth = 0.55;
            s.rows = {{s.name, 1}};
        }
        for (const auto& [id, name] : {std::pair{"original", "原本"}, {"copy", "写"}, {"duplicate", "控"}, {"sample", "見本"},
                                       {"draft", "下書き"}, {"void", "無効"}, {"replaced", "差替"}, {"reissued", "再発行"}, {"on-hold", "保留"}}) {
            StampTemplate& s = add(id, QString::fromUtf8(name), "document");
            s.height = 10;
            s.width = std::max(12.0, 7 + 7 * double(s.name.size()));
            s.borderWidth = 0.6;
            s.rows = {{s.name, 1}};
        }
        return list;
    }();
    return stamps;
}

QImage prepareImage(const QImage& source, const ImageOptions& o)
{
    QImage image = source.convertToFormat(QImage::Format_ARGB32);
    constexpr int kLongest = 1600; // 21 mm の印鑑なら約 1,900 dpi になり、十分に細かい
    if (std::max(image.width(), image.height()) > kLongest)
        image = image.scaled(kLongest, kLongest, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    if (o.angle != 0)
        image = image.transformed(QTransform().rotate(o.angle), Qt::SmoothTransformation).convertToFormat(QImage::Format_ARGB32);
    if (o.removeBackground) {
        // 背景の明るさに合わせ、紙の地色より濃い分だけを残す
        std::vector<int> brightness;
        for (int y = 0; y < image.height(); y += 4)
            for (int x = 0; x < image.width(); x += 4)
                if (const QRgb c = image.pixel(x, y); qAlpha(c) > 200)
                    brightness.push_back(std::min({qRed(c), qGreen(c), qBlue(c)}));
        int paper = 255;
        if (!brightness.empty()) {
            const auto middle = brightness.begin() + std::ptrdiff_t(brightness.size() * 8 / 10);
            std::nth_element(brightness.begin(), middle, brightness.end());
            paper = std::max(128, *middle);
        }
        const int low = std::clamp(o.threshold, 0, 200);
        for (int y = 0; y < image.height(); ++y) {
            QRgb* line = reinterpret_cast<QRgb*>(image.scanLine(y));
            for (int x = 0; x < image.width(); ++x) {
                const QRgb c = line[x];
                const int ink = paper - std::min({qRed(c), qGreen(c), qBlue(c)});
                const int alpha = std::clamp((ink - low / 2) * 255 / std::max(1, low), 0, 255) * qAlpha(c) / 255;
                line[x] = qRgba(qRed(c), qGreen(c), qBlue(c), alpha);
            }
        }
    }
    if (o.recolor)
        for (int y = 0; y < image.height(); ++y) {
            QRgb* line = reinterpret_cast<QRgb*>(image.scanLine(y));
            for (int x = 0; x < image.width(); ++x)
                line[x] = qRgba(o.color.red(), o.color.green(), o.color.blue(), qAlpha(line[x]));
        }
    if (o.trim) {
        int left = image.width(), top = image.height(), right = -1, bottom = -1;
        for (int y = 0; y < image.height(); ++y) {
            const QRgb* line = reinterpret_cast<const QRgb*>(image.constScanLine(y));
            for (int x = 0; x < image.width(); ++x) {
                const bool ink = qAlpha(line[x]) > 40 && (o.removeBackground || std::min({qRed(line[x]), qGreen(line[x]), qBlue(line[x])}) < 235);
                if (ink) {
                    left = std::min(left, x);
                    right = std::max(right, x);
                    top = std::min(top, y);
                    bottom = std::max(bottom, y);
                }
            }
        }
        if (right >= left)
            image = image.copy(QRect(QPoint(left, top), QPoint(right, bottom)).adjusted(-2, -2, 2, 2) & image.rect());
    }
    return image;
}

} // namespace pagiseal::stamp
